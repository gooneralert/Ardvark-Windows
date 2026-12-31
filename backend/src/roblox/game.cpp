#include "dm.hpp"
#include <chrono>
#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>

namespace {

using memory::uptr;

uptr readQword(HANDLE handle, uptr address) {
    uptr value = 0;
    memory::read(handle, address, &value, sizeof(value));
    return value;
}

// Same layout as memory::readString, with an explicit process handle.
std::string readString(HANDLE handle, uptr address, size_t limit) {
    if (!memory::valid(address))
        return {};

    int32_t length = 0;
    if (!memory::read(handle, address + Offsets::RobloxString::Size, &length, sizeof(length)) || length <= 0 || static_cast<uint64_t>(length) > limit)
        return {};

    uptr data = address;
    if (static_cast<uint64_t>(length) > Offsets::RobloxString::SsoCapacity) {
        if (!memory::read(handle, address, &data, sizeof(data)) || !memory::valid(data))
            return {};
    }

    std::string out(static_cast<size_t>(length), '\0');
    if (!memory::read(handle, data, out.data(), static_cast<size_t>(length)))
        return {};

    return out;
}

std::string className(HANDLE handle, uptr inst) {
    if (!memory::valid(inst))
        return {};

    const uptr descriptor = readQword(handle, inst + Offsets::Instance::ClassDescriptor);
    if (!memory::valid(descriptor))
        return {};

    const uptr name = readQword(handle, descriptor + Offsets::Instance::ClassName);
    if (!memory::valid(name))
        return {};

    return readString(handle, name, 128);
}

bool hasChildren(HANDLE handle, uptr inst) {
    const uptr holder = readQword(handle, inst + Offsets::Instance::ChildrenStart);
    if (!memory::valid(holder))
        return false;

    const uptr begin = readQword(handle, holder);
    const uptr end = readQword(handle, holder + Offsets::Instance::ChildrenEnd);
    return memory::valid(begin) && memory::valid(end) && end > begin && end - begin <= 0x200000;
}

// fake (DataModel vtable) -> real DataModel -> Workspace with children.
// The dump votes picked slot 0x93ecdf0, but the live slot that holds the
// loaded game changes with the game state (0x93ecdf0 held a DataModel with
// Workspace = 0); every slot is checked before it is used.
uptr chainGame(HANDLE handle, uptr base, uptr slot) {
    const uptr fake = readQword(handle, base + slot);
    if (!memory::valid(fake))
        return 0;

    const uptr game = readQword(handle, fake + Offsets::FakeDataModel::RealDataModel);
    if (!memory::valid(game) || className(handle, game) != "DataModel")
        return 0;

    const uptr workspace = readQword(handle, game + Offsets::DataModel::Workspace);
    if (!memory::valid(workspace) || className(handle, workspace) != "Workspace")
        return 0;

    return hasChildren(handle, game) ? game : 0;
}

bool dataSection(HANDLE handle, uptr base, uptr& address, uint32_t& size) {
    address = 0;
    size = 0;

    uint32_t pe = 0;
    if (!memory::read(handle, base + 0x3C, &pe, sizeof(pe)) || pe < 0x40 || pe > 0x1000000)
        return false;

    uint16_t count = 0;
    uint16_t optionalSize = 0;
    if (!memory::read(handle, base + pe + 6, &count, sizeof(count)) || !memory::read(handle, base + pe + 0x14, &optionalSize, sizeof(optionalSize)) || !count || count > 128)
        return false;

    const uptr table = base + pe + 0x18 + optionalSize;
    for (uint16_t i = 0; i < count; ++i) {
        const uptr entry = table + static_cast<uptr>(i) * 40;
        char name[8] = {};
        uint32_t virtualSize = 0, virtualAddress = 0;
        if (!memory::read(handle, entry, name, sizeof(name)) || !memory::read(handle, entry + 8, &virtualSize, sizeof(virtualSize)) || !memory::read(handle, entry + 12, &virtualAddress, sizeof(virtualAddress)))
            continue;
        if (std::memcmp(name, ".data", 6) != 0 || !virtualSize || virtualSize > 0x10000000 || !virtualAddress)
            continue;
        address = base + virtualAddress;
        size = virtualSize;
        return true;
    }
    return false;
}

// Scan the image .data section for a FakeDataModel slot whose chain passes
// chainGame. The live slot that holds the loaded game changes with the game
// state, so the voted slot can be stale.
uptr scanSlot(HANDLE handle, uptr base, uptr& game) {
    game = 0;
    uptr address = 0;
    uint32_t size = 0;
    if (!dataSection(handle, base, address, size))
        return 0;

    constexpr uint32_t chunk = 0x10000;
    std::vector<uint8_t> buffer;
    for (uint32_t offset = 0; offset + 8 <= size; offset += chunk) {
        const uint32_t length = std::min<uint32_t>(chunk, size - offset);
        buffer.resize(length);
        if (!memory::read(handle, address + offset, buffer.data(), length))
            continue;

        for (uint32_t i = 0; i + 8 <= length; i += 8) {
            uptr pointer = 0;
            std::memcpy(&pointer, buffer.data() + i, 8);
            if (!memory::valid(pointer))
                continue;

            const uptr slot = (address - base) + static_cast<uptr>(offset) + i;
            if (const uptr found = chainGame(handle, base, slot)) {
                game = found;
                return slot;
            }
        }
    }
    return 0;
}

std::mutex slotLock;
std::unordered_map<uptr, uptr> slotCache; // image base -> FakeDataModel slot
std::unordered_map<uptr, std::chrono::steady_clock::time_point> slotMiss; // base -> last failed scan
std::mutex discoverLock; // one .data scan at a time

uptr cachedSlot(uptr base) {
    std::lock_guard hold(slotLock);
    const auto found = slotCache.find(base);
    return found == slotCache.end() ? 0 : found->second;
}

bool recentlyMissed(uptr base) {
    std::lock_guard hold(slotLock);
    const auto found = slotMiss.find(base);
    return found != slotMiss.end() && std::chrono::steady_clock::now() - found->second < std::chrono::seconds(2);
}

void rememberMiss(uptr base) {
    std::lock_guard hold(slotLock);
    slotCache.erase(base);
    slotMiss[base] = std::chrono::steady_clock::now();
}

void rememberSlot(uptr base, uptr slot) {
    std::lock_guard hold(slotLock);
    slotCache[base] = slot;
    slotMiss.erase(base);
}

} // namespace

namespace gov {

uptr game(HANDLE handle, uptr base) {
    if (!handle || !memory::valid(base))
        return 0;

    const uptr cached = cachedSlot(base);
    if (cached) {
        if (const uptr game = chainGame(handle, base, cached))
            return game;
    }

    const uptr voted = Offsets::FakeDataModel::Pointer;
    if (voted && voted != cached) {
        if (const uptr game = chainGame(handle, base, voted)) {
            rememberSlot(base, voted);
            return game;
        }
    }

    if (recentlyMissed(base))
        return 0;

    // Single flight: concurrent callers wait for one scan and then reuse it.
    std::lock_guard hold(discoverLock);
    const uptr again = cachedSlot(base);
    if (again && again != cached) {
        if (const uptr game = chainGame(handle, base, again))
            return game;
    }
    if (recentlyMissed(base))
        return 0;

    uptr foundGame = 0;
    const uptr found = scanSlot(handle, base, foundGame);
    if (!found) {
        rememberMiss(base);
        return 0;
    }

    rememberSlot(base, found);
    return foundGame;
}

uptr game(uptr base) {
    return game(memory::processHandle(), base);
}

std::vector<uptr> players() {
    std::vector<uptr> out;
    auto service = services::PlayerService();
    if (!memory::valid(service))
        return out;

    for (auto player : instance::children(service)) {
        if (instance::className(player) == "Player")
            out.push_back(player);
    }

    return out;
}

uptr character(uptr player) {
    if (!memory::valid(player))
        return 0;

    return memory::read<uptr>(player + Offsets::Player::ModelInstance);
}

uptr humanoid(uptr character) {
    if (!memory::valid(character))
        return 0;

    return instance::findFirstChildOfClass(character, "Humanoid");
}

}
