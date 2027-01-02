// External Luau GC heap scanner, ported from Windows Ardvark's setgc
// (reference/Ardvark/src/src/features/lua/vm/LuaGcExt.cpp). It reads the game
// heap through the same GC offsets the dumper produces, so setgc works without
// running code inside Roblox: every matching table node is overwritten in
// place.
#include "dm.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace luagc {
namespace {

using uptr = uintptr_t;

constexpr uint8_t ttString = 5;
constexpr uint8_t ttTable = 6;
constexpr uint8_t ttProto = 14;
constexpr int32_t tvBool = 1;
constexpr int32_t tvNumber = 3;
constexpr int32_t tvString = 5;
constexpr uint8_t ttThread = 9;

struct Page {
    uptr addr = 0;
    uint32_t size = 0;
    uint32_t block = 0;
};

struct Table {
    uptr node = 0;
    uptr array = 0;
    int32_t sizearray = 0;
    uint8_t lsz = 0;
};

bool plausible(uptr addr) {
    return memory::valid(addr);
}

bool readBytes(uptr addr, void* out, size_t size) {
    return memory::read(addr, out, size);
}

template <class T>
bool read(uptr addr, T& out) {
    return readBytes(addr, &out, sizeof(T));
}

bool writeBytes(uptr addr, const void* in, size_t size) {
    return memory::write(addr, in, size);
}

memory::Target workerTarget(HANDLE handle, pid_t pid, uptr base) {
    memory::Target target{};
    target.handle = handle;
    target.pid = pid;
    target.base = base;
    target.arch = CPU_TYPE_X86_64;
    return target;
}

uptr u64(const uint8_t* b) {
    uptr v = 0;
    std::memcpy(&v, b, 8);
    return v;
}

// Main image range (base .. base + SizeOfImage), used to reject the
// dummynode sentinel and other in-module pointers as table node arrays.
uptr moduleEnd() {
    uptr base = memory::base();
    if (!plausible(base))
        return 0;

    // parseTable() calls this for every table block on every scan worker; a
    // shared mutex here serialized the whole parallel scan. Cache the range
    // per thread and process instead.
    struct Range {
        pid_t pid = 0;
        uptr base = 0;
        uptr end = 0;
    };
    thread_local Range cached;
    const pid_t pid = memory::processId();
    if (cached.pid == pid && cached.base == base && cached.end > base)
        return cached.end;

    // PE header: e_lfanew -> SizeOfImage and the section table.
    uint32_t pe = 0;
    if (!readBytes(base + 0x3C, &pe, sizeof(pe)) || pe < 0x40 || pe > 0x1000000)
        return 0;

    uint16_t sections = 0, optionalSize = 0;
    uint32_t imageSize = 0;
    if (!readBytes(base + pe + 6, &sections, sizeof(sections)) ||
        !readBytes(base + pe + 0x14, &optionalSize, sizeof(optionalSize)) ||
        !readBytes(base + pe + 0x18 + 0x38, &imageSize, sizeof(imageSize)))
        return 0;

    uptr end = imageSize && imageSize < 0x80000000u ? base + imageSize : 0;
    const uptr table = base + pe + 0x18 + optionalSize;
    for (uint16_t i = 0; i < sections && i <= 128; ++i) {
        const uptr entry = table + static_cast<uptr>(i) * 40;
        uint32_t vsize = 0, va = 0;
        if (!readBytes(entry + 8, &vsize, sizeof(vsize)) || !readBytes(entry + 12, &va, sizeof(va)))
            break;
        if (vsize && va < 0x10000000u) {
            const uptr sectionEnd = base + va + vsize;
            if (sectionEnd > end)
                end = sectionEnd;
        }
    }
    if (end <= base)
        return 0;

    cached.pid = pid;
    cached.base = base;
    cached.end = end;
    return end;
}

bool inModule(uptr addr) {
    uptr base = memory::base();
    uptr end = moduleEnd();
    return base && end > base && addr >= base && addr < end;
}

// A lua_State (thread) is valid when its LuauGlobal points back to it through
// mainthread. Short windows keep the validation cheap on random heap data.
bool vmOk(uptr cand, uptr& global) {
    if (!plausible(cand))
        return false;

    // One read covers the GC tag and every candidate Global slot, instead of
    // one read for the tag plus two per candidate slot. Fall back to small
    // reads when the bulk window is not readable (a candidate near a page
    // end or a smaller object).
    uint8_t block[0x98];
    const bool bulk = readBytes(cand, block, sizeof(block));
    if (bulk) {
        if (block[Offsets::LuauObject::tt] != ttThread)
            return false;
    } else {
        uint8_t tt = 0;
        if (!read(cand + Offsets::LuauObject::tt, tt) || tt != ttThread)
            return false;
    }

    const uptr offsets[] = {
        0x8, 0x18, 0x20, 0x28, 0x30, Offsets::LuaState::Global,
        0x40, 0x48, 0x50, 0x58, 0x60, 0x68, 0x70, 0x78, 0x80, 0x88, 0x90
    };
    for (uptr off : offsets) {
        uptr g = 0, main = 0;
        if (bulk) {
            std::memcpy(&g, block + off, 8);
        } else if (!read(cand + off, g)) {
            continue;
        }
        if (!plausible(g))
            continue;
        if (read(g + Offsets::LuauGlobal::mainthread, main) && main == cand) {
            global = g;
            return true;
        }
    }
    return false;
}

// ScriptContext stores its lua_State pointers XOR-encoded with the address of
// the slot itself.
uptr decodeState(uptr field, uint64_t enc) {
    const uint64_t key = (uint32_t)field;
    return (uptr)(enc ^ (key | (key << 32)));
}

bool takeVm(uptr kid, uptr& vm, uptr& global) {
    if (instance::className(kid) != "ScriptContext")
        return false;

    const uptr slots[] = { Offsets::ScriptContext::LuaStateMain, Offsets::ScriptContext::LuaStateCore };
    for (uptr slot : slots) {
        uint64_t enc = 0;
        if (!read(kid + slot, enc) || !enc)
            continue;
        const uptr cands[] = {
            decodeState(kid + slot, enc),
            (uptr)((uint32_t)enc ^ (uint32_t)(enc >> 32)),
            (uptr)enc
        };
        for (uptr cand : cands) {
            if (!vmOk(cand, global))
                continue;
            vm = cand;
            return true;
        }
    }
    return false;
}

void addGlobal(uptr cand, std::vector<uptr>& globals) {
    uptr global = 0;
    if (!vmOk(cand, global))
        return;
    if (std::find(globals.begin(), globals.end(), global) == globals.end())
        globals.push_back(global);
}

void scanWrapper(uptr base, uptr span, std::vector<uptr>& globals) {
    if (!plausible(base) || !span)
        return;
    uint8_t buf[0x100];
    for (uptr off = 0; off < span; off += sizeof(buf)) {
        const size_t n = (size_t)std::min<uptr>(sizeof(buf), span - off);
        const bool whole = readBytes(base + off, buf, n);
        for (size_t i = 0; i + 8 <= n; i += 8) {
            uint64_t enc = 0;
            if (whole) {
                std::memcpy(&enc, buf + i, 8);
            } else if (!read(base + off + i, enc) || !enc) {
                continue;
            }
            if (!enc)
                continue;
            addGlobal((uptr)enc, globals);
            addGlobal((uptr)((uint32_t)enc ^ (uint32_t)(enc >> 32)), globals);
        }
    }
}

// Roblox runs game scripts in parallel Luau Actor VMs. ScriptContext keeps a
// small vector of Actor VM objects; each VM object stores its lua_State
// XOR-encoded with the address of the field. Find every such state so setgc
// reaches tables created by game scripts, not only CoreScripts.
void scanActorVms(uptr sc, std::vector<uptr>& globals) {
    constexpr uptr kSpan = 0x10000;
    constexpr size_t kChunk = 0x1000;
    std::vector<uint8_t> block;
    block.reserve(kSpan);
    for (uptr off = 0; off < kSpan; off += kChunk) {
        uint8_t chunk[kChunk];
        if (readBytes(sc + off, chunk, sizeof(chunk)))
            block.insert(block.end(), chunk, chunk + sizeof(chunk));
        else
            block.resize(block.size() + sizeof(chunk), 0);
    }
    auto q = [&](size_t off) {
        uptr v = 0;
        std::memcpy(&v, block.data() + off, 8);
        return v;
    };

    std::unordered_set<uptr> seenVm;
    int scanned = 0;
    uint8_t vbuf[0x200];
    for (size_t off = 0; off + 24 <= block.size(); off += 8) {
        const uptr b = q(off), e = q(off + 8), c = q(off + 16);
        if (!plausible(b) || !plausible(e) || e <= b || e - b > 0x400 || ((e - b) % 8))
            continue;
        if (!plausible(c) || c < e || c - b > 0x800)
            continue;
        for (uptr cur = b; cur < e; cur += 8) {
            uptr vm = 0;
            if (!read(cur, vm) || !plausible(vm) || !seenVm.insert(vm).second)
                continue;
            if (++scanned > 512)
                return;
            if (!readBytes(vm, vbuf, sizeof(vbuf))) {
                bool any = false;
                for (size_t co = 0; co < sizeof(vbuf); co += 0x40) {
                    if (readBytes(vm + co, vbuf + co, 0x40))
                        any = true;
                    else
                        std::memset(vbuf + co, 0, 0x40);
                }
                if (!any)
                    continue;
            }
            for (uptr voff = 0; voff < 0x200; voff += 8) {
                uint64_t enc = 0;
                std::memcpy(&enc, vbuf + voff, 8);
                if (!enc)
                    continue;
                const uptr cands[] = {
                    decodeState(vm + voff, enc),
                    (uptr)enc,
                    (uptr)((uint32_t)enc ^ (uint32_t)(enc >> 32))
                };
                for (uptr cand : cands) {
                    uptr g = 0;
                    if (!vmOk(cand, g))
                        continue;
                    if (std::find(globals.begin(), globals.end(), g) == globals.end())
                        globals.push_back(g);
                }
            }
        }
    }
}

void pushVm(uptr kid, std::vector<uptr>& globals) {
    if (instance::className(kid) != "ScriptContext")
        return;

    const uptr slots[] = { Offsets::ScriptContext::LuaStateMain, Offsets::ScriptContext::LuaStateCore };
    for (uptr slot : slots) {
        uint64_t enc = 0;
        if (!read(kid + slot, enc) || !enc)
            continue;
        const uptr cands[] = {
            decodeState(kid + slot, enc),
            (uptr)enc,
            (uptr)((uint32_t)enc ^ (uint32_t)(enc >> 32))
        };
        for (uptr cand : cands) {
            addGlobal(cand, globals);
            scanWrapper(cand, 0x100, globals);
        }
    }

    std::unordered_set<uptr> visited;
    std::vector<uptr> todo;
    // ScriptContext can end before 0x2000 bytes, so read it in 0x100 chunks
    // and skip chunks that are not readable instead of failing the whole scan.
    for (uptr chunkOff = 0; chunkOff < 0x2000; chunkOff += 0x100) {
        uint8_t chunk[0x100];
        if (!readBytes(kid + chunkOff, chunk, sizeof(chunk)))
            continue;
        for (size_t i = 0; i + 8 <= sizeof(chunk); i += 8) {
            const uptr off = chunkOff + (uptr)i;
            uint64_t enc = 0;
            std::memcpy(&enc, chunk + i, 8);
            if (!enc)
                continue;
            const uptr cands[] = {
                decodeState(kid + off, enc),
                (uptr)enc,
                (uptr)((uint32_t)enc ^ (uint32_t)(enc >> 32))
            };
            for (uptr cand : cands) {
                if (!plausible(cand))
                    continue;
                uptr global = 0;
                if (vmOk(cand, global)) {
                    if (std::find(globals.begin(), globals.end(), global) == globals.end())
                        globals.push_back(global);
                    continue;
                }
                if (todo.size() < 256 && visited.insert(cand).second)
                    todo.push_back(cand);
            }
        }
    }

    for (size_t i = 0; i < todo.size() && i < 256; ++i) {
        uptr member = todo[i];
        scanWrapper(member, 0x100, globals);
        std::vector<uptr> nested;
        uint8_t mbuf[0x100];
        const bool memberWhole = readBytes(member, mbuf, sizeof(mbuf));
        for (uptr off = 0; off < 0x100 && nested.size() < 32; off += 8) {
            uint64_t enc = 0;
            if (memberWhole) {
                std::memcpy(&enc, mbuf + off, 8);
            } else if (!read(member + off, enc) || !enc) {
                continue;
            }
            if (!enc)
                continue;
            uptr cand = (uptr)enc;
            if (cand != member && plausible(cand))
                nested.push_back(cand);
        }
        for (uptr inner : nested) {
            uptr global = 0;
            if (vmOk(inner, global) && std::find(globals.begin(), globals.end(), global) == globals.end())
                globals.push_back(global);
        }
    }

    scanActorVms(kid, globals);
}

std::vector<uptr> findGlobals() {
    std::vector<uptr> globals;
    uptr game = gov::game(memory::base());
    if (!plausible(game))
        return globals;

    std::vector<uptr> kids = instance::children(game);
    for (uptr kid : kids) {
        pushVm(kid, globals);
        std::vector<uptr> sub = instance::children(kid);
        for (uptr child : sub)
            pushVm(child, globals);
    }

    if (globals.empty()) {
        for (uptr kid : kids) {
            uptr vm = 0, global = 0;
            if (takeVm(kid, vm, global)) {
                globals.push_back(global);
                break;
            }
        }
    }
    return globals;
}

bool globalValid(uptr g) {
    uptr main = 0;
    if (!plausible(g) || !read(g + Offsets::LuauGlobal::mainthread, main))
        return false;
    uptr back = 0;
    return vmOk(main, back) && back == g;
}

// The ScriptContext scan is cached per (pid, game) and re-validated on every
// use, so a recreated lua_State or a new place is picked up automatically.
std::mutex cacheLock;
pid_t cachePid = 0;
uptr cacheGame = 0;
std::vector<uptr> cacheGlobals;
std::chrono::steady_clock::time_point cacheScanned{};

bool sameGlobals(const std::vector<uptr>& left, const std::vector<uptr>& right) {
    if (left.size() != right.size())
        return false;
    for (uptr g : left) {
        if (std::find(right.begin(), right.end(), g) == right.end())
            return false;
    }
    return true;
}

std::vector<uptr> globals() {
    uptr game = gov::game(memory::base());
    pid_t pid = memory::processId();
    std::lock_guard hold(cacheLock);
    const auto now = std::chrono::steady_clock::now();
    if (game && cacheGame == game && cachePid == pid && !cacheGlobals.empty()) {
        bool valid = true;
        for (uptr g : cacheGlobals)
            valid &= globalValid(g);
        if (valid) {
            // Actor VMs can appear or vanish while a place is running. Rescan
            // ScriptContext now and then so new game VMs are picked up even
            // when the cached globals still look valid.
            if (now - cacheScanned >= std::chrono::milliseconds(2000)) {
                std::vector<uptr> fresh = findGlobals();
                cacheScanned = now;
                if (!fresh.empty())
                    cacheGlobals = std::move(fresh);
            }
            return cacheGlobals;
        }
    }
    cachePid = pid;
    cacheGame = game;
    cacheGlobals = findGlobals();
    cacheScanned = now;
    return cacheGlobals;
}

bool readPage(uptr addr, Page& page, uptr (&links)[4]) {
    uint8_t h[0x48]{};
    if (!plausible(addr) || !readBytes(addr, h, sizeof(h)))
        return false;

    int32_t size = 0, block = 0;
    std::memcpy(&size, h + Offsets::LuauObject::page_size, 4);
    std::memcpy(&block, h + Offsets::LuauObject::page_block, 4);
    const int32_t data = (int32_t)Offsets::LuauObject::page_data;
    if (size < 0x40 || size > 0x10000000 || block < 16 || block > size - data)
        return false;
    if ((size - data) / block < 1)
        return false;

    page.size = (uint32_t)size;
    page.block = (uint32_t)block;
    std::memcpy(links, h, sizeof(links));
    page.addr = addr;
    return true;
}

// Parse a 0x30-byte table header. The page scanner (tableFromBlock) rejects
// the shared in-module dummy node that hash-empty tables point at; zeroRecoil
// accepts it with allowDummy and then skips the hash-node walk.
bool parseTable(const uint8_t* b, Table& t, bool allowDummy) {
    if (b[Offsets::LuauObject::tt] != ttTable)
        return false;
    t.lsz = b[Offsets::LuauObject::table_lsz];
    if (t.lsz > 18)
        return false;
    std::memcpy(&t.sizearray, b + Offsets::LuauObject::table_sizearray, 4);
    std::memcpy(&t.node, b + Offsets::LuauObject::table_node, 8);
    std::memcpy(&t.array, b + Offsets::LuauObject::table_array, 8);
    if (t.sizearray < 0 || t.sizearray > 1000000)
        return false;
    if (inModule(t.node))
        return allowDummy && t.lsz == 0;
    if (!plausible(t.node) || (t.node & 7))
        return false;
    return true;
}

bool tableFromBlock(const uint8_t* b, Table& t) {
    return parseTable(b, t, false);
}

// Read the node array into a reusable buffer. The buffer is sized to the
// largest array seen so far, so later tables allocate nothing and the bytes
// are not zero-filled before every read.
bool readNodesInto(const Table& t, std::vector<uint8_t>& buf, size_t& size) {
    size = 0;
    if (!plausible(t.node))
        return true;
    const size_t bytes = (size_t)Offsets::LuauObject::node_size << t.lsz;
    if (bytes == 0 || bytes > ((size_t)Offsets::LuauObject::node_size << 18))
        return false;
    if (buf.size() < bytes)
        buf.resize(bytes);
    size = bytes;
    return readBytes(t.node, buf.data(), bytes);
}

bool readTstring(uptr ts, std::string& out) {
    uint32_t len = 0;
    if (!plausible(ts) || !read(ts + Offsets::LuauObject::string_len, len) || len > 0x10000)
        return false;
    out.resize(len);
    return len == 0 || readBytes(ts + Offsets::LuauObject::string_data, out.data(), len);
}

// Match a Luau string object against the item keys with one small read of the
// length and the first bytes of the text. Only a key longer than the head does
// one more full read to compare the rest. readable reports whether the string
// header could be read, so a readable miss can be cached too.
int matchKey(uptr ts, const std::vector<Item>& items, const std::vector<char>* textMask, bool& readable) {
    readable = false;
    if (!plausible(ts))
        return -1;
    constexpr size_t kSkip = Offsets::LuauObject::string_data - Offsets::LuauObject::string_len;
    constexpr size_t kHead = 16;
    static_assert(kSkip >= 4 && kSkip < kHead, "string length and data must be next to each other");
    constexpr size_t kPrefix = kHead - kSkip;
    uint8_t head[kHead];
    if (!readBytes(ts + Offsets::LuauObject::string_len, head, sizeof(head)))
        return -1;
    readable = true;
    uint32_t len = 0;
    std::memcpy(&len, head, 4);
    if (len == 0 || len > 0x10000)
        return -1;
    const uint8_t* prefix = head + kSkip;
    const size_t inHead = std::min<size_t>(len, kPrefix);
    for (size_t i = 0; i < items.size(); ++i) {
        if (textMask && i < textMask->size() && !(*textMask)[i])
            continue;
        const std::string& key = items[i].key;
        if (key.size() != len || std::memcmp(prefix, key.data(), inHead) != 0)
            continue;
        if (len <= kPrefix)
            return (int)i;
        std::string text;
        if (readTstring(ts, text) && text == key)
            return (int)i;
    }
    return -1;
}

// One 16-byte read checks a string object's length and text prefix against a
// key; only keys longer than the prefix need a second full read. Used to
// recheck ptrToItem() entries in incremental() without two or three reads per
// entry.
bool keyTextMatches(uptr ts, const std::string& key) {
    if (!plausible(ts))
        return false;
    constexpr size_t kSkip = Offsets::LuauObject::string_data - Offsets::LuauObject::string_len;
    constexpr size_t kHead = 16;
    static_assert(kSkip >= 4 && kSkip < kHead, "string length and data must be next to each other");
    constexpr size_t kPrefix = kHead - kSkip;
    uint8_t head[kHead];
    if (!readBytes(ts + Offsets::LuauObject::string_len, head, sizeof(head)))
        return false;
    uint32_t len = 0;
    std::memcpy(&len, head, 4);
    if ((size_t)len != key.size())
        return false;
    const size_t inHead = std::min<size_t>(len, kPrefix);
    if (std::memcmp(head + kSkip, key.data(), inHead) != 0)
        return false;
    if (len <= kPrefix)
        return true;
    std::string text;
    return readTstring(ts, text) && text == key;
}

// Fallback for a build whose page roots moved: scan the whole head area and
// follow every plausible link like the old implementation did.
std::vector<Page> wideAllPages(const std::vector<uptr>& list) {
    std::vector<Page> out;
    std::unordered_set<uptr> queued;
    std::unordered_set<uptr> okPages;
    std::vector<uptr> todo;
    auto consider = [&](uptr addr) {
        if (plausible(addr) && queued.insert(addr).second)
            todo.push_back(addr);
    };
    for (uptr g : list) {
        uptr head[0x300 / 8]{};
        if (readBytes(g, head, sizeof(head))) {
            for (uptr p : head)
                consider(p);
        }
        auto walkRoot = [&](uptr root) {
            uptr p = 0;
            if (!read(g + root, p))
                return;
            for (int i = 0; i < 20000 && plausible(p); ++i) {
                if (okPages.count(p) || !queued.insert(p).second)
                    break;
                todo.push_back(p);
                uptr next = 0;
                if (!read(p + Offsets::LuauGlobal::page_next_all, next) || next == p)
                    break;
                p = next;
            }
        };
        walkRoot(Offsets::LuauGlobal::gcopages);
        walkRoot(Offsets::LuauGlobal::gcopages_large);
        for (uptr i = 0; i < (uptr)Offsets::LuauGlobal::gcopages_domain_count; ++i)
            walkRoot(Offsets::LuauGlobal::gcopages_domains + i * Offsets::LuauGlobal::gcopages_domain_stride);
    }
    while (!todo.empty()) {
        const uptr addr = todo.back();
        todo.pop_back();
        Page page{};
        uptr links[4]{};
        if (!readPage(addr, page, links))
            continue;
        okPages.insert(addr);
        out.push_back(page);
        for (uptr link : links) {
            if (link)
                consider(link);
        }
    }
    return out;
}

std::vector<Page> allPages() {
    std::vector<Page> out;
    const std::vector<uptr> list = globals();
    if (list.empty())
        return out;

    // Walk only the real all-pages roots and the links of the pages reached
    // from them. The old version also treated every plausible qword in the
    // first 0x300 bytes of a global as a page, which pulled in thousands of
    // random heap objects with false page headers and made the prepass read
    // about 2x more memory. Following every link of the reached pages keeps
    // the same coverage as the old walk without the random head seeds.
    std::unordered_set<uptr> seen;
    std::vector<uptr> todo;
    auto consider = [&](uptr addr) {
        if (plausible(addr) && seen.insert(addr).second)
            todo.push_back(addr);
    };
    auto walkRoot = [&](uptr root) {
        uptr p = 0;
        if (read(root, p) && plausible(p))
            consider(p);
    };
    for (uptr g : list) {
        walkRoot(g + Offsets::LuauGlobal::gcopages);
        walkRoot(g + Offsets::LuauGlobal::gcopages_large);
        for (uptr i = 0; i < (uptr)Offsets::LuauGlobal::gcopages_domain_count; ++i)
            walkRoot(g + Offsets::LuauGlobal::gcopages_domains + i * Offsets::LuauGlobal::gcopages_domain_stride);
    }
    while (!todo.empty()) {
        const uptr addr = todo.back();
        todo.pop_back();
        Page page{};
        uptr links[4]{};
        if (!readPage(addr, page, links)) {
            // One malformed header must not cut the all-pages chain short:
            // still follow its page_next_all link.
            uptr next = 0;
            if (read(addr + Offsets::LuauGlobal::page_next_all, next) && next && next != addr)
                consider(next);
            continue;
        }
        out.push_back(page);
        for (uptr link : links) {
            if (link)
                consider(link);
        }
    }
    bool anyTable = false;
    for (const Page& pg : out) {
        if (pg.block == 0x30) {
            anyTable = true;
            break;
        }
    }
    if (anyTable)
        return out;
    return wideAllPages(list);
}

} // namespace

namespace {

struct Hit {
    uptr table = 0;
    uptr node = 0;
    uptr slot = 0;
    uptr keyStr = 0;
    uptr page = 0;
    uint8_t lsz = 0;
    // Deep root found since the last validateAndWrite(): zero it right away.
    bool fresh = false;
};

// A 4-number layer table found under a deep "recoil" root. Cached per root
// so later zeroing passes only re-read these tables, not the whole graph.
struct DeepTable {
    uptr addr = 0;
    uptr node = 0;
    uptr array = 0;
    uint8_t lsz = 0;
};

struct DeepCacheEntry {
    Table root;
    std::vector<DeepTable> tables;
};

struct Entry {
    std::string key;
    bool isBool = false;
    bool deep = false;
    bool bucket = false;
    std::string sub;
    std::vector<Hit> hits;
    // Deep items: layer tables last found under each root table, so a re-zero
    // only checks those tables instead of walking the whole table graph.
    std::unordered_map<uptr, DeepCacheEntry> deepCache;
    // False while the item is parked (NaN target): its hits stay cached, and
    // switching it on zeroes deep roots right away again.
    bool active = true;
};

struct PageHdr {
    uint32_t size = 0;
    uint32_t block = 0;
    uptr freeList = 0;
    int32_t freeNext = 0;
    uint32_t busy = 0;
};

struct PageSnap {
    uptr addr = 0;
    uint32_t size = 0;
    uint64_t sig = 0;
    bool hasData = false;
    std::vector<uint64_t> hashes;
};

struct Watch {
    uptr table = 0;
    uptr page = 0;
    uint64_t sig = 0;
    uint8_t lsz = 0;
    int64_t expires = 0;
};

struct HeadSnap {
    uptr g = 0;
    std::vector<uint64_t> qwords;
};

struct SetCache {
    pid_t pid = 0;
    uptr base = 0;
    uptr game = 0;
    bool init = false;
    bool needText = true;
    std::vector<uptr> globals;
    std::vector<Entry> entries;
    std::unordered_map<uptr, int> ptrToItem;
    std::map<uptr, PageSnap> pages;
    // Table addresses that currently hold at least one hit. A changed heap
    // block without an entry here needs no hit-vector scan, which keeps the
    // page sweep cheap when a big heap has only a few matching tables.
    std::unordered_set<uptr> hitTables;
    // Newly discovered pages are scanned first on the next incremental pass,
    // so a live weapon table created mid-match is not stuck behind the whole
    // address-ordered sweep lap.
    std::vector<uptr> freshPages;
    // Last page checked by the budgeted incremental page sweep.
    uptr sweepNext = 0;
    std::unordered_map<uptr, Watch> watch;
    std::vector<HeadSnap> heads;
    std::vector<uptr> chainHeads;
    std::chrono::steady_clock::time_point lastFull{};
    std::chrono::steady_clock::time_point lastBfs{};
    std::chrono::steady_clock::time_point lastText{};
    // Counts validateAndWrite() calls; rotates the deep-root refresh slice.
    uint64_t deepPass = 0;
    // Write counters for diagnostics (see stats()).
    uint64_t wroteLast = 0;
    uint64_t wroteTotal = 0;
    uint64_t valueOkLast = 0;
    uint64_t deepZeroedLast = 0;
    uint64_t deepZeroedTotal = 0;
    int activeItemsLast = 0;
    int activeHitsLast = 0;
    int missingItemsLast = 0;
    int unmetLast = 0;
    // Stage timings of the last rebuild / validate pass (see stats()).
    double lastRebuildMs = 0;
    double lastIncrementalMs = 0;
    double lastPrepassMs = 0;
    double lastScanMs = 0;
    double lastValidateMs = 0;
    double lastDeepMs = 0;
    double lastDeadMs = 0;
    size_t lastPages = 0;
    uint64_t lastWriteCalls = 0;
    uint64_t lastWriteFast = 0;
    uint64_t lastWriteFallbacks = 0;
    uint64_t writeCallsTotal = 0;
    uint64_t writeFastTotal = 0;
    uint64_t writeFallbacksTotal = 0;
};

// Shared key-string cache for the rebuild workers: key-string pointer -> item
// index (-1 when no item matches). A readable miss is cached too, so a shared
// key string is read once by the workers instead of once per worker. Sharded
// so the workers rarely wait on each other.
struct TextCache {
    static constexpr size_t kShards = 32;
    static constexpr size_t kCap = 200000;
    struct Shard {
        std::mutex lock;
        std::unordered_map<uptr, int> map;
    };
    std::array<Shard, kShards> shards;
    std::atomic<size_t> entries{0};

    bool find(uptr key, int& out) {
        Shard& shard = shards[(key >> 4) % kShards];
        std::lock_guard hold(shard.lock);
        auto it = shard.map.find(key);
        if (it == shard.map.end())
            return false;
        out = it->second;
        return true;
    }
    void add(uptr key, int value) {
        if (entries.load(std::memory_order_relaxed) >= kCap)
            return;
        Shard& shard = shards[(key >> 4) % kShards];
        std::lock_guard hold(shard.lock);
        if (shard.map.emplace(key, value).second)
            entries.fetch_add(1, std::memory_order_relaxed);
    }
};

// Small open-addressing map for key-string pointer -> item index. The table
// scan looks up the key pointer of every hash node (millions per rebuild), so
// a flat probe is much faster than an unordered_map lookup. Only the handful
// of key strings of the item list are stored (interned once per VM).
struct FlatKeyMap {
    static constexpr size_t kCap = 1024; // power of two
    struct Slot {
        uptr key = 0;
        int value = -1;
    };
    std::array<Slot, kCap> slots{};
    // Overflow keys beyond kCap; normal item lists stay in the flat table.
    std::vector<std::pair<uptr, int>> overflow;

    static size_t bucket(uptr key) {
        uint64_t x = (uint64_t)key;
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33;
        return (size_t)x & (kCap - 1);
    }
    int find(uptr key) const {
        size_t i = bucket(key);
        for (size_t n = 0; n < kCap; ++n) {
            const Slot& s = slots[i];
            if (s.value < 0)
                return -1;
            if (s.key == key)
                return s.value;
            i = (i + 1) & (kCap - 1);
        }
        for (const auto& kv : overflow) {
            if (kv.first == key)
                return kv.second;
        }
        return -1;
    }
    void set(uptr key, int value) {
        size_t i = bucket(key);
        for (size_t n = 0; n < kCap; ++n) {
            Slot& s = slots[i];
            if (s.value < 0) {
                s.key = key;
                s.value = value;
                return;
            }
            if (s.key == key) {
                s.value = value;
                return;
            }
            i = (i + 1) & (kCap - 1);
        }
        for (auto& kv : overflow) {
            if (kv.first == key) {
                kv.second = value;
                return;
            }
        }
        overflow.emplace_back(key, value);
    }
    template <class Fn>
    void forEach(Fn&& fn) const {
        for (const Slot& s : slots) {
            if (s.value >= 0)
                fn(s.key, s.value);
        }
        for (const auto& kv : overflow)
            fn(kv.first, kv.second);
    }
};

// Where scanTable() stores what it finds: directly in a SetCache for the
// single-thread scans, or in one worker's local sink during a rebuild, which
// is merged into the cache after the workers finish.
struct CacheSink {
    explicit CacheSink(SetCache& cache) : c(cache) {}
    int lookupKey(uptr ks) const {
        auto it = c.ptrToItem.find(ks);
        return it == c.ptrToItem.end() ? -1 : it->second;
    }
    void addKey(uptr ks, int ki) { c.ptrToItem[ks] = ki; }
    std::unordered_set<uptr>& tables() { return c.hitTables; }
    std::vector<Hit>& hitsFor(size_t i) { return c.entries[i].hits; }
    SetCache& c;
};

struct ScanSink {
    explicit ScanSink(size_t count) : hits(count) {}
    int lookupKey(uptr ks) const { return keys.find(ks); }
    void addKey(uptr ks, int ki) { keys.set(ks, ki); }
    std::unordered_set<uptr>& tables() { return hitTables; }
    std::vector<Hit>& hitsFor(size_t i) { return hits[i]; }
    FlatKeyMap keys;
    std::unordered_set<uptr> hitTables;
    std::vector<std::vector<Hit>> hits;
};

// Sink for the rebuild pre-pass that only records key-string objects.
struct KeySink {
    void addKey(uptr ks, int ki) { keys.set(ks, ki); }
    FlatKeyMap keys;
};

std::mutex setLock;
std::vector<SetCache> setCaches;

// A numeric item with a NaN target is parked: its hits stay cached and valid,
// but nothing is written or zeroed for it. PF mods use this to keep one fixed
// item list while mods are toggled off and on, so a toggle never scans the heap.
bool parked(const Item& it) {
    return !it.isBool && std::isnan(it.num);
}

bool sameItems(const std::vector<Entry>& entries, const std::vector<Item>& items) {
    if (entries.size() != items.size())
        return false;
    for (size_t i = 0; i < items.size(); ++i) {
        const Entry& e = entries[i];
        const Item& it = items[i];
        // Only the key shape decides which hits a cache holds. Target values
        // (num, flag) are read from the fresh item list on every pass, so a
        // value change (a slider, or a mod switched off/on) reuses the cache
        // instead of forcing a full heap scan.
        if (e.key != it.key || e.isBool != it.isBool || e.deep != it.deep ||
            e.bucket != it.bucket || e.sub != it.sub)
            return false;
    }
    return true;
}

void fillCounts(const SetCache& c, std::vector<int>& out) {
    out.assign(c.entries.size(), 0);
    for (size_t i = 0; i < c.entries.size(); ++i)
        out[i] = static_cast<int>(c.entries[i].hits.size());
}

void fillStats(const SetCache& c, CacheStats& out) {
    out = CacheStats{};
    for (const Entry& e : c.entries)
        out.hits += static_cast<int>(e.hits.size());
    out.wroteLast = static_cast<int>(c.wroteLast);
    out.wroteTotal = static_cast<int>(c.wroteTotal);
    out.valueOkLast = static_cast<int>(c.valueOkLast);
    out.deepZeroedLast = static_cast<int>(c.deepZeroedLast);
    out.deepZeroedTotal = static_cast<int>(c.deepZeroedTotal);
    out.activeItemsLast = c.activeItemsLast;
    out.activeHitsLast = c.activeHitsLast;
    out.missingItemsLast = c.missingItemsLast;
    out.unmetLast = c.unmetLast;
    out.rebuildMs = c.lastRebuildMs;
    out.incrementalMs = c.lastIncrementalMs;
    out.prepassMs = c.lastPrepassMs;
    out.scanMs = c.lastScanMs;
    out.validateMs = c.lastValidateMs;
    out.deepMs = c.lastDeepMs;
    out.deadMs = c.lastDeadMs;
    out.pages = static_cast<int>(c.lastPages);
    out.writeCalls = static_cast<int>(c.lastWriteCalls);
    out.writeFast = static_cast<int>(c.lastWriteFast);
    out.writeFallbacks = static_cast<int>(c.lastWriteFallbacks);
    out.writeCallsTotal = static_cast<int>(c.writeCallsTotal);
    out.writeFastTotal = static_cast<int>(c.writeFastTotal);
    out.writeFallbacksTotal = static_cast<int>(c.writeFallbacksTotal);
    out.globals = static_cast<int>(c.globals.size());
}

// Last completed status per cache, so /pfmods/state keeps real counters while
// a pass holds setLock instead of falling back to zero-filled defaults.
struct StatusSnapshot {
    pid_t pid = 0;
    uptr base = 0;
    uptr game = 0;
    std::vector<Item> items;
    std::vector<int> counts;
    CacheStats stats;
};
std::mutex snapshotLock;
std::vector<StatusSnapshot> snapshots;

bool sameShape(const std::vector<Item>& left, const std::vector<Item>& right) {
    if (left.size() != right.size())
        return false;
    for (size_t i = 0; i < left.size(); ++i) {
        const Item& a = left[i];
        const Item& b = right[i];
        if (a.key != b.key || a.isBool != b.isBool || a.deep != b.deep ||
            a.bucket != b.bucket || a.sub != b.sub)
            return false;
    }
    return true;
}

void publishSnapshot(const SetCache& c, const std::vector<Item>& items) {
    StatusSnapshot snap;
    snap.pid = c.pid;
    snap.base = c.base;
    snap.game = c.game;
    snap.items = items;
    fillCounts(c, snap.counts);
    fillStats(c, snap.stats);
    std::lock_guard hold(snapshotLock);
    snapshots.erase(std::remove_if(snapshots.begin(), snapshots.end(), [&](const StatusSnapshot& s) {
        return s.pid == snap.pid && s.base == snap.base && s.game == snap.game && sameShape(s.items, items);
    }), snapshots.end());
    if (snapshots.size() >= 16)
        snapshots.erase(snapshots.begin());
    snapshots.push_back(std::move(snap));
}

void pruneSnapshots(pid_t pid, uptr base, uptr game) {
    std::lock_guard hold(snapshotLock);
    snapshots.erase(std::remove_if(snapshots.begin(), snapshots.end(), [&](const StatusSnapshot& s) {
        if (s.pid != pid || s.base != base || s.game != game)
            return true;
        for (const SetCache& c : setCaches) {
            if (c.pid == s.pid && c.base == s.base && c.game == s.game && sameItems(c.entries, s.items))
                return false;
        }
        return true;
    }), snapshots.end());
}

bool readHdr(uptr addr, PageHdr& h) {
    uint8_t b[0x40];
    if (!plausible(addr) || !readBytes(addr, b, sizeof(b)))
        return false;
    std::memcpy(&h.size, b + 0x20, 4);
    std::memcpy(&h.block, b + 0x24, 4);
    std::memcpy(&h.freeList, b + 0x28, 8);
    std::memcpy(&h.freeNext, b + 0x30, 4);
    std::memcpy(&h.busy, b + 0x34, 4);
    if (h.size < 0x40 || h.size > 0x10000000)
        return false;
    if (h.block < 16 || h.block > h.size - 0x40)
        return false;
    if ((h.size - 0x40) / h.block < 1)
        return false;
    return true;
}

uint64_t pageSig(const PageHdr& h) {
    uint64_t x = (uint64_t)h.freeList;
    x ^= ((uint64_t)(uint32_t)h.freeNext << 32) ^ ((uint64_t)h.busy << 7) ^ ((uint64_t)h.block << 3) ^ ((uint64_t)h.size << 17);
    x *= 0x9e3779b97f4a7c15ull;
    return x ^ (x >> 29);
}

// Hash only the parts of a table block that change its key layout. The GC
// mark and gclist fields change on almost every collection and are ignored.
uint64_t blockSig(const uint8_t* b) {
    uint64_t h = 1469598103934665603ull;
    auto add = [&](const uint8_t* p, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    };
    if (b[Offsets::LuauObject::tt] == ttTable) {
        add(b, 1);
        add(b + 4, 12);
        add(b + 0x10, 8);
        add(b + 0x20, 16);
    } else {
        // Other blocks (mostly strings) hash all 48 bytes; mix them as six
        // words so a page rescan does not run the byte loop at every block.
        for (size_t o = 0; o < 0x30; o += 8) {
            uint64_t w = 0;
            std::memcpy(&w, b + o, 8);
            h ^= w;
            h *= 1099511628211ull;
            h ^= h >> 29;
        }
    }
    return h;
}

template <class Sink>
void collectKeyString(Sink& sink, const std::vector<Item>& items, uptr addr, const uint8_t* b, uint32_t block) {
    const size_t data = Offsets::LuauObject::string_data;
    if (block < data + 1)
        return;
    uint32_t len = 0;
    std::memcpy(&len, b + Offsets::LuauObject::string_len, 4);
    if (!len || len > block - data)
        return;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].key.size() == len && std::memcmp(b + data, items[i].key.data(), len) == 0) {
            sink.addKey(addr, (int)i);
            return;
        }
    }
}

bool allKeysKnown(const SetCache& c, const std::vector<Item>& items) {
    std::vector<char> seen(items.size(), 0);
    for (const auto& kv : c.ptrToItem) {
        if (kv.second >= 0 && (size_t)kv.second < items.size())
            seen[(size_t)kv.second] = 1;
    }
    for (size_t i = 0; i < items.size(); ++i) {
        // Parked (off) items write nothing and their key may not exist in the
        // heap yet, so they must not keep text matching on forever.
        if (!seen[i] && !parked(items[i]))
            return false;
    }
    return true;
}

void removeTableHits(SetCache& c, uptr table) {
    if (!c.hitTables.erase(table))
        return;
    for (Entry& e : c.entries) {
        auto& hits = e.hits;
        hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const Hit& h) { return h.table == table; }), hits.end());
    }
}

// Drop hitTables entries that no longer have any cached hit. Hits are removed
// per table (dead table rescan) or per page (sweep), so refresh the set from
// the remaining hits for the affected tables only.
void pruneHitTables(SetCache& c, std::vector<uptr> tables) {
    std::sort(tables.begin(), tables.end());
    tables.erase(std::unique(tables.begin(), tables.end()), tables.end());
    for (uptr table : tables) {
        if (!table || !c.hitTables.count(table))
            continue;
        bool any = false;
        for (const Entry& e : c.entries) {
            for (const Hit& h : e.hits) {
                if (h.table == table) {
                    any = true;
                    break;
                }
            }
            if (any)
                break;
        }
        if (!any)
            c.hitTables.erase(table);
    }
}

void removePageHits(SetCache& c, uptr page) {
    std::vector<uptr> tables;
    for (Entry& e : c.entries) {
        auto& hits = e.hits;
        for (const Hit& h : hits) {
            if (h.page == page && h.table)
                tables.push_back(h.table);
        }
        hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const Hit& h) { return h.page == page; }), hits.end());
    }
    pruneHitTables(c, std::move(tables));
    for (auto it = c.watch.begin(); it != c.watch.end();) {
        if (it->second.page == page)
            it = c.watch.erase(it);
        else
            ++it;
    }
}

// New tables are watched for a short time so a table that is created empty
// and filled a few instructions later is still found immediately.
void addWatch(SetCache& c, uptr table, uptr page, const uint8_t* block, int64_t nowMs) {
    if (block[Offsets::LuauObject::tt] != ttTable)
        return;
    const uint8_t lsz = block[Offsets::LuauObject::table_lsz];
    if (lsz > 18)
        return;
    Watch w;
    w.table = table;
    w.page = page;
    w.sig = blockSig(block);
    w.lsz = lsz;
    w.expires = nowMs + 1200;
    c.watch[table] = w;
    if (c.watch.size() <= 512)
        return;
    // Evict the oldest entry, never the table just added.
    auto victim = c.watch.end();
    for (auto it = c.watch.begin(); it != c.watch.end(); ++it) {
        if (it->first == table)
            continue;
        if (victim == c.watch.end() || it->second.expires < victim->second.expires)
            victim = it;
    }
    if (victim != c.watch.end())
        c.watch.erase(victim);
}

// Zero the recoil impulse inside a table stored under the "recoil" key. A
// recoil table holds camera, rotation and translation sections; every axis
// holds layer tables {damping, speed, impulseMean, impulseVariance}. The kick
// the player sees is the impulse, so slots 3 and 4 are set to 0. Damping,
// speed and delays stay intact, so the recoil springs stay valid.
//
// Luau tables with an empty hash part (every axis table, and every layer
// tuple) keep the shared dummy node pointer inside the Roblox module.
// parseTable() accepts that dummy node for them and their hash-node walk is
// skipped; only the array part is read.
// Returns how many impulse slots were written to 0.
int zeroRecoil(uptr root, std::vector<DeepTable>* out = nullptr, int* failed = nullptr) {
    thread_local std::vector<uint8_t> nodes;
    std::unordered_set<uptr> seen;
    std::vector<uptr> todo;
    todo.push_back(root);
    int tables = 0;
    int zeroed = 0;
    while (!todo.empty() && tables < 1024) {
        const uptr addr = todo.back();
        todo.pop_back();
        if (!plausible(addr)) {
            if (failed)
                ++*failed;
            continue;
        }
        if (!seen.insert(addr).second)
            continue;
        uint8_t b[0x30];
        Table t{};
        if (!readBytes(addr, b, sizeof(b)) || !parseTable(b, t, true)) {
            if (failed)
                ++*failed;
            continue;
        }
        ++tables;
        if (t.sizearray > 0 && t.sizearray <= 16) {
            const size_t count = (size_t)t.sizearray;
            uint8_t arr[16 * 16];
            const bool arrayOk = plausible(t.array) && readBytes(t.array, arr, count * 16);
            if (!arrayOk && failed)
                ++*failed;
            if (arrayOk) {
                bool layer = count == 4;
                for (size_t i = 0; i < 4 && layer; ++i) {
                    int32_t vtt = 0;
                    std::memcpy(&vtt, arr + i * 16 + 12, 4);
                    layer = (vtt & 0xF) == tvNumber;
                }
                if (layer) {
                    if (out)
                        out->push_back(DeepTable{addr, t.node, t.array, t.lsz});
                    for (size_t i = 2; i < 4; ++i) {
                        double cur = 0;
                        std::memcpy(&cur, arr + i * 16, 8);
                        if (cur == 0.0)
                            continue;
                        // Recheck the table and the slot right before the write
                        // so a block freed or reused by GC after the bulk read
                        // is skipped.
                        uint8_t hdr[0x30];
                        Table now{};
                        if (!readBytes(addr, hdr, sizeof(hdr)) || !parseTable(hdr, now, true) ||
                            now.lsz != t.lsz || now.sizearray != 4 || now.node != t.node || now.array != t.array) {
                            if (failed)
                                ++*failed;
                            continue;
                        }
                        uint8_t slot[16];
                        if (!readBytes(t.array + (uptr)i * 16, slot, sizeof(slot))) {
                            if (failed)
                                ++*failed;
                            continue;
                        }
                        int32_t tag = 0;
                        double live = 0;
                        std::memcpy(&tag, slot + 12, 4);
                        std::memcpy(&live, slot, 8);
                        if ((tag & 0xF) != tvNumber) {
                            if (failed)
                                ++*failed;
                            continue;
                        }
                        if (live == 0.0)
                            continue;
                        const double zero = 0.0;
                        if (writeBytes(t.array + (uptr)i * 16, &zero, sizeof(zero)))
                            ++zeroed;
                        else if (failed)
                            ++*failed;
                    }
                }
                for (size_t i = 0; i < count; ++i) {
                    int32_t vtt = 0;
                    std::memcpy(&vtt, arr + i * 16 + 12, 4);
                    if ((vtt & 0xF) != ttTable)
                        continue;
                    uptr child = 0;
                    std::memcpy(&child, arr + i * 16, 8);
                    if (child)
                        todo.push_back(child);
                }
            }
        }
        // Dummy nodes (inside the module) have no hash entries to walk.
        if (inModule(t.node))
            continue;
        size_t nodeBytes = 0;
        if (!readNodesInto(t, nodes, nodeBytes)) {
            if (failed)
                ++*failed;
            continue;
        }
        for (size_t o = 0; o + Offsets::LuauObject::node_size <= nodeBytes; o += Offsets::LuauObject::node_size) {
            int32_t vtt = 0;
            std::memcpy(&vtt, &nodes[o + Offsets::LuauObject::tv_tt], 4);
            if ((vtt & 0xF) != ttTable)
                continue;
            const uptr child = u64(&nodes[o]);
            if (child)
                todo.push_back(child);
        }
    }
    // Stopping at the walk cap leaves reachable tables unvisited; report it so
    // the pass does not claim completion while impulse slots can remain.
    if (!todo.empty() && failed)
        ++*failed;
    return zeroed;
}

// Zero impulse slots of a cached recoil root. Every cached layer table and
// the root header are checked first; false means the structure changed and
// the caller must walk the graph again.
bool zeroRecoilCached(uptr rootAddr, const DeepCacheEntry& cache, int& zeroed, int* failed = nullptr) {
    uint8_t hdr[0x30];
    Table rt{};
    if (!readBytes(rootAddr, hdr, sizeof(hdr)) || !parseTable(hdr, rt, true))
        return false;
    if (rt.node != cache.root.node || rt.array != cache.root.array || rt.sizearray != cache.root.sizearray || rt.lsz != cache.root.lsz)
        return false;
    for (const DeepTable& dt : cache.tables) {
        Table cur{};
        if (!readBytes(dt.addr, hdr, sizeof(hdr)) || !parseTable(hdr, cur, true))
            return false;
        if (cur.node != dt.node || cur.array != dt.array || cur.sizearray != 4 || cur.lsz != dt.lsz)
            return false;
        if (!plausible(cur.array))
            return false;
        uint8_t arr[64];
        if (!readBytes(cur.array, arr, sizeof(arr)))
            return false;
        for (size_t i = 0; i < 4; ++i) {
            int32_t vtt = 0;
            std::memcpy(&vtt, arr + i * 16 + 12, 4);
            if ((vtt & 0xF) != tvNumber)
                return false;
        }
        for (size_t i = 2; i < 4; ++i) {
            double live = 0;
            std::memcpy(&live, arr + i * 16, 8);
            if (live == 0.0)
                continue;
            // Recheck the table header and the slot right before the write
            // like zeroRecoil() does, so a reused table is never zeroed.
            uint8_t hdr2[0x30];
            Table again{};
            if (!readBytes(dt.addr, hdr2, sizeof(hdr2)) || !parseTable(hdr2, again, true) ||
                again.node != dt.node || again.array != dt.array || again.sizearray != 4 || again.lsz != dt.lsz)
                return false;
            uint8_t slot[16];
            int32_t tag = 0;
            if (!readBytes(cur.array + (uptr)i * 16, slot, sizeof(slot)))
                return false;
            std::memcpy(&tag, slot + 12, 4);
            std::memcpy(&live, slot, 8);
            if ((tag & 0xF) != tvNumber || live == 0.0)
                continue;
            const double zero = 0.0;
            if (writeBytes(cur.array + (uptr)i * 16, &zero, sizeof(zero)))
                ++zeroed;
            else if (failed)
                ++*failed;
        }
    }
    return true;
}

// Find a hash key in a parsed table whose value is a table. Returns false
// when the key is missing or does not hold a table.
bool childTable(const Table& t, const std::string& name, uptr& out) {
    if (inModule(t.node))
        return false;
    thread_local std::vector<uint8_t> nodes;
    size_t nodeBytes = 0;
    if (!readNodesInto(t, nodes, nodeBytes))
        return false;
    const uint8_t* data = nodes.data();
    for (size_t o = 0; o + Offsets::LuauObject::node_size <= nodeBytes; o += Offsets::LuauObject::node_size) {
        const uint8_t* nb = data + o;
        if ((nb[Offsets::LuauObject::node_keytt] & 0xF) != tvString)
            continue;
        const uptr ks = u64(nb + Offsets::LuauObject::node_key);
        std::string key;
        if (!readTstring(ks, key) || key != name)
            continue;
        int32_t vtt = 0;
        std::memcpy(&vtt, &nb[Offsets::LuauObject::tv_tt], 4);
        if ((vtt & 0xF) != ttTable)
            return false;
        out = u64(nb);
        return out != 0;
    }
    return false;
}

// Fisch reel modifiers: ReelController:Update recomputes barSize (and the
// other reel fields) every frame from _active_modifiers[name] buckets, so the
// stored bucket number is what has to change; the scalar reel field is
// overwritten before the UI reads it. This writes target into the first
// number of _active_modifiers[name].add (Lua index 1). Returns true when that
// slot holds target after the call.
bool applyBucket(uptr modifiers, const std::string& name, double target) {
    uint8_t b[0x30];
    Table am{};
    if (!plausible(modifiers) || !readBytes(modifiers, b, sizeof(b)) || !parseTable(b, am, false))
        return false;
    uptr modTable = 0;
    if (!childTable(am, name, modTable))
        return false;
    Table mt{};
    if (!readBytes(modTable, b, sizeof(b)) || !parseTable(b, mt, false))
        return false;
    uptr addTable = 0;
    if (!childTable(mt, "add", addTable))
        return false;
    Table at{};
    if (!readBytes(addTable, b, sizeof(b)) || !parseTable(b, at, true))
        return false;
    if (at.sizearray < 1 || !plausible(at.array))
        return false;
    uint8_t slot[16];
    if (!readBytes(at.array, slot, sizeof(slot)))
        return false;
    int32_t vtt = 0;
    std::memcpy(&vtt, slot + 12, 4);
    if ((vtt & 0xF) != tvNumber)
        return false;
    double cur = 0;
    std::memcpy(&cur, slot, 8);
    if (std::memcmp(&cur, &target, 8) == 0)
        return true;
    // Recheck the referenced table and slot right before writing so a freed
    // or reused block is skipped.
    uint8_t b2[0x30];
    Table at2{};
    uint8_t slot2[16];
    if (!readBytes(addTable, b2, sizeof(b2)) || !parseTable(b2, at2, true) ||
        at2.array != at.array || at2.sizearray != at.sizearray ||
        !readBytes(at.array, slot2, sizeof(slot2)) || std::memcmp(slot2, slot, sizeof(slot)) != 0)
        return false;
    if (!writeBytes(at.array, &target, sizeof(target)))
        return false;
    return true;
}

template <class Sink>
int scanTable(Sink& sink, const std::vector<Item>& items, uptr tableAddr, uptr pageAddr, const uint8_t* block,
    bool allowText, const std::vector<char>* textMask, TextCache* textCache, bool verifyBlock) {
    Table t{};
    if (!tableFromBlock(block, t))
        return 0;
    thread_local std::vector<uint8_t> nodes;
    size_t nodeBytes = 0;
    if (!readNodesInto(t, nodes, nodeBytes))
        return 0;
    if (verifyBlock) {
        uint8_t after[0x30];
        if (!readBytes(tableAddr, after, sizeof(after)))
            return 0;
        Table t2{};
        if (!tableFromBlock(after, t2) || t2.node != t.node || t2.lsz != t.lsz)
            return 0;
    }
    const size_t count = items.size();
    int found = 0;
    const uint8_t* data = nodes.data();
    for (size_t o = 0; o + Offsets::LuauObject::node_size <= nodeBytes; o += Offsets::LuauObject::node_size) {
        const uint8_t* nb = data + o;
        if ((nb[Offsets::LuauObject::node_keytt] & 0xF) != tvString)
            continue;
        const uptr ks = u64(nb + Offsets::LuauObject::node_key);
        int ki = sink.lookupKey(ks);
        if (ki >= 0 && (size_t)ki >= count)
            ki = -1;
        if (ki < 0 && allowText) {
            int matched = -1;
            const bool cached = textCache && textCache->find(ks, matched);
            if (!cached) {
                bool readable = false;
                matched = matchKey(ks, items, textMask, readable);
                if (textCache && readable)
                    textCache->add(ks, matched);
            }
            if (matched >= 0 && (size_t)matched < count) {
                ki = matched;
                sink.addKey(ks, ki);
            }
        }
        if (ki < 0)
            continue;
        int32_t vtt = 0;
        std::memcpy(&vtt, &nb[Offsets::LuauObject::tv_tt], 4);
        const int kind = vtt & 0xF;
        const Item& it = items[(size_t)ki];
        if (it.deep) {
            // Record the table root as a hit: validateAndWrite() zeroes it on
            // every call, so an impulse the game rewrites (or a table re-created
            // in place) stays zeroed.
            if (kind != ttTable)
                continue;
            Hit h;
            h.table = tableAddr;
            h.node = t.node;
            h.slot = t.node + o;
            h.keyStr = ks;
            h.page = pageAddr;
            h.lsz = t.lsz;
            h.fresh = true;
            sink.tables().insert(tableAddr);
            sink.hitsFor((size_t)ki).push_back(h);
            ++found;
            continue;
        }
        if (it.bucket) {
            // Any table value under the key is kept as a hit: the bucket list
            // may not be filled yet (the game builds it right after creating
            // the table) and validateAndWrite retries the bucket write every
            // call.
            if (kind == ttTable) {
                if (!parked(it))
                    applyBucket(u64(nb), it.sub, it.num);
                Hit h;
                h.table = tableAddr;
                h.node = t.node;
                h.slot = t.node + o;
                h.keyStr = ks;
                h.page = pageAddr;
                h.lsz = t.lsz;
                sink.tables().insert(tableAddr);
                sink.hitsFor((size_t)ki).push_back(h);
                ++found;
            }
            continue;
        }
        if ((it.isBool && kind == tvBool) || (!it.isBool && kind == tvNumber)) {
            Hit h;
            h.table = tableAddr;
            h.node = t.node;
            h.slot = t.node + o;
            h.keyStr = ks;
            h.page = pageAddr;
            h.lsz = t.lsz;
            sink.tables().insert(tableAddr);
            sink.hitsFor((size_t)ki).push_back(h);
            ++found;
        }
    }
    return found;
}

// Percent spans of one setgc() pass on the UI loading bar: the page scan of a
// rebuild fills the first part, validateAndWrite() the hits and dead tables
// the rest. The bar therefore keeps moving through the write phase after the
// scan instead of sitting at 99% while hits are checked and written.
constexpr int kScanHi = 70;
constexpr int kHitsMid = 90;
constexpr int kHitsHi = 96;
constexpr int kWriteHi = 99;

void rebuild(SetCache& c, const std::vector<Item>& items, pid_t pid, uptr base, uptr game, Progress* progress) {
    const auto rbStart = std::chrono::steady_clock::now();
    if (progress)
        progress->reset();
    c = SetCache{};
    c.pid = pid;
    c.base = base;
    c.game = game;
    for (const Item& item : items) {
        Entry e;
        e.key = item.key;
        e.isBool = item.isBool;
        e.deep = item.deep;
        e.bucket = item.bucket;
        e.sub = item.sub;
        c.entries.push_back(std::move(e));
    }
    c.globals = globals();
    c.lastFull = std::chrono::steady_clock::now();
    c.lastBfs = c.lastFull;
    c.lastText = c.lastFull;
    c.init = true;
    for (uptr g : c.globals) {
        uptr head = 0;
        read(g + Offsets::LuauGlobal::gcopages, head);
        c.chainHeads.push_back(head);
    }
    if (c.globals.empty())
        return;

    const size_t dataOff = Offsets::LuauObject::page_data;
    const std::vector<Page> all = allPages();
    // Keep only the pages this scan can read, so the workers never touch a
    // page that is too small, too large or holds a different block size.
    std::vector<Page> workPages;
    for (const Page& pg : all) {
        if (pg.block != 0x30)
            continue;
        if (pg.size <= dataOff || pg.size > 0x400000)
            continue;
        const size_t count = (pg.size - dataOff) / pg.block;
        if (count < 1 || count > 0x20000)
            continue;
        workPages.push_back(pg);
    }

    // Key strings are separate Luau GC objects; a key of n bytes lives in a
    // block of 0x18 + n + 1 bytes or more. One read pass over the small-block
    // pages finds every key-string pointer before any table is scanned, so the
    // table scan itself only needs pointer lookups against a tiny map instead
    // of a text read / shared cache lock for every node key. Keys longer than
    // the small-block coverage keep the old text-matching path.
    std::vector<char> textMask(items.size(), 0);
    FlatKeyMap preKeys;
    // 0x30 pages whose prepass read failed; workers retry keys there.
    std::unordered_set<uptr> missedPrepass;
    constexpr uint32_t kMaxKeyBlock = 0x40;
    constexpr size_t kMaxInlineKey = kMaxKeyBlock - Offsets::LuauObject::string_data - 1;
    bool allowText = false;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].key.size() > kMaxInlineKey) {
            textMask[i] = 1;
            allowText = true;
        }
    }
    const auto rbScanStart = std::chrono::steady_clock::now();
    std::vector<Page> smallPages;
    for (const Page& pg : all) {
        if (pg.block < 0x20 || pg.block > kMaxKeyBlock)
            continue;
        if (pg.size <= dataOff || pg.size > 0x400000)
            continue;
        const size_t count = (pg.size - dataOff) / pg.block;
        if (count < 1 || count > 0x20000)
            continue;
        smallPages.push_back(pg);
    }
    // The prepass is split over workers too: each one maps the key strings of
    // its pages and the maps merge afterwards.
    {
        const unsigned keyHw = std::thread::hardware_concurrency();
        size_t keyWorkers = 1;
        if (smallPages.size() >= 32 && keyHw > 1)
            keyWorkers = std::clamp<size_t>(keyHw - 1, 1, 10);
        keyWorkers = std::min(keyWorkers, smallPages.size());
        if (keyWorkers < 1)
            keyWorkers = 1;
        std::vector<KeySink> keySinks(keyWorkers);
        std::vector<std::vector<uptr>> missedLists(keyWorkers);
        std::atomic<size_t> nextSmall{0};
        auto keyWork = [&](size_t wi) {
            KeySink& keySink = keySinks[wi];
            auto& missed = missedLists[wi];
            std::vector<uint8_t> sbuf;
            for (;;) {
                const size_t index = nextSmall.fetch_add(1);
                if (index >= smallPages.size())
                    break;
                const Page& pg = smallPages[index];
                const size_t count = (pg.size - dataOff) / pg.block;
                sbuf.resize(count * pg.block);
                if (!readBytes(pg.addr + dataOff, sbuf.data(), sbuf.size())) {
                    missed.push_back(pg.addr);
                    continue;
                }
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t* b = sbuf.data() + i * pg.block;
                    if (b[Offsets::LuauObject::tt] == ttString)
                        collectKeyString(keySink, items, pg.addr + dataOff + i * pg.block, b, pg.block);
                }
            }
        };
        if (keyWorkers == 1) {
            keyWork(0);
        } else {
            memory::Target target = workerTarget(memory::processHandle(), pid, base);
            std::vector<std::thread> threads;
            threads.reserve(keyWorkers - 1);
            for (size_t wi = 1; wi < keyWorkers; ++wi) {
                try {
                    threads.emplace_back([&, wi, target]() mutable {
                        memory::use(&target);
                        keyWork(wi);
                    });
                } catch (...) {
                    break;
                }
            }
            keyWork(0);
            for (auto& thread : threads)
                thread.join();
        }
        for (size_t wi = 0; wi < keyWorkers; ++wi) {
            keySinks[wi].keys.forEach([&](uptr key, int value) { preKeys.set(key, value); });
            for (uptr page : missedLists[wi])
                missedPrepass.insert(page);
        }
    }
    const auto rbPreEnd = std::chrono::steady_clock::now();
    // The last step is the write phase that follows the page scan, so the bar
    // never shows the end of the scan span before the values are written.
    const int64_t steps = static_cast<int64_t>(workPages.size()) + 1;

    // The scan is dominated by small reads and block hashing, so the pages are
    // split over a few workers. Each worker fills its own hit sink and key
    // cache; everything merges into the cache after all workers finish.
    const unsigned hardware = std::thread::hardware_concurrency();
    size_t workers = 1;
    if (workPages.size() >= 16 && hardware > 1)
        workers = std::clamp<size_t>(hardware - 1, 1, 10);
    workers = std::min(workers, workPages.size());
    if (workers < 1)
        workers = 1;
    std::atomic<size_t> nextPage{0};
    std::atomic<int64_t> donePages{0};
    std::vector<ScanSink> sinks;
    sinks.reserve(workers);
    for (size_t i = 0; i < workers; ++i) {
        sinks.emplace_back(items.size());
        sinks.back().keys = preKeys;
    }
    std::vector<std::vector<std::pair<uptr, PageSnap>>> snaps(workers);
    TextCache textCache;

    auto work = [&](size_t wi) {
        ScanSink& sink = sinks[wi];
        auto& localSnaps = snaps[wi];
        std::vector<uint8_t> buf;
        for (;;) {
            const size_t index = nextPage.fetch_add(1);
            if (index >= workPages.size())
                break;
            const Page& pg = workPages[index];
            const size_t count = (pg.size - dataOff) / pg.block;
            PageHdr before{};
            const bool beforeOk = readHdr(pg.addr, before) && before.block == 0x30;
            buf.resize(count * pg.block);
            PageHdr after{};
            if (readBytes(pg.addr + dataOff, buf.data(), buf.size())) {
                PageSnap snap;
                snap.addr = pg.addr;
                snap.size = pg.size;
                snap.hashes.assign(count, 0);
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t* b = buf.data() + i * pg.block;
                    const uptr addr = pg.addr + dataOff + i * pg.block;
                    snap.hashes[i] = blockSig(b);
                    const uint8_t tt = b[Offsets::LuauObject::tt];
                    // The prepass mapped the key strings of every page it could
                    // read; a page whose prepass read failed falls back to the
                    // per-page string pass here.
                    if (tt == ttString && !missedPrepass.empty() && missedPrepass.count(pg.addr))
                        collectKeyString(sink, items, addr, b, pg.block);
                    if (tt == ttTable)
                        scanTable(sink, items, addr, pg.addr, b, allowText, &textMask, &textCache, false);
                }
                if (beforeOk && readHdr(pg.addr, after) && after.block == 0x30 && pageSig(before) == pageSig(after)) {
                    snap.sig = pageSig(after);
                    snap.hasData = true;
                }
                localSnaps.emplace_back(pg.addr, std::move(snap));
            }
            if (progress)
                progress->set(donePages.fetch_add(1) + 1, steps, 0, kScanHi);
        }
    };

    if (workers == 1) {
        work(0);
    } else {
        // Worker threads do not inherit the calling thread's memory target, so
        // each one points at the same process for its small reads.
        memory::Target target = workerTarget(memory::processHandle(), pid, base);
        std::vector<std::thread> threads;
        threads.reserve(workers - 1);
        for (size_t wi = 1; wi < workers; ++wi) {
            try {
                threads.emplace_back([&, wi, target]() mutable {
                    memory::use(&target);
                    work(wi);
                });
            } catch (...) {
                break;
            }
        }
        work(0);
        for (auto& thread : threads)
            thread.join();
    }

    const auto rbWorkEnd = std::chrono::steady_clock::now();
    for (size_t wi = 0; wi < workers; ++wi) {
        sinks[wi].keys.forEach([&](uptr key, int value) { c.ptrToItem.emplace(key, value); });
        for (uptr t : sinks[wi].hitTables)
            c.hitTables.insert(t);
        for (size_t i = 0; i < c.entries.size() && i < items.size(); ++i) {
            auto& from = sinks[wi].hits[i];
            auto& to = c.entries[i].hits;
            to.insert(to.end(), std::make_move_iterator(from.begin()), std::make_move_iterator(from.end()));
        }
        for (auto& page : snaps[wi])
            c.pages.emplace(page.first, std::move(page.second));
    }
    c.needText = !allKeysKnown(c, items);
    const auto rbEnd = std::chrono::steady_clock::now();
    c.lastRebuildMs = std::chrono::duration<double, std::milli>(rbEnd - rbStart).count();
    c.lastPrepassMs = std::chrono::duration<double, std::milli>(rbPreEnd - rbScanStart).count();
    c.lastScanMs = std::chrono::duration<double, std::milli>(rbWorkEnd - rbPreEnd).count();
    c.lastPages = workPages.size();
}

int validateAndWrite(SetCache& c, const std::vector<Item>& items, int64_t nowMs, Progress* progress = nullptr, int progressLo = kScanHi) {
    const auto vStart = std::chrono::steady_clock::now();
    const memory::WriteStats wBefore = memory::writeStats();
    // Map the rebuild hit/deep/write spans (70..99) onto progressLo..99, so a
    // cached incremental pass fills 0..99 while a full rebuild keeps 70..99.
    const int hitLo = progressLo;
    const int hitMid = progressLo + (kHitsMid - kScanHi) * (kWriteHi - progressLo) / (kWriteHi - kScanHi);
    const int deepHi = progressLo + (kHitsHi - kScanHi) * (kWriteHi - progressLo) / (kWriteHi - kScanHi);
    double deepMs = 0;
    int valid = 0;
    c.valueOkLast = 0;
    c.deepZeroedLast = 0;
    c.activeItemsLast = 0;
    c.activeHitsLast = 0;
    c.missingItemsLast = 0;
    c.unmetLast = 0;
    std::vector<uptr> deadTables;
    int64_t totalHits = 0;
    for (const Entry& e : c.entries)
        totalHits += (int64_t)e.hits.size();
    int64_t seenHits = 0;
    // Writes only when the value read with the node differs, and re-reads the
    // slot right before the write so a slot that changed meanwhile is skipped.
    // Returns 1 when the slot already holds the target, 2 when it was written,
    // 0 when it could not be written.
    auto writeSlot = [](const Hit& h, const Item& it, const uint8_t* node) -> int {
        uint8_t slot[16];
        int32_t tag = 0;
        if (it.isBool) {
            uint32_t cur = 0;
            std::memcpy(&cur, node, 4);
            const uint32_t want = it.flag ? 1u : 0u;
            if ((cur != 0) == (want != 0))
                return 1;
            if (!readBytes(h.slot, slot, sizeof(slot)))
                return 0;
            std::memcpy(&tag, slot + 12, 4);
            if ((tag & 0xF) != tvBool)
                return 0;
            return writeBytes(h.slot, &want, sizeof(want)) ? 2 : 0;
        }
        double cur = 0;
        std::memcpy(&cur, node, 8);
        if (cur == it.num)
            return 1;
        if (!readBytes(h.slot, slot, sizeof(slot)))
            return 0;
        std::memcpy(&tag, slot + 12, 4);
        if ((tag & 0xF) != tvNumber)
            return 0;
        return writeBytes(h.slot, &it.num, sizeof(it.num)) ? 2 : 0;
    };
    // One table header check per table and call, not one per hit. The map
    // keeps the node pointer and lsz it was checked with, so a hit from a
    // rehashed table is still rejected.
    std::unordered_map<uptr, std::pair<uptr, uint8_t>> goodTables;
    std::unordered_set<uptr> badTables;
    // Deep recoil roots: zero fresh roots at once and a rotating 1/8 slice per
    // call, so a root rewritten in place is zeroed again within a few calls
    // without walking every root on every pass.
    constexpr uint64_t kDeepRefresh = 8;
    uint64_t deepSeen = 0;
    int wrote = 0;
    struct DeepTask {
        uptr root = 0;
        const DeepCacheEntry* cached = nullptr;
        size_t entryIndex = 0;
        bool full = false; // walk the whole graph instead of the cache
    };
    std::vector<DeepTask> deepTasks;
    // Deep entries are validated last, so their parallel zeroing phase has the
    // last progress span before the dead-table rescans.
    std::vector<size_t> order;
    order.reserve(c.entries.size());
    for (size_t i = 0; i < c.entries.size() && i < items.size(); ++i)
        if (!c.entries[i].deep)
            order.push_back(i);
    for (size_t i = 0; i < c.entries.size() && i < items.size(); ++i)
        if (c.entries[i].deep)
            order.push_back(i);
    for (size_t oi = 0; oi < order.size(); ++oi) {
        const size_t i = order[oi];
        const Item& it = items[i];
        Entry& entry = c.entries[i];
        const bool off = parked(it);
        const bool activated = !entry.active && !off;
        entry.active = !off;
        auto& hits = entry.hits;
        const size_t hitCount = hits.size();
        if (off) {
            // Parked mod: keep the cached hits untouched. They are validated
            // when the mod is switched on, and the page sweep drops them when
            // their table changes, so off mods cost no memory reads per pass.
            valid += static_cast<int>(hitCount);
            seenHits += static_cast<int64_t>(hitCount);
            if (progress)
                progress->set(std::min(seenHits, totalHits), totalHits, hitLo, hitMid);
            continue;
        }
        ++c.activeItemsLast;
        size_t keep = 0;
        for (size_t k = 0; k < hitCount; ++k) {
            if (progress && (k & 511) == 511)
                progress->set(seenHits + (int64_t)k + 1, totalHits, hitLo, hitMid);
            Hit h = hits[k];
            uint8_t node[0x20];
            bool ok = readBytes(h.slot, node, sizeof(node));
            if (ok) {
                auto gt = goodTables.find(h.table);
                if (gt != goodTables.end()) {
                    if (gt->second.first != h.node || gt->second.second != h.lsz)
                        ok = false;
                } else if (badTables.count(h.table)) {
                    ok = false;
                } else {
                    uint8_t tb[0x30];
                    Table owner{};
                    if (readBytes(h.table, tb, sizeof(tb)) && tableFromBlock(tb, owner) &&
                        owner.node == h.node && owner.lsz == h.lsz)
                        goodTables.emplace(h.table, std::make_pair(h.node, h.lsz));
                    else {
                        badTables.insert(h.table);
                        ok = false;
                    }
                }
            }
            if (ok) {
                if ((node[Offsets::LuauObject::node_keytt] & 0xF) != tvString)
                    ok = false;
                uptr ks = 0;
                std::memcpy(&ks, &node[Offsets::LuauObject::node_key], 8);
                if (ks != h.keyStr)
                    ok = false;
                int32_t vtt = 0;
                std::memcpy(&vtt, &node[Offsets::LuauObject::tv_tt], 4);
                const int kind = vtt & 0xF;
                if (ok && ((it.deep || it.bucket) ? kind != ttTable : (it.isBool ? kind != tvBool : kind != tvNumber)))
                    ok = false;
                if (ok) {
                    // The key text is rechecked once per key pointer at the
                    // start of incremental(); here the node key pointer only
                    // has to still map to this item.
                    auto pit = c.ptrToItem.find(h.keyStr);
                    if (pit == c.ptrToItem.end() || pit->second != (int)i)
                        ok = false;
                }
            }
            if (!ok) {
                if (h.table)
                    deadTables.push_back(h.table);
                continue;
            }
            if (off) {
                // Parked mod: keep the hit so switching it on is instant.
                ++valid;
                hits[keep++] = h;
                continue;
            } else if (it.bucket) {
                if (!applyBucket(u64(node), it.sub, it.num)) {
                    // The reel table is alive but its modifier list is not
                    // readable yet (or was rebuilt); keep the hit and retry on
                    // the next call.
                    ++c.unmetLast;
                    hits[keep++] = h;
                    continue;
                }
                ++c.valueOkLast;
                ++c.activeHitsLast;
                ++valid;
            } else if (it.deep) {
                // Fresh roots zero in the same pass, like mac. The zeroing runs
                // after the hit loop, split over worker threads.
                const bool pending = h.fresh || activated;
                const bool zero = pending || ((deepSeen + c.deepPass) % kDeepRefresh) == 0;
                if (zero) {
                    h.fresh = false;
                    const uptr root = u64(node);
                    const DeepCacheEntry* cached = nullptr;
                    auto cit = entry.deepCache.find(root);
                    if (cit != entry.deepCache.end())
                        cached = &cit->second;
                    // Every 64th deep check (and each fresh/activated root)
                    // walks the graph again, so a layer table added under an
                    // unchanged root header is found and zeroed too.
                    const bool full = cached == nullptr || pending || ((deepSeen + c.deepPass) % 64) == 0;
                    deepTasks.push_back(DeepTask{root, full ? nullptr : cached, i, full});
                }
                ++deepSeen;
                ++c.activeHitsLast;
                ++valid;
            } else {
                const int r = writeSlot(h, it, node);
                if (r) {
                    ++c.valueOkLast;
                    ++c.activeHitsLast;
                } else {
                    ++c.unmetLast;
                }
                if (r == 2)
                    ++wrote;
                ++valid;
            }
            hits[keep++] = h;
        }
        hits.resize(keep);
        if (hits.empty())
            ++c.missingItemsLast;
        seenHits += (int64_t)hitCount;
        if (progress)
            progress->set(std::min(seenHits, totalHits), totalHits, hitLo, hitMid);
    }
    // Deep recoil roots: zero the selected roots in parallel. Each root uses
    // its cached layer tables when they still match; otherwise the graph is
    // walked again and the cache is rebuilt.
    const auto deepStart = std::chrono::steady_clock::now();
    if (!deepTasks.empty()) {
        struct DeepResult {
            int zeroed = 0;
            int failed = 0;
            bool recache = false;
            bool rootOk = false;
            Table root{};
            std::vector<DeepTable> tables;
        };
        std::vector<DeepResult> results(deepTasks.size());
        std::atomic<size_t> nextTask{0};
        std::atomic<int64_t> doneTasks{0};
        auto deepWork = [&]() {
            for (;;) {
                const size_t index = nextTask.fetch_add(1);
                if (index >= deepTasks.size())
                    break;
                const DeepTask& task = deepTasks[index];
                DeepResult& res = results[index];
                bool cachedOk = false;
                if (!task.full && task.cached) {
                    int z = 0;
                    int f = 0;
                    if (zeroRecoilCached(task.root, *task.cached, z, &f)) {
                        res.zeroed = z;
                        res.failed = f;
                        cachedOk = true;
                    }
                }
                if (!cachedOk) {
                    std::vector<DeepTable> tables;
                    int f = 0;
                    res.zeroed = zeroRecoil(task.root, &tables, &f);
                    res.failed = f;
                    res.recache = true;
                    uint8_t hdr[0x30];
                    res.rootOk = readBytes(task.root, hdr, sizeof(hdr)) && parseTable(hdr, res.root, true);
                    if (!res.rootOk)
                        ++res.failed;
                    res.tables = std::move(tables);
                }
                if (progress)
                    progress->set(doneTasks.fetch_add(1) + 1, (int64_t)deepTasks.size(), hitMid, deepHi);
            }
        };
        const unsigned hardware = std::thread::hardware_concurrency();
        size_t deepWorkers = 1;
        if (deepTasks.size() >= 2 && hardware > 1)
            deepWorkers = std::clamp<size_t>(hardware - 1, 1, 10);
        deepWorkers = std::min(deepWorkers, deepTasks.size());
        if (deepWorkers <= 1) {
            deepWork();
        } else {
            memory::Target target = workerTarget(memory::processHandle(), c.pid, c.base);
            std::vector<std::thread> threads;
            threads.reserve(deepWorkers - 1);
            for (size_t wi = 1; wi < deepWorkers; ++wi) {
                try {
                    threads.emplace_back([&, target]() mutable {
                        memory::use(&target);
                        deepWork();
                    });
                } catch (...) {
                    break;
                }
            }
            deepWork();
            for (auto& thread : threads)
                thread.join();
        }
        uint64_t zeroedTotal = 0;
        for (size_t ti = 0; ti < deepTasks.size(); ++ti) {
            const DeepTask& task = deepTasks[ti];
            DeepResult& res = results[ti];
            zeroedTotal += (uint64_t)res.zeroed;
            c.unmetLast += res.failed;
            if (res.recache) {
                Entry& entry = c.entries[task.entryIndex];
                if (res.rootOk)
                    entry.deepCache[task.root] = DeepCacheEntry{res.root, std::move(res.tables)};
                else
                    entry.deepCache.erase(task.root);
            }
        }
        for (Entry& e : c.entries) {
            if (e.deep && e.deepCache.size() > 8192)
                e.deepCache.clear();
        }
        c.deepZeroedLast += zeroedTotal;
    }
    deepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - deepStart).count();
    if (progress)
        progress->set(1, 1, deepHi, deepHi);
    c.deepPass++;
    c.wroteLast = (uint64_t)wrote;
    c.wroteTotal += (uint64_t)wrote;
    c.deepZeroedTotal += c.deepZeroedLast;
    const auto deadStart = std::chrono::steady_clock::now();
    std::unordered_set<uptr> seen;
    TextCache deadText;
    for (size_t di = 0; di < deadTables.size(); ++di) {
        const uptr table = deadTables[di];
        if (progress && (di & 63) == 63)
            progress->set((int64_t)di + 1, (int64_t)deadTables.size(), deepHi, kWriteHi);
        if (!table || !seen.insert(table).second)
            continue;
        uint8_t b[0x30];
        if (!readBytes(table, b, sizeof(b)) || b[Offsets::LuauObject::tt] != ttTable)
            continue;
        removeTableHits(c, table);
        CacheSink sink{c};
        const size_t found = scanTable(sink, items, table, 0, b, true, nullptr, &deadText, true);
        if (!found)
            addWatch(c, table, 0, b, nowMs);
    }
    pruneHitTables(c, std::move(deadTables));
    const memory::WriteStats wAfter = memory::writeStats();
    c.lastWriteCalls = wAfter.calls - wBefore.calls;
    c.lastWriteFast = wAfter.fast - wBefore.fast;
    c.lastWriteFallbacks = wAfter.fallbacks - wBefore.fallbacks;
    c.writeCallsTotal += c.lastWriteCalls;
    c.writeFastTotal += c.lastWriteFast;
    c.writeFallbacksTotal += c.lastWriteFallbacks;
    const auto vEnd = std::chrono::steady_clock::now();
    c.lastValidateMs = std::chrono::duration<double, std::milli>(vEnd - vStart).count();
    c.lastDeepMs = deepMs;
    c.lastDeadMs = std::chrono::duration<double, std::milli>(vEnd - deadStart).count();
    if (progress)
        progress->set(1, 1, deepHi, kWriteHi);
    return valid;
}

int incremental(SetCache& c, const std::vector<Item>& items, int64_t nowMs, Progress* progress = nullptr) {
    const auto incStart = std::chrono::steady_clock::now();
    if (c.globals.empty())
        return -1;
    // Validate and write the hits of the last pass first. A mod toggled in the
    // panel is then applied in a few milliseconds instead of waiting for the
    // globals() walk and the page sweep/rescans below to finish. The progress
    // bar follows this phase from 0..99 on a cached pass.
    const int hits = validateAndWrite(c, items, nowMs, progress, 0);

    std::vector<uptr> current = globals();
    if (current.empty())
        return -1;
    if (!sameGlobals(current, c.globals)) {
        // Actor VMs can appear or vanish while a place runs (Phantom Forces
        // uses several). Follow the new list instead of rebuilding the whole
        // cache: allPages() adds the new pages and the page scan reads them
        // with text matching, while hits in dead tables are dropped by
        // validateAndWrite(). A full rebuild here also restarted the PF apply
        // bar and re-zeroed every fresh recoil root on each VM change.
        c.globals = std::move(current);
        c.needText = true;
    }

    const auto nowTp = std::chrono::steady_clock::now();
    if (nowTp - c.lastBfs >= std::chrono::milliseconds(2000)) {
        c.lastBfs = nowTp;
        const std::vector<Page> list = allPages();
        for (const Page& pg : list) {
            if (pg.block != 0x30 || pg.size <= Offsets::LuauObject::page_data || pg.size > 0x400000)
                continue;
            if (c.pages.count(pg.addr))
                continue;
            PageSnap snap;
            snap.addr = pg.addr;
            snap.size = pg.size;
            if (c.pages.emplace(pg.addr, std::move(snap)).second)
                c.freshPages.push_back(pg.addr);
        }
    }
    for (auto it = c.ptrToItem.begin(); it != c.ptrToItem.end();) {
        if (it->second < 0 || (size_t)it->second >= items.size() || !keyTextMatches(it->first, items[it->second].key))
            it = c.ptrToItem.erase(it);
        else
            ++it;
    }
    if (nowTp - c.lastText >= std::chrono::milliseconds(15000)) {
        c.lastText = nowTp;
        c.needText = true;
    }
    c.needText = c.needText || !allKeysKnown(c, items);

    // New table pages are put at the front of page lists in the global, so a
    // cheap diff of the page-list head area finds new 48-byte pages.
    constexpr size_t kHeadStart = 0x60;
    constexpr size_t kHeadLen = 0x3a0;
    constexpr size_t kHeadWords = kHeadLen / 8;
    if (c.heads.size() != c.globals.size()) {
        c.heads.clear();
        for (uptr g : c.globals) {
            HeadSnap hs;
            hs.g = g;
            c.heads.push_back(std::move(hs));
        }
    }
    for (size_t gi = 0; gi < c.globals.size(); ++gi) {
        HeadSnap& hs = c.heads[gi];
        if (hs.g != c.globals[gi]) {
            hs.g = c.globals[gi];
            hs.qwords.clear();
        }
        uint64_t q[kHeadWords];
        if (!readBytes(hs.g + kHeadStart, q, sizeof(q)))
            continue;
        const bool fresh = hs.qwords.size() != kHeadWords;
        if (fresh)
            hs.qwords.assign(q, q + kHeadWords);
        for (size_t w = 0; w < kHeadWords; ++w) {
            if (!fresh && hs.qwords[w] == q[w])
                continue;
            hs.qwords[w] = q[w];
            const uptr v = (uptr)q[w];
            if (!plausible(v) || c.pages.count(v))
                continue;
            PageHdr h{};
            if (readHdr(v, h) && h.block == 0x30) {
                PageSnap snap;
                snap.addr = v;
                snap.size = h.size;
                if (c.pages.emplace(v, std::move(snap)).second)
                    c.freshPages.push_back(v);
            }
        }
    }

    // New GC pages are prepended to allgcopages. A head snapshot only sees the
    // last page when several pages are created between passes, so walk the
    // chain from the current head down to the previous head and add every
    // new 48-byte page at once.
    if (c.chainHeads.size() != c.globals.size())
        c.chainHeads.assign(c.globals.size(), 0);
    for (size_t gi = 0; gi < c.globals.size(); ++gi) {
        uptr head = 0;
        if (!read(c.globals[gi] + Offsets::LuauGlobal::gcopages, head) || !plausible(head))
            continue;
        const uptr oldHead = c.chainHeads[gi];
        if (head == oldHead)
            continue;
        std::unordered_set<uptr> hops;
        uptr p = head;
        uptr lastVisited = 0;
        for (int step = 0; step < 1024 && plausible(p); ++step) {
            if (p == oldHead)
                break;
            if (!hops.insert(p).second)
                break;
            lastVisited = p;
            if (!c.pages.count(p)) {
                PageHdr h{};
                if (readHdr(p, h) && h.block == 0x30) {
                    PageSnap snap;
                    snap.addr = p;
                    snap.size = h.size;
                    if (c.pages.emplace(p, std::move(snap)).second)
                        c.freshPages.push_back(p);
                }
            }
            uptr next = 0;
            if (!read(p + Offsets::LuauGlobal::page_next_all, next) || !next || next == p)
                break;
            p = next;
        }
        // Advance the cursor only to the last page actually visited, so a walk
        // cut by the hop cap resumes from there instead of rescanning the same
        // pages or stalling on an unreachable old head.
        if (lastVisited)
            c.chainHeads[gi] = lastVisited;
    }

    const size_t dataOff = Offsets::LuauObject::page_data;
    // One incremental pass must stay short: a mod toggle is applied at the
    // start of the next pass, so a whole-heap sweep in one call made toggles
    // wait for all changed pages and tables. The sweep now takes a time
    // slice, keeps its page cursor, and continues on the next pass.
    TextCache sweepText;
    std::vector<uint8_t> buf;
    bool foundNew = false;
    auto scanPage = [&](uptr p, PageSnap& snap) -> bool {
        bool keep = true;
        PageHdr h{};
        if (!readHdr(p, h) || h.block != 0x30) {
            keep = false;
        } else {
            const uint64_t sig = pageSig(h);
            if (!(snap.hasData && snap.sig == sig && snap.size == h.size) && h.size > dataOff) {
                const size_t count = (h.size - dataOff) / h.block;
                if (count >= 1 && count <= 0x20000) {
                    buf.resize(count * h.block);
                    if (readBytes(p + dataOff, buf.data(), buf.size())) {
                        PageHdr h2{};
                        if (readHdr(p, h2) && h2.block == 0x30 && pageSig(h2) == sig) {
                            if (!snap.hasData || snap.hashes.size() != count) {
                                if (snap.hasData)
                                    removePageHits(c, p);
                                snap.hashes.assign(count, 0);
                            }
                            snap.addr = p;
                            snap.size = h2.size;
                            snap.sig = sig;
                            snap.hasData = true;
                            for (size_t i = 0; i < count; ++i) {
                                const uint8_t* b = buf.data() + i * h2.block;
                                const uptr addr = p + dataOff + i * h2.block;
                                const uint64_t bs = blockSig(b);
                                if (snap.hashes[i] == bs)
                                    continue;
                                snap.hashes[i] = bs;
                                if (b[Offsets::LuauObject::tt] != ttTable) {
                                    removeTableHits(c, addr);
                                    c.watch.erase(addr);
                                    continue;
                                }
                                removeTableHits(c, addr);
                                c.watch.erase(addr);
                                CacheSink sink{c};
                                // Changed/new tables always match by key text as
                                // a fallback, so a new VM or a key that was not
                                // in ptrToItem can still collect its hits.
                                const size_t found = scanTable(sink, items, addr, p, b, true, nullptr, &sweepText, true);
                                if (found)
                                    foundNew = true;
                                else
                                    addWatch(c, addr, p, b, nowMs);
                            }
                        }
                    }
                }
            }
        }
        return keep;
    };

    // Scan pages that appeared since the last pass before the budgeted sweep.
    // New weapon tables created during a match live on such pages; handling
    // them first applies the mods now instead of after a full sweep lap.
    if (!c.freshPages.empty()) {
        std::vector<uptr> fresh;
        fresh.swap(c.freshPages);
        const auto freshStart = std::chrono::steady_clock::now();
        constexpr auto kFreshBudget = std::chrono::milliseconds(12);
        for (size_t fi = 0; fi < fresh.size(); ++fi) {
            auto fit = c.pages.find(fresh[fi]);
            if (fit != c.pages.end()) {
                if (!scanPage(fit->first, fit->second)) {
                    removePageHits(c, fit->first);
                    c.pages.erase(fit);
                }
            }
            if (std::chrono::steady_clock::now() - freshStart >= kFreshBudget) {
                c.freshPages.insert(c.freshPages.end(), fresh.begin() + static_cast<ptrdiff_t>(fi + 1), fresh.end());
                break;
            }
        }
    }

    const auto sweepStart = std::chrono::steady_clock::now();
    constexpr auto kSweepBudget = std::chrono::milliseconds(6);
    size_t budget = c.pages.size();
    auto it = c.pages.upper_bound(c.sweepNext);
    while (budget-- > 0) {
        if (it == c.pages.end()) {
            it = c.pages.begin();
            if (it == c.pages.end())
                break;
        }
        const uptr p = it->first;
        PageSnap& snap = it->second;
        c.sweepNext = p;
        const bool keep = scanPage(p, snap);
        if (keep)
            ++it;
        else {
            removePageHits(c, p);
            it = c.pages.erase(it);
        }
        if (std::chrono::steady_clock::now() - sweepStart >= kSweepBudget)
            break;
    }

    for (auto it = c.watch.begin(); it != c.watch.end();) {
        Watch& w = it->second;
        if (w.expires < nowMs) {
            it = c.watch.erase(it);
            continue;
        }
        uint8_t b[0x30];
        if (!readBytes(w.table, b, sizeof(b)) || b[Offsets::LuauObject::tt] != ttTable) {
            removeTableHits(c, w.table);
            it = c.watch.erase(it);
            continue;
        }
        const uint64_t bs = blockSig(b);
        if (bs == w.sig) {
            ++it;
            continue;
        }
        Table t{};
        if (!tableFromBlock(b, t)) {
            removeTableHits(c, w.table);
            const uint8_t lsz = b[Offsets::LuauObject::table_lsz];
            if (lsz > 18) {
                it = c.watch.erase(it);
                continue;
            }
            w.sig = bs;
            w.lsz = lsz;
            w.expires = nowMs + 1200;
            ++it;
            continue;
        }
        w.sig = bs;
        w.lsz = t.lsz;
        w.expires = nowMs + 1200;
        removeTableHits(c, w.table);
        CacheSink sink{c};
        const size_t found = scanTable(sink, items, w.table, w.page, b, true, nullptr, &sweepText, true);
        if (found) {
            foundNew = true;
            it = c.watch.erase(it);
            continue;
        }
        ++it;
    }

    const int result = foundNew ? validateAndWrite(c, items, nowMs, progress, 0) : hits;
    c.needText = !allKeysKnown(c, items);
    c.lastIncrementalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - incStart).count();
    return result;
}

} // namespace

int setgc(const std::vector<Item>& items, Progress* progress, bool rescan) {
    if (items.empty())
        return 0;

    const pid_t pid = memory::processId();
    const uptr base = memory::base();
    const uptr game = gov::game(base);
    if (!game)
        return 0;
    std::lock_guard hold(setLock);

    setCaches.erase(std::remove_if(setCaches.begin(), setCaches.end(), [&](const SetCache& c) {
        return c.pid != pid || c.base != base || c.game != game;
    }), setCaches.end());

    SetCache* cache = nullptr;
    for (SetCache& c : setCaches) {
        if (sameItems(c.entries, items)) {
            cache = &c;
            break;
        }
    }
    if (!cache) {
        // Fisch keeps several small item lists (big bar full/partial/slip,
        // and the PF mods list). Leave room for all of them so a live list is
        // not evicted and rebuilt with a full heap scan.
        constexpr size_t kMaxCaches = 12;
        if (setCaches.size() >= kMaxCaches)
            setCaches.erase(setCaches.begin());
        setCaches.emplace_back();
        cache = &setCaches.back();
    }
    // Publish the finished pass before setLock is released, so status requests
    // see the new counters at once; a request during a pass reads the previous
    // snapshot instead of zeros.
    struct Publish {
        const SetCache* cache;
        const std::vector<Item>* items;
        pid_t pid;
        uptr base;
        uptr game;
        ~Publish() {
            try {
                publishSnapshot(*cache, *items);
                pruneSnapshots(pid, base, game);
            } catch (...) {
            }
        }
    } publish{cache, &items, pid, base, game};

    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!cache->init) {
        rebuild(*cache, items, pid, base, game, progress);
        if (cache->globals.empty())
            return 0;
        return validateAndWrite(*cache, items, nowMs, progress);
    }
    if (cache->globals.empty()) {
        if (std::chrono::steady_clock::now() - cache->lastFull < std::chrono::milliseconds(500))
            return 0;
        rebuild(*cache, items, pid, base, game, progress);
        if (cache->globals.empty())
            return 0;
        return validateAndWrite(*cache, items, nowMs, progress);
    }
    if (rescan) {
        // A changed mod target scans every current page and writes all hits in
        // this pass. The caller only marks the bar complete afterwards, so a
        // live weapon table created since the cache was built cannot be left
        // for the incremental sweep.
        rebuild(*cache, items, pid, base, game, progress);
        if (cache->globals.empty())
            return 0;
        return validateAndWrite(*cache, items, nowMs, progress);
    }
    const int result = incremental(*cache, items, nowMs, progress);
    if (result < 0) {
        rebuild(*cache, items, pid, base, game, progress);
        if (cache->globals.empty())
            return 0;
        return validateAndWrite(*cache, items, nowMs, progress);
    }
    return result;
}

std::vector<int> hitCounts(const std::vector<Item>& items) {
    std::vector<int> out(items.size(), 0);
    if (items.empty())
        return out;
    const pid_t pid = memory::processId();
    const uptr base = memory::base();
    const uptr game = gov::game(base);
    if (!game)
        return out;
    // Prefer the last completed pass; it stays valid while setgc() holds the
    // lock for its scan, so status requests never flash zero counters.
    {
        std::lock_guard snapHold(snapshotLock);
        for (const StatusSnapshot& s : snapshots) {
            if (s.pid != pid || s.base != base || s.game != game || !sameShape(s.items, items))
                continue;
            out = s.counts;
            out.resize(items.size(), 0);
            return out;
        }
    }
    // No completed pass yet for this list: try the live cache without waiting.
    std::unique_lock hold(setLock, std::try_to_lock);
    if (!hold.owns_lock())
        return out;
    for (const SetCache& c : setCaches) {
        if (c.pid != pid || c.base != base || c.game != game || !sameItems(c.entries, items))
            continue;
        for (size_t i = 0; i < c.entries.size() && i < out.size(); ++i)
            out[i] = static_cast<int>(c.entries[i].hits.size());
        break;
    }
    return out;
}

CacheStats stats(const std::vector<Item>& items, std::vector<int>* counts) {
    CacheStats out{};
    if (counts)
        counts->assign(items.size(), 0);
    if (items.empty())
        return out;
    const pid_t pid = memory::processId();
    const uptr base = memory::base();
    const uptr game = gov::game(base);
    if (!game)
        return out;
    // Prefer the last completed pass; it stays valid while setgc() holds the
    // lock for its scan, so status requests never flash zero counts/timings.
    {
        std::lock_guard snapHold(snapshotLock);
        for (const StatusSnapshot& s : snapshots) {
            if (s.pid != pid || s.base != base || s.game != game || !sameShape(s.items, items))
                continue;
            if (counts) {
                *counts = s.counts;
                counts->resize(items.size(), 0);
            }
            return s.stats;
        }
    }
    // No completed pass yet for this list: try the live cache without waiting.
    std::unique_lock hold(setLock, std::try_to_lock);
    if (!hold.owns_lock())
        return out;
    for (const SetCache& c : setCaches) {
        if (c.pid != pid || c.base != base || c.game != game || !sameItems(c.entries, items))
            continue;
        fillStats(c, out);
        if (counts)
            fillCounts(c, *counts);
        break;
    }
    return out;
}

int patchProto(const std::vector<Constant>& pattern, size_t replaceIndex, double value) {
    if (pattern.size() < 2 || replaceIndex >= pattern.size() || pattern[replaceIndex].isString)
        return 0;

    const uptr base = memory::base();
    const uptr game = gov::game(base);
    if (!game || !plausible(game))
        return 0;

    static std::mutex protoLock;
    std::lock_guard hold(protoLock);

    const std::vector<Page> list = allPages();
    const size_t dataOff = Offsets::LuauObject::page_data;
    const size_t patSize = pattern.size();
    // Luau Proto layout on this build: 0xf0-byte GC block, header bytes
    // maxstack @4, nups @5, numparams @7, k pointer @0x48, sizek (u32) @0xa4
    // (matched constructors had sizek 125/121/119). A header that fails the
    // sanity filter falls back to scanning 160 slots.
    constexpr size_t kProtoBlock = 0xf0;
    constexpr size_t kOffMaxStack = 4, kOffNups = 5, kOffNumParams = 7;
    constexpr uptr kOffK = 0x48, kOffNks = 0xa4;
    constexpr uint32_t kFallbackSlots = 160;
    std::unordered_set<uptr> seenEntries;
    std::vector<uint8_t> buf;
    std::vector<uint8_t> kb;
    int patched = 0;

    for (const Page& pg : list) {
        if (pg.block != kProtoBlock || pg.size <= dataOff || pg.size > 0x400000)
            continue;
        const size_t count = (pg.size - dataOff) / pg.block;
        if (count < 1 || count > 0x20000)
            continue;
        buf.resize(count * pg.block);
        if (!readBytes(pg.addr + dataOff, buf.data(), buf.size()))
            continue;
        for (size_t i = 0; i < count; ++i) {
            const uptr blockAddr = pg.addr + dataOff + i * pg.block;
            const uint8_t* b = buf.data() + i * pg.block;
            if (b[Offsets::LuauObject::tt] != ttProto)
                continue;
            const uint8_t maxStack = b[kOffMaxStack], nups = b[kOffNups], numParams = b[kOffNumParams];
            if (maxStack < 2 || maxStack > 64 || nups < 4 || nups > 32 || numParams > 16)
                continue;
            const uptr k = u64(b + kOffK);
            if (!plausible(k) || (k & 7))
                continue;
            uint32_t nks = 0;
            std::memcpy(&nks, b + kOffNks, 4);
            if (nks < patSize || nks > 4096)
                nks = kFallbackSlots;
            const size_t slots = nks;
            kb.resize(slots * 16);
            if (!readBytes(k, kb.data(), kb.size()))
                continue;
            for (size_t j = 0; j + patSize <= slots; ++j) {
                const uint8_t* e = kb.data() + j * 16;
                bool ok = true;
                for (size_t p = 0; p < patSize && ok; ++p) {
                    const uint8_t* tv = e + p * 16;
                    uint32_t tag = 0;
                    std::memcpy(&tag, tv + 0xc, 4);
                    const Constant& c = pattern[p];
                    if (c.isString) {
                        if ((tag & 0xF) != tvString) {
                            ok = false;
                            break;
                        }
                        std::string text;
                        if (!readTstring(u64(tv), text) || text != c.text)
                            ok = false;
                    } else {
                        if ((tag & 0xF) != tvNumber) {
                            ok = false;
                            break;
                        }
                        double cur = 0;
                        std::memcpy(&cur, tv, 8);
                        if (p == replaceIndex ? (cur != c.number && cur != value) : cur != c.number)
                            ok = false;
                    }
                }
                if (!ok)
                    continue;
                const uptr entry = k + j * 16 + replaceIndex * 16;
                if (!seenEntries.insert(entry).second)
                    continue;
                double cur = 0;
                uint32_t tag = 0;
                if (!readBytes(entry, &cur, 8) || !read(entry + 0xc, tag) || (tag & 0xF) != tvNumber)
                    continue;
                if (cur != value) {
                    // Recheck the Proto and target slot right before writing so a
                    // block freed or reused by GC after the bulk read is skipped.
                    uint8_t hdrNow[8]{};
                    uptr kNow = 0;
                    uint32_t tagNow = 0;
                    double curNow = 0;
                    if (!readBytes(blockAddr, hdrNow, sizeof(hdrNow)) ||
                        hdrNow[Offsets::LuauObject::tt] != ttProto ||
                        hdrNow[kOffMaxStack] != maxStack || hdrNow[kOffNups] != nups ||
                        hdrNow[kOffNumParams] != numParams ||
                        !read(blockAddr + kOffK, kNow) || kNow != k ||
                        !readBytes(entry, &curNow, 8) || !read(entry + 0xc, tagNow) ||
                        (tagNow & 0xF) != tvNumber || curNow != cur)
                        continue;
                    if (!writeBytes(entry, &value, sizeof(value)) || !readBytes(entry, &cur, 8))
                        continue;
                }
                if (cur == value)
                    ++patched;
                break;
            }
        }
    }
    return patched;
}

} // namespace luagc
