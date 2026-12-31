#include "dm.hpp"
#include "reflection.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Windows reflection reader.
//
// Layout source: the 2026-12-28 Windows dump resolves the descriptor layout
// itself (Offsets::Reflection::*): members live in the module's .data section
// and point at their owning ClassDescriptor (DescOwner), their name string
// (DescName) and, for properties, a GetSetImpl accessor object (PropAccessor,
// PropAccessorAlt). The accessor's vtable holds the callable get/set entries
// at AccessorGet / AccessorSet. Bound functions keep the implementation
// pointer at BoundFn. The parent ClassDescriptor is linked at ClassBase.
//
// Nothing here is verified against a live client: every read is validated and
// any failure returns 0 so callers degrade instead of touching bad memory.

namespace reflection {
namespace {

struct Section {
    uintptr_t va = 0;
    size_t size = 0;
};

struct MemberInfo {
    uintptr_t desc = 0;
    std::string type;
};

struct Snapshot {
    HANDLE handle = nullptr;
    pid_t pid = 0;
    uintptr_t base = 0;
    size_t imageSize = 0;
    Section text;
    Section rdata;
    Section data;
    std::vector<uint8_t> dataBytes;
    std::unordered_map<uintptr_t, std::string> rttiNames;
    std::unordered_map<uintptr_t, std::unordered_map<std::string, MemberInfo>> index;
};

std::mutex g_lock;
Snapshot g_snap;

bool plausible(uintptr_t address) {
    return address >= 0x10000 && address < 0x7FFFFFFFFFFFULL;
}

bool inImage(const Snapshot& snap, uintptr_t address) {
    return address >= snap.base && address < snap.base + snap.imageSize;
}

bool executable(HANDLE handle, uintptr_t address) {
    if (!plausible(address))
        return false;

    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQueryEx(handle, reinterpret_cast<const void*>(address), &info, sizeof(info)) || info.State != MEM_COMMIT)
        return false;
    if (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))
        return false;

    switch (info.Protect & 0xFF) {
    case PAGE_EXECUTE:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    default:
        return false;
    }
}

bool readSection(uintptr_t base, const char* want, Section& out) {
    uint8_t header[0x1000]{};
    if (!memory::read(base, header, sizeof(header)))
        return false;

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(header);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > sizeof(header))
        return false;

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(header + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return false;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (std::strncmp(reinterpret_cast<const char*>(sec[i].Name), want, 8) != 0)
            continue;
        out.va = base + sec[i].VirtualAddress;
        out.size = sec[i].Misc.VirtualSize;
        return out.size != 0;
    }
    return false;
}

// MSVC RTTI class name of a vtable, reduced to the class token:
// ".?AVPropDescriptor@V..." -> "PropDescriptor".
std::string typeName(uintptr_t vtable) {
    auto cached = g_snap.rttiNames.find(vtable);
    if (cached != g_snap.rttiNames.end())
        return cached->second;

    std::string name;
    uintptr_t locator = 0;
    uint32_t rva = 0;
    char text[192]{};
    bool readText = false;
    if (memory::read(g_snap.handle, vtable - 8, &locator, sizeof(locator)) && inImage(g_snap, locator) &&
        memory::read(g_snap.handle, locator + 0xC, &rva, sizeof(rva)) && rva && rva < g_snap.imageSize) {
        // Long templated RTTI names can reach the end of .rdata; retry with a
        // shorter read before giving up.
        readText = memory::read(g_snap.handle, g_snap.base + rva + 0x10, text, sizeof(text) - 1) ||
            memory::read(g_snap.handle, g_snap.base + rva + 0x10, text, 96);
    }
    if (readText) {
        std::string raw(text);
        const auto marker = raw.find("?A");
        if (marker != std::string::npos) {
            size_t start = marker + 2;
            if (start < raw.size() && (raw[start] == 'V' || raw[start] == 'U' || raw[start] == 'T'))
                ++start;
            const auto end = raw.find('@', start);
            name = raw.substr(start, end == std::string::npos ? std::string::npos : end - start);
        }
    }

    g_snap.rttiNames.emplace(vtable, name);
    return name;
}

const std::unordered_map<std::string, MemberInfo>& index(uintptr_t classDesc) {
    auto existing = g_snap.index.find(classDesc);
    if (existing != g_snap.index.end())
        return existing->second;

    auto& map = g_snap.index[classDesc];
    const auto& bytes = g_snap.dataBytes;
    const uintptr_t dataVa = g_snap.data.va;

    for (size_t i = 0; i + Offsets::Reflection::DescOwner + sizeof(uintptr_t) <= bytes.size(); i += 8) {
        uintptr_t owner = 0;
        std::memcpy(&owner, bytes.data() + i + Offsets::Reflection::DescOwner, sizeof(owner));
        if (owner != classDesc)
            continue;

        uintptr_t vtable = 0;
        std::memcpy(&vtable, bytes.data() + i, sizeof(vtable));
        if (vtable < g_snap.rdata.va || vtable >= g_snap.rdata.va + g_snap.rdata.size)
            continue;

        uintptr_t label = 0;
        std::memcpy(&label, bytes.data() + i + Offsets::Reflection::DescName, sizeof(label));
        if (!plausible(label) || inImage(g_snap, label))
            continue;

        std::string name = memory::readString(label, 128);
        if (name.empty())
            continue;

        MemberInfo info;
        info.desc = dataVa + i;
        info.type = typeName(vtable);
        map.emplace(std::move(name), std::move(info));
    }

    return map;
}

bool lookup(uintptr_t inst, const std::string& name, MemberInfo& out) {
    uintptr_t cd = 0;
    if (!memory::read(inst + Offsets::Instance::ClassDescriptor, &cd, sizeof(cd)) || !plausible(cd))
        return false;

    for (int depth = 0; depth < 24; ++depth) {
        if (cd < g_snap.data.va || cd >= g_snap.data.va + g_snap.data.size)
            break;

        const auto& map = index(cd);
        auto it = map.find(name);
        if (it != map.end()) {
            out = it->second;
            return true;
        }

        uintptr_t parent = 0;
        if (!memory::read(cd + Offsets::Reflection::ClassBase, &parent, sizeof(parent)) || !plausible(parent) || parent == cd)
            break;
        cd = parent;
    }
    return false;
}

// GetSetImpl accessor of a property descriptor; styled variants share the
// field slot but have an incompatible vtable, so they are skipped.
uintptr_t resolveAccessor(uintptr_t desc) {
    for (uintptr_t offset : {Offsets::Reflection::PropAccessor, Offsets::Reflection::PropAccessorAlt}) {
        if (!offset)
            continue;

        uintptr_t acc = 0;
        uintptr_t vtable = 0;
        if (!memory::read(g_snap.handle, desc + offset, &acc, sizeof(acc)) || !plausible(acc))
            continue;
        if (!memory::read(g_snap.handle, acc, &vtable, sizeof(vtable)) || !plausible(vtable))
            continue;

        const std::string type = typeName(vtable);
        if (type.empty() || type.find("Style") != std::string::npos)
            continue;
        if (type.find("GetSetImpl") == std::string::npos && type.find("GetImpl") == std::string::npos)
            continue;
        return acc;
    }
    return 0;
}

uintptr_t vtableEntry(uintptr_t desc, uintptr_t slotOffset) {
    if (!desc || !slotOffset)
        return 0;

    const uintptr_t acc = resolveAccessor(desc);
    if (!acc)
        return 0;

    uintptr_t vtable = 0;
    uintptr_t fn = 0;
    if (!memory::read(g_snap.handle, acc, &vtable, sizeof(vtable)) || !plausible(vtable))
        return 0;
    if (!memory::read(g_snap.handle, vtable + slotOffset, &fn, sizeof(fn)) || !executable(g_snap.handle, fn))
        return 0;
    return fn;
}

// Reads the whole .data section of the bound process; reloads when the
// client process or module changes.
bool load() {
    const HANDLE handle = memory::processHandle();
    const pid_t pid = memory::processId();
    const uintptr_t base = memory::base();
    if (!handle || !base)
        return false;

    if (g_snap.handle == handle && g_snap.pid == pid && g_snap.base == base && !g_snap.dataBytes.empty())
        return true;

    Snapshot fresh{};
    fresh.handle = handle;
    fresh.pid = pid;
    fresh.base = base;

    uint8_t header[0x1000]{};
    if (!memory::read(handle, base, header, sizeof(header)))
        return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(header);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > sizeof(header))
        return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(header + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return false;
    fresh.imageSize = nt->OptionalHeader.SizeOfImage;

    if (!readSection(base, ".text", fresh.text) || !readSection(base, ".rdata", fresh.rdata) || !readSection(base, ".data", fresh.data))
        return false;
    if (fresh.data.size > 0x8000000) // 128 MB sanity cap
        return false;

    fresh.dataBytes.resize(fresh.data.size);
    if (!memory::read(handle, fresh.data.va, fresh.dataBytes.data(), fresh.dataBytes.size()))
        return false;

    g_snap = std::move(fresh);
    return true;
}

} // namespace

uintptr_t classDescriptor(uintptr_t inst) {
    if (!memory::valid(inst))
        return 0;

    uintptr_t cd = 0;
    if (!memory::read(inst + Offsets::Instance::ClassDescriptor, &cd, sizeof(cd)) || !plausible(cd))
        return 0;
    return cd;
}

uintptr_t property(uintptr_t inst, const std::string& name) {
    if (!memory::valid(inst) || name.empty())
        return 0;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!load())
        return 0;

    MemberInfo info;
    if (!lookup(inst, name, info))
        return 0;

    const bool isFunction = info.type.find("BoundFunc") != std::string::npos || info.type.find("FunctionDescriptor") != std::string::npos;
    if (isFunction)
        return 0;

    const bool isProperty = info.type.find("PropDescriptor") != std::string::npos || info.type.find("PropertyDescriptor") != std::string::npos;
    if (!isProperty && !resolveAccessor(info.desc))
        return 0;

    return info.desc;
}

uintptr_t accessor(uintptr_t propertyDesc) {
    if (!propertyDesc)
        return 0;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!load())
        return 0;
    return resolveAccessor(propertyDesc);
}

uintptr_t getter(uintptr_t propertyDesc) {
    std::lock_guard<std::mutex> guard(g_lock);
    if (!load())
        return 0;
    return vtableEntry(propertyDesc, Offsets::Reflection::AccessorGet);
}

uintptr_t setter(uintptr_t propertyDesc) {
    std::lock_guard<std::mutex> guard(g_lock);
    if (!load())
        return 0;
    return vtableEntry(propertyDesc, Offsets::Reflection::AccessorSet);
}

// The Windows accessor entry receives the instance pointer directly (it
// derives any sub-object adjustment itself), so no static offset is derived.
uintptr_t propertyOffset(uintptr_t propertyDesc) {
    (void)propertyDesc;
    return 0;
}

uintptr_t function(uintptr_t inst, const std::string& name) {
    if (!memory::valid(inst) || name.empty())
        return 0;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!load())
        return 0;

    MemberInfo info;
    if (!lookup(inst, name, info))
        return 0;
    if (info.type.find("PropDescriptor") != std::string::npos || info.type.find("PropertyDescriptor") != std::string::npos)
        return 0;

    uintptr_t fn = 0;
    if (!memory::read(g_snap.handle, info.desc + Offsets::Reflection::BoundFn, &fn, sizeof(fn)) || !executable(g_snap.handle, fn))
        return 0;
    return info.desc;
}

uintptr_t functionSlot(uintptr_t functionDesc) {
    return functionDesc ? functionDesc + Offsets::Reflection::BoundFn : 0;
}

std::vector<uintptr_t> boundSlots(const char* name) {
    std::vector<uintptr_t> out;
    if (!name || !*name)
        return out;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!load())
        return out;

    const auto& bytes = g_snap.dataBytes;
    const uintptr_t dataVa = g_snap.data.va;
    const size_t limit = Offsets::Reflection::BoundFn + sizeof(uintptr_t);
    std::unordered_map<uintptr_t, bool> labelMatches;

    for (size_t i = 0; i + limit <= bytes.size(); i += 8) {
        uintptr_t vtable = 0;
        std::memcpy(&vtable, bytes.data() + i, sizeof(vtable));
        if (vtable < g_snap.rdata.va || vtable >= g_snap.rdata.va + g_snap.rdata.size)
            continue;

        uintptr_t label = 0;
        std::memcpy(&label, bytes.data() + i + Offsets::Reflection::DescName, sizeof(label));
        if (!plausible(label) || inImage(g_snap, label))
            continue;

        auto known = labelMatches.find(label);
        bool match = false;
        if (known == labelMatches.end()) {
            match = memory::readString(label, 64) == name;
            labelMatches.emplace(label, match);
        } else {
            match = known->second;
        }
        if (!match)
            continue;

        uintptr_t fn = 0;
        std::memcpy(&fn, bytes.data() + i + Offsets::Reflection::BoundFn, sizeof(fn));
        if (!fn)
            continue;

        out.push_back(dataVa + i + Offsets::Reflection::BoundFn);
    }

    return out;
}

uintptr_t creator(const std::string& className) {
    if (className.empty())
        return 0;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!load())
        return 0;

    uintptr_t start = 0;
    uintptr_t end = 0;
    if (!memory::read(g_snap.handle, g_snap.base + Offsets::Creator::MapStart, &start, sizeof(start)) ||
        !memory::read(g_snap.handle, g_snap.base + Offsets::Creator::MapEnd, &end, sizeof(end)))
        return 0;
    if (!plausible(start) || end <= start || end - start > 0x400000 || ((end - start) % 16) != 0)
        return 0;

    const size_t bytes = static_cast<size_t>(end - start);
    std::vector<uint8_t> buckets(bytes);
    if (!memory::read(g_snap.handle, start, buckets.data(), buckets.size()))
        return 0;

    for (size_t i = 0; i + 16 <= buckets.size(); i += 16) {
        uintptr_t key = 0;
        uintptr_t value = 0;
        std::memcpy(&key, buckets.data() + i, sizeof(key));
        std::memcpy(&value, buckets.data() + i + 8, sizeof(value));
        if (!plausible(key) || !plausible(value))
            continue;

        char name[128]{};
        if (!memory::read(g_snap.handle, key, name, sizeof(name) - 1))
            continue;
        if (className == name)
            return value;
    }

    return 0;
}

}
