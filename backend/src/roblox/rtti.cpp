#include "dm.hpp"
#include "rtti.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace rtti {
namespace {

using memory::uptr;

struct Section {
    uptr addr = 0;
    uint32_t size = 0;
    uint32_t chars = 0;
};

// IMAGE_SCN_MEM_READ
bool readable(const Section& section) {
    return (section.chars & 0x40000000) != 0;
}

std::vector<Section> readableSections(uptr base) {
    std::vector<Section> out;
    if (!memory::valid(base))
        return out;

    uint32_t pe = 0;
    if (!memory::read(base + 0x3C, &pe, sizeof(pe)) || pe < 0x40 || pe > 0x1000000)
        return out;

    uint16_t count = 0;
    uint16_t optionalSize = 0;
    if (!memory::read(base + pe + 6, &count, sizeof(count)) ||
        !memory::read(base + pe + 0x14, &optionalSize, sizeof(optionalSize)) ||
        !count || count > 128)
        return out;

    const uptr table = base + pe + 0x18 + optionalSize;
    for (uint16_t i = 0; i < count; ++i) {
        const uptr entry = table + static_cast<uptr>(i) * 40;
        uint32_t size = 0, va = 0, chars = 0;
        if (!memory::read(entry + 8, &size, sizeof(size)) ||
            !memory::read(entry + 12, &va, sizeof(va)) ||
            !memory::read(entry + 36, &chars, sizeof(chars)))
            continue;
        if (!size || size >= 0x10000000 || !va)
            continue;
        Section section{base + va, size, chars};
        if (readable(section))
            out.push_back(section);
    }
    return out;
}

// A failed read becomes zeros so the scan keeps going: the last chunk of a
// section can touch an unreadable page.
void readChunk(uptr address, uint8_t* out, uint32_t size) {
    if (!memory::read(address, out, size))
        std::memset(out, 0, size);
}

constexpr uint32_t kChunk = 0x10000;

// name string -> TypeDescriptor (the name sits 0x10 bytes inside it).
uptr findTypeDescriptor(const std::vector<Section>& sections, const char* name, size_t length) {
    std::vector<uint8_t> buffer;
    for (const auto& section : sections) {
        for (uint32_t off = 0; off < section.size; off += kChunk) {
            const uint32_t size = std::min<uint32_t>(kChunk + static_cast<uint32_t>(length) + 0x20, section.size - off);
            buffer.resize(size);
            readChunk(section.addr + off, buffer.data(), size);
            for (uint32_t i = 0x10; i + length + 1 <= size; ++i) {
                if (buffer[i] != static_cast<uint8_t>(name[0]) ||
                    std::memcmp(buffer.data() + i, name, length) != 0 ||
                    buffer[i + length] != 0)
                    continue;
                return section.addr + off + i - 0x10;
            }
            if (section.size - off <= kChunk + static_cast<uint32_t>(length) + 0x20)
                break; // last chunk already covered the section tail
        }
    }
    return 0;
}

// RTTICompleteObjectLocator: signature 1 at +0, type descriptor RVA at +0xC.
uptr findLocator(const std::vector<Section>& sections, uint32_t typeRva) {
    std::vector<uint8_t> buffer;
    for (const auto& section : sections) {
        for (uint32_t off = 0; off < section.size; off += kChunk) {
            const uint32_t size = std::min<uint32_t>(kChunk, section.size - off);
            buffer.resize(size);
            readChunk(section.addr + off, buffer.data(), size);
            for (uint32_t j = 0; j + 16 <= size; j += 4) {
                uint32_t sig = 0, desc = 0;
                std::memcpy(&sig, buffer.data() + j, 4);
                if (sig != 1)
                    continue;
                std::memcpy(&desc, buffer.data() + j + 12, 4);
                if (desc == typeRva)
                    return section.addr + off + j;
            }
        }
    }
    return 0;
}

// The vtable starts right after the slot that holds the locator address.
uptr findVTable(const std::vector<Section>& sections, uptr locator) {
    std::vector<uint8_t> buffer;
    for (const auto& section : sections) {
        for (uint32_t off = 0; off < section.size; off += kChunk) {
            const uint32_t size = std::min<uint32_t>(kChunk, section.size - off);
            buffer.resize(size);
            readChunk(section.addr + off, buffer.data(), size);
            for (uint32_t j = 0; j + 8 <= size; j += 8) {
                uptr value = 0;
                std::memcpy(&value, buffer.data() + j, 8);
                if (value == locator)
                    return section.addr + off + j + 8;
            }
        }
    }
    return 0;
}

uptr resolve(uptr base, const char* name) {
    const auto sections = readableSections(base);
    if (sections.empty())
        return 0;

    const size_t length = std::strlen(name);
    const uptr descriptor = findTypeDescriptor(sections, name, length);
    if (!descriptor)
        return 0;

    const uptr locator = findLocator(sections, static_cast<uint32_t>(descriptor - base));
    if (!locator)
        return 0;

    return findVTable(sections, locator);
}

std::mutex cacheLock;
uptr cacheBase = 0;
std::unordered_map<std::string, uptr> cache;

} // namespace

uptr vtable(const char* mangledName) {
    if (!mangledName || !mangledName[0])
        return 0;

    const uptr base = memory::base();
    if (!memory::valid(base))
        return 0;

    {
        std::lock_guard hold(cacheLock);
        if (cacheBase != base) {
            cache.clear();
            cacheBase = base;
        }
        auto found = cache.find(mangledName);
        if (found != cache.end())
            return found->second;
    }

    const uptr address = resolve(base, mangledName);
    if (!address)
        return 0;

    std::lock_guard hold(cacheLock);
    if (cacheBase == base)
        cache[mangledName] = address;
    return address;
}

uptr vtableAny(const char* const* names) {
    if (!names)
        return 0;
    for (size_t i = 0; names[i]; ++i) {
        if (const uptr address = vtable(names[i]))
            return address;
    }
    return 0;
}

}
