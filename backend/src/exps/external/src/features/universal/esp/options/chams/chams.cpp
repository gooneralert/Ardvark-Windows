#include "dm.hpp"
#include "rtti.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Engine chams, ported from Ardvark's EngineChams
// (features/visuals/EngineChams.cpp + EngineChamsOffsets.h in Ardvark-new).
//
// FastClusterEntity objects are found by scanning the writable private memory
// of the client for their vtable (resolved through MSVC RTTI, with the dumped
// FastClusterEntity::VTableRva as a fallback). Every entity except the local
// player's own parts gets its render queue pinned and its material layers
// rewritten:
//
//   type               queue              fill  flags2  param
//   Default            AlwaysOnTop         -     -       -
//   Ghost              AlwaysOnTop         0     0       color
//   Simple Wireframe   AlwaysOnTop         1     0       color
//   Colored Frame      AlwaysOnTop         1     7       color
//   Colored            Glass               0     15      color
//   Smoke No Shadow    GlassTint           0     0       color
//   Smoke              Transparent         0     0       color
//   Invisible          OnTopWithDepth     0     0       white
//
// param is colorIndex + 1 (1..7); ColorData is always opaque white.
//
// Two Windows-specific changes from Ardvark's in-process version:
//  * The memory scan runs on its own thread and pauses while the apply loop
//    is working (one process-wide memory lock means concurrent reads from two
//    threads would stall the 16 ms loop).
//  * Render queue + alpha (adjacent at +0x10/+0x14) are written with one
//    5-byte write and the whole technique array with one read + one write,
//    instead of five small calls per material layer. Technique arrays are
//    shared between entities, so their backups are keyed by array address.

namespace chams {

using uptr = uintptr_t;
using Clock = std::chrono::steady_clock;

enum Style { Default = 0, Ghost, SimpleWire, ColoredFrame, Colored, SmokeNoShadow, Smoke, Invisible, StyleCount };

static const char* const kTypes[] = {
    "Default", "Ghost", "Simple Wireframe", "Colored Frame", "Colored", "Smoke No Shadow", "Smoke", "Invisible",
};

// Render queue buckets (Ardvark EngineChamsOffsets.h RenderQueue).
static constexpr uint32_t kQueueAlwaysOnTop = Offsets::FastClusterEntity::RenderQueueAlwaysOnTop; // 13
static constexpr uint32_t kQueueGlassTint = 7;
static constexpr uint32_t kQueueGlass = 8;
static constexpr uint32_t kQueueTransparent = 9;
static constexpr uint32_t kQueueOnTopWithDepth = 11;
static constexpr size_t kMaxArrayBytes = 64 * 1024;
static constexpr size_t kMaxLayers = 256;
// PrimitiveRecord::Translation is not emitted by the dumper; same value as
// Ardvark's EngineChamsOffsets.h.
static constexpr size_t kPrimitiveTranslation = 0x24;
static constexpr size_t kQaSize = 5; // RenderQueueId (4) + AlphaByte (1) at entity + 0x10
static constexpr auto kRescanEvery = std::chrono::milliseconds(8000);

struct ArrayBackup {
    size_t bytes = 0;
    std::vector<uint8_t> orig;    // original technique array bytes
    std::vector<uint8_t> applied; // what we last wrote (detects buffer reuse)
};

static std::mutex mx;
static std::unordered_map<uptr, std::array<uint8_t, kQaSize>> savedQa; // entity -> original queue + alpha
static std::unordered_map<uptr, ArrayBackup> arrays;                    // technique array begin -> original bytes
static std::unordered_set<uptr> seen;                                   // entities we changed this style
static std::unordered_set<uptr> layerEntities;                          // entities whose layers we changed

static std::atomic<uptr> gVt{0};
static std::atomic<HANDLE> gProc{nullptr}; // target process handle for the scanner
static uptr vtBase = 0;
static std::atomic<bool> gActive{false};
static std::atomic<bool> gBusy{false}; // apply loop is using the process handle
static std::atomic<bool> gScanRequest{false};
static std::atomic<bool> gStop{false};
static std::atomic<uint64_t> gGen{0};
static std::mutex pendMx;
static std::vector<uptr> gPending;

static int typeIndex(const std::string& value) {
    for (int i = 0; i < StyleCount; ++i)
        if (value == kTypes[i])
            return i;
    return Ghost;
}

static bool usesLayers(int style) {
    return style >= Ghost && style <= Invisible;
}

static uint32_t queueFor(int style) {
    switch (style) {
    case Colored: return kQueueGlass;
    case SmokeNoShadow: return kQueueGlassTint;
    case Smoke: return kQueueTransparent;
    case Invisible: return kQueueOnTopWithDepth;
    default: return kQueueAlwaysOnTop;
    }
}

static bool ok(uptr p) {
    return memory::valid(p);
}

static void resolveVt(uptr base) {
    if (!base)
        return;
    if (vtBase == base && gVt.load())
        return;
    vtBase = base;
    static const char* const names[] = {".?AVFastClusterEntity@Graphics@RBX@@", ".?AVFastClusterEntity@RBX@@", nullptr};
    uptr vt = rtti::vtableAny(names);
    if (!vt && Offsets::FastClusterEntity::VTableRva)
        vt = base + Offsets::FastClusterEntity::VTableRva;
    gVt.store(vt);
}

// EntAlive: first qword is still the FastClusterEntity vtable.
static bool alive(uptr entity) {
    const uptr vt = gVt.load();
    return vt && ok(entity) && memory::read<uptr>(entity) == vt;
}

static void walk(uptr inst, std::vector<uptr>& out, int depth = 0) {
    if (!ok(inst) || depth > 12)
        return;
    auto cls = instance::className(inst);
    if (basepart::isaBasePart(cls))
        out.push_back(inst);
    if (cls == "Model" || cls == "Folder" || cls == "Accessory" || cls == "Hat" || cls == "Tool" || cls == "LayeredClothing" || cls == "MeshPart" || depth == 0 || cls.find("Accessory") != std::string::npos || cls.find("Wrap") != std::string::npos) {
        for (auto child : instance::children(inst))
            walk(child, out, depth + 1);
    } else if (depth < 3) {
        for (auto child : instance::children(inst))
            walk(child, out, depth + 1);
    }
}

// World-space centre of an entity's bounding box (Ardvark WorldCenter): the
// local bbox centre is transformed by the primitive record's 3x3 matrix and
// translation.
static bool worldCenter(uptr entity, visual::Vec3& out) {
    float minx = memory::read<float>(entity + Offsets::FastClusterEntity::BBoxMinX);
    float miny = memory::read<float>(entity + Offsets::FastClusterEntity::BBoxMinY);
    float minz = memory::read<float>(entity + Offsets::FastClusterEntity::BBoxMinZ);
    float maxx = memory::read<float>(entity + Offsets::FastClusterEntity::BBoxMaxX);
    float maxy = memory::read<float>(entity + Offsets::FastClusterEntity::BBoxMaxY);
    float maxz = memory::read<float>(entity + Offsets::FastClusterEntity::BBoxMaxZ);
    if (!std::isfinite(minx) || !std::isfinite(miny) || !std::isfinite(minz) ||
        !std::isfinite(maxx) || !std::isfinite(maxy) || !std::isfinite(maxz))
        return false;

    float local[3] = {(minx + maxx) * 0.5f, (miny + maxy) * 0.5f, (minz + maxz) * 0.5f};

    uptr ctx = memory::read<uptr>(entity + Offsets::FastClusterEntity::ContextPtr);
    if (!ok(ctx))
        return false;
    uptr pool = memory::read<uptr>(ctx + Offsets::FastClusterEntity::Context::PrimitivePoolPtr);
    if (!ok(pool))
        return false;
    uptr base = memory::read<uptr>(pool + Offsets::FastClusterEntity::PrimitivePool::ArrayBase);
    if (!ok(base))
        return false;
    uptr indexPtr = memory::read<uptr>(entity + Offsets::FastClusterEntity::PrimitiveIndexArrayPtr);
    if (!ok(indexPtr))
        return false;
    uint32_t index = memory::read<uint32_t>(indexPtr);
    if (index > 1000000u)
        return false;
    uptr record = base + Offsets::FastClusterEntity::PrimitiveRecord::Stride * static_cast<uptr>(index);
    if (!ok(record))
        return false;
    float m[9]{};
    if (!memory::read(record, m, sizeof(m)))
        return false;
    visual::Vec3 t{};
    if (!memory::read(record + kPrimitiveTranslation, &t, sizeof(t)))
        return false;
    out.x = m[0] * local[0] + m[1] * local[1] + m[2] * local[2] + t.x;
    out.y = m[3] * local[0] + m[4] * local[1] + m[5] * local[2] + t.y;
    out.z = m[6] * local[0] + m[7] * local[1] + m[8] * local[2] + t.z;
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

// Positions of every BasePart of the local character; entities within 1.35
// studs of one of them belong to the local player and are left alone.
static std::vector<visual::Vec3> localAnchors() {
    std::vector<visual::Vec3> out;
    auto local = localplayer::get();
    if (!memory::valid(local.character))
        return out;
    std::vector<uptr> parts;
    walk(local.character, parts);
    for (uptr part : parts) {
        uptr primitive = memory::read<uptr>(part + Offsets::BasePart::Primitive);
        if (!ok(primitive))
            continue;
        visual::Vec3 pos{};
        if (memory::read(primitive + Offsets::Primitive::Position, &pos, sizeof(pos)) &&
            std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z))
            out.push_back(pos);
    }
    return out;
}

static bool isLocalEntity(uptr entity, const std::vector<visual::Vec3>& anchors) {
    if (anchors.empty())
        return false;
    visual::Vec3 center{};
    if (!worldCenter(entity, center))
        return false;
    constexpr float limit = 1.35f * 1.35f;
    for (const auto& anchor : anchors) {
        float dx = center.x - anchor.x;
        float dy = center.y - anchor.y;
        float dz = center.z - anchor.z;
        if (dx * dx + dy * dy + dz * dz <= limit)
            return true;
    }
    return false;
}

// Original technique array of an entity (begin + size), 0 when unreadable.
static uptr entityArray(uptr entity, size_t& bytes) {
    bytes = 0;
    uptr arr = memory::read<uptr>(entity + Offsets::FastClusterEntity::TechniqueArrayPtr);
    if (!ok(arr))
        return 0;
    uptr begin = memory::read<uptr>(arr + Offsets::TechniqueArray::BeginOffset);
    uptr end = memory::read<uptr>(arr + Offsets::TechniqueArray::EndOffset);
    if (!ok(begin) || !ok(end) || end <= begin)
        return 0;
    const uptr size = end - begin;
    if (size > kMaxArrayBytes || (size % Offsets::MaterialLayer::Stride) != 0)
        return 0;
    const size_t count = size / Offsets::MaterialLayer::Stride;
    if (count == 0 || count > kMaxLayers)
        return 0;
    bytes = static_cast<size_t>(size);
    return begin;
}

// Put every original technique array back (style Default, chams off). Only
// arrays still referenced by a live entity are written: a dead entity's array
// may already have been freed by the engine.
static void restoreArrays() {
    std::vector<uptr> entities;
    {
        std::lock_guard lock(mx);
        entities.assign(layerEntities.begin(), layerEntities.end());
        layerEntities.clear();
    }
    std::unordered_set<uptr> restored;
    for (uptr entity : entities) {
        if (!alive(entity))
            continue;
        size_t bytes = 0;
        uptr begin = entityArray(entity, bytes);
        if (!begin || restored.count(begin))
            continue;
        restored.insert(begin);
        std::lock_guard lock(mx);
        auto it = arrays.find(begin);
        if (it == arrays.end() || it->second.orig.size() != bytes)
            continue;
        memory::write(begin, it->second.orig.data(), bytes);
    }
    std::lock_guard lock(mx);
    arrays.clear();
}

static void restoreOne(uptr entity) {
    const bool live = alive(entity);
    std::array<uint8_t, kQaSize> qa{};
    bool hasQa = false;
    {
        std::lock_guard lock(mx);
        auto it = savedQa.find(entity);
        if (it != savedQa.end()) {
            qa = it->second;
            hasQa = true;
            savedQa.erase(it);
        }
        seen.erase(entity);
        layerEntities.erase(entity);
    }
    if (live && hasQa)
        memory::write(entity + Offsets::FastClusterEntity::RenderQueueId, qa.data(), qa.size());
}

static void dropDead(uptr entity) {
    std::lock_guard lock(mx);
    savedQa.erase(entity);
    seen.erase(entity);
    layerEntities.erase(entity);
}

static void reset() {
    gBusy.store(true);
    gActive.store(false);
    gGen.fetch_add(1);
    {
        std::lock_guard hold(pendMx);
        gPending.clear();
    }
    restoreArrays();
    std::vector<uptr> all;
    {
        std::lock_guard lock(mx);
        all.assign(seen.begin(), seen.end());
    }
    for (uptr entity : all)
        restoreOne(entity);
    {
        std::lock_guard lock(mx);
        savedQa.clear();
        arrays.clear();
        seen.clear();
        layerEntities.clear();
    }
    gBusy.store(false);
}

// Ardvark ApplyStyleLayers + ApplyLayers in one batched pass: copy the saved
// original technique array, write the style values into every 0x88-byte layer
// and put the whole array back with one write.
static void applyLayers(uptr entity, int style, int colorIndex, bool rebase) {
    if (!usesLayers(style))
        return;
    size_t bytes = 0;
    uptr begin = entityArray(entity, bytes);
    if (!begin)
        return;

    std::vector<uint8_t> work;
    {
        std::lock_guard lock(mx);
        ArrayBackup& backup = arrays[begin];
        bool fresh = backup.orig.size() != bytes;
        if (!fresh && rebase) {
            // Detect a reused/replaced buffer: if the current bytes are not
            // what we wrote last time, treat them as the new original.
            std::vector<uint8_t> current(bytes);
            if (memory::read(begin, current.data(), bytes) && current != backup.applied)
                backup.orig = std::move(current);
        }
        if (fresh) {
            backup.bytes = bytes;
            backup.orig.resize(bytes);
            backup.applied.clear();
            if (!memory::read(begin, backup.orig.data(), bytes)) {
                arrays.erase(begin);
                return;
            }
        }
        work = backup.orig;
        seen.insert(entity);
        layerEntities.insert(entity);
    }

    uint32_t colorParam = static_cast<uint32_t>(std::clamp(colorIndex, 0, 6) + 1);
    uint8_t fill = 0;
    uint32_t flags2 = 0;
    uint32_t param = colorParam;
    switch (style) {
    case Ghost:
    case SmokeNoShadow:
    case Smoke:
        break;
    case SimpleWire:
        fill = 1;
        break;
    case ColoredFrame:
        fill = 1;
        flags2 = 7;
        break;
    case Colored:
        flags2 = 15;
        break;
    case Invisible:
        param = 7; // white
        break;
    default:
        return;
    }

    constexpr uint32_t kWhite = 0xFFFFFFFFu;
    constexpr uint32_t kZero = 0;
    const size_t count = bytes / Offsets::MaterialLayer::Stride;
    for (size_t i = 0; i < count; ++i) {
        uint8_t* layer = work.data() + i * Offsets::MaterialLayer::Stride;
        layer[Offsets::MaterialLayer::FillModeByte] = fill;
        std::memcpy(layer + Offsets::MaterialLayer::MatFlags, &kZero, sizeof(kZero));
        std::memcpy(layer + Offsets::MaterialLayer::Param, &param, sizeof(param));
        std::memcpy(layer + Offsets::MaterialLayer::Flags2, &flags2, sizeof(flags2));
        std::memcpy(layer + Offsets::MaterialLayer::ColorData, &kWhite, sizeof(kWhite));
    }
    memory::write(begin, work.data(), work.size());
    std::lock_guard lock(mx);
    auto it = arrays.find(begin);
    if (it != arrays.end())
        it->second.applied = std::move(work);
}

// Ardvark ApplyEntity: pin the queue (the engine resets it), keep the
// original alpha, rewrite the layers for layer styles.
static bool applyEntity(uptr entity, int style, int colorIndex, bool needLayers, bool rebase) {
    if (!alive(entity))
        return false;
    std::array<uint8_t, kQaSize> qa{};
    {
        std::lock_guard lock(mx);
        auto it = savedQa.find(entity);
        if (it == savedQa.end()) {
            if (!memory::read(entity + Offsets::FastClusterEntity::RenderQueueId, qa.data(), qa.size()))
                return false;
            savedQa[entity] = qa;
        } else {
            qa = it->second;
        }
        seen.insert(entity);
    }
    const uint32_t queue = queueFor(style);
    std::memcpy(qa.data(), &queue, sizeof(queue));
    memory::write(entity + Offsets::FastClusterEntity::RenderQueueId, qa.data(), qa.size());

    if (usesLayers(style) && needLayers)
        applyLayers(entity, style, colorIndex, rebase);
    return true;
}

// Ardvark ScanOnce on its own thread: search writable private memory for
// FastClusterEntity objects (vtable qword followed by a valid context
// pointer) and hand the hits to the apply loop. Pauses while the apply loop is
// working so the two threads do not stall each other's process reads.
static void scanMemory(HANDLE proc, uptr vt, uint64_t gen) {
    if (!proc || !vt)
        return;

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uptr maxVa = reinterpret_cast<uptr>(si.lpMaximumApplicationAddress);
    uptr addr = reinterpret_cast<uptr>(si.lpMinimumApplicationAddress);

    static std::vector<uint8_t> buffer;
    MEMORY_BASIC_INFORMATION mbi{};
    while (addr < maxVa) {
        if (gStop.load() || !gActive.load() || gGen.load() != gen)
            return;
        if (!VirtualQueryEx(proc, reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)))
            break;
        const DWORD prot = mbi.Protect & 0xff;
        const bool readable = prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READWRITE ||
            prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_WRITECOPY;
        const bool candidate = mbi.State == MEM_COMMIT && mbi.Type != MEM_IMAGE && readable;
        if (candidate && mbi.RegionSize > 0 && mbi.RegionSize <= 512ull * 1024ull * 1024ull) {
            const uptr base = reinterpret_cast<uptr>(mbi.BaseAddress);
            const uptr size = mbi.RegionSize;
            constexpr uptr chunkSize = 1024ull * 1024ull;
            std::unordered_set<uptr> reported;
            for (uptr off = 0; off < size; off += chunkSize) {
                while (gBusy.load()) {
                    if (gStop.load() || !gActive.load() || gGen.load() != gen)
                        return;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (gStop.load() || !gActive.load() || gGen.load() != gen)
                    return;
                const size_t want = static_cast<size_t>(std::min<uptr>(chunkSize, size - off));
                if (buffer.size() < want)
                    buffer.resize(want);
                SIZE_T got = 0;
                if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base + off), buffer.data(), want, &got) || got < 16)
                    continue;
                std::vector<uptr> batch;
                for (SIZE_T i = 0; i + 16 <= got; i += 8) {
                    if (*reinterpret_cast<const uptr*>(buffer.data() + i) != vt)
                        continue;
                    const uptr context = *reinterpret_cast<const uptr*>(buffer.data() + i + 8);
                    if (context < 0x10000 || context >= 0x7FFFFFFEFFFFull)
                        continue;
                    const uptr entity = base + off + i;
                    if (!reported.insert(entity).second)
                        continue;
                    batch.push_back(entity);
                }
                if (!batch.empty()) {
                    std::lock_guard hold(pendMx);
                    gPending.insert(gPending.end(), batch.begin(), batch.end());
                }
            }
        }
        const uptr next = reinterpret_cast<uptr>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= addr)
            break;
        addr = next;
    }
}

static void scanLoop() {
    while (!gStop.load()) {
        if (!gScanRequest.exchange(false)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        const uint64_t gen = gGen.load();
        const uptr vt = gVt.load();
        // Read the handle each scan: a game restart/reattach gives a new one.
        HANDLE proc = gProc.load();
        if (!gActive.load() || !vt || !proc)
            continue;
        scanMemory(proc, vt, gen);
    }
}

int run(bool background) {
    bool on = false;
    int last = -1;
    int color0 = -1;
    uint64_t epoch = 0;
    auto nextScan = Clock::now();
    std::unordered_set<uptr> candidates; // entities the scanner reported (not local)
    std::unordered_map<uptr, int> miss;  // candidate -> ticks since its vtable vanished

    gStop.store(false);
    std::thread scanner(scanLoop);

    while (background && !api::stopping()) {
        if (epoch != api::current()->epoch) {
            reset();
            candidates.clear();
            miss.clear();
            on = false;
            last = -1;
            color0 = -1;
            epoch = api::current()->epoch;
        }

        if (!api::ready()) {
            if (on) {
                reset();
                candidates.clear();
                miss.clear();
                on = false;
                last = -1;
                color0 = -1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }
        const auto& cfg = config::current().chams;
        if (!cfg.enabled) {
            if (on) {
                reset();
                candidates.clear();
                miss.clear();
                on = false;
                last = -1;
                color0 = -1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }

        uptr base = memory::base();
        if (!base) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }
        resolveVt(base);
        if (!gVt.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }
        if (!on) {
            on = true;
            last = -1;
            color0 = -1;
            nextScan = Clock::now();
            gGen.fetch_add(1);
            gActive.store(true);
        }

        const int style = typeIndex(cfg.type);
        const int color = std::clamp(cfg.colorIndex, 0, 6);
        const bool changed = style != last || color != color0;
        const auto now = Clock::now();
        gProc.store(memory::processHandle());
        if (changed || now >= nextScan) {
            gScanRequest.store(true);
            nextScan = now + kRescanEvery;
        }

        // The apply loop owns the process handle while it runs; the scanner
        // waits for gBusy to clear before its next chunk.
        gBusy.store(true);

        std::vector<uptr> fresh;
        {
            std::lock_guard hold(pendMx);
            fresh.swap(gPending);
        }
        if (!fresh.empty()) {
            const std::vector<visual::Vec3> anchors = localAnchors();
            for (uptr entity : fresh) {
                if (candidates.count(entity) || !alive(entity))
                    continue;
                // Ardvark skips the local player's own parts; they never move
                // away from the player, so this is decided once per entity.
                if (isLocalEntity(entity, anchors))
                    continue;
                candidates.insert(entity);
                miss[entity] = 0;
            }
        }

        if (changed && !usesLayers(style))
            restoreArrays();

        for (auto it = candidates.begin(); it != candidates.end();) {
            const uptr entity = *it;
            if (!alive(entity)) {
                const int count = ++miss[entity];
                if (count >= 50) {
                    dropDead(entity);
                    miss.erase(entity);
                    it = candidates.erase(it);
                } else {
                    ++it;
                }
                continue;
            }
            miss[entity] = 0;
            bool needLayers = false;
            if (usesLayers(style)) {
                std::lock_guard lock(mx);
                needLayers = changed || layerEntities.count(entity) == 0;
            }
            // First application to an entity also re-bases the array backup
            // (a shared/reused buffer must not be overwritten from stale bytes).
            applyEntity(entity, style, color, needLayers, needLayers);
            ++it;
        }

        last = style;
        color0 = color;
        gBusy.store(false);

        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    gBusy.store(true);
    gActive.store(false);
    gGen.fetch_add(1);
    gStop.store(true);
    gProc.store(nullptr);
    gBusy.store(false);
    if (scanner.joinable())
        scanner.join();
    reset();
    return 0;
}

}
