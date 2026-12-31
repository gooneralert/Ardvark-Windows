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
// Several .data slots pass this chain at the same time: the Roblox app keeps
// its home-menu DataModel ("LuaApp") in memory when a game starts, next to
// the game DataModel. isLoaded() tells the two apart, so every slot is
// checked before it is used.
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

// Only a loaded place has a place id; the home-menu DataModel has none.
bool isLoaded(HANDLE handle, uptr game) {
    return readQword(handle, game + Offsets::DataModel::PlaceId) != 0;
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
// chainGame. A loaded game wins; a home-menu chain is kept as the fallback
// (Roblox has no game then), so the scan only stops early for a game.
uptr scanSlot(HANDLE handle, uptr base, uptr& game) {
    game = 0;
    uptr address = 0;
    uint32_t size = 0;
    if (!dataSection(handle, base, address, size))
        return 0;

    uptr menuSlot = 0;
    uptr menuGame = 0;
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
            const uptr found = chainGame(handle, base, slot);
            if (!found)
                continue;
            if (isLoaded(handle, found)) {
                game = found;
                return slot;
            }
            if (!menuSlot) {
                menuSlot = slot;
                menuGame = found;
            }
        }
    }
    if (menuSlot) {
        game = menuGame;
        return menuSlot;
    }
    return 0;
}

std::mutex slotLock;
std::unordered_map<uptr, uptr> slotCache; // image base -> FakeDataModel slot
std::unordered_map<uptr, uptr> menuProbe; // image base -> voted slot value when only the menu DataModel was found
std::unordered_map<uptr, std::chrono::steady_clock::time_point> slotMiss; // base -> last failed scan
std::mutex discoverLock; // one .data scan at a time

uptr cachedSlot(uptr base) {
    std::lock_guard hold(slotLock);
    const auto found = slotCache.find(base);
    return found == slotCache.end() ? 0 : found->second;
}

bool missedFor(uptr base, std::chrono::seconds window) {
    std::lock_guard hold(slotLock);
    const auto found = slotMiss.find(base);
    return found != slotMiss.end() && std::chrono::steady_clock::now() - found->second < window;
}

bool recentlyMissed(uptr base) {
    return missedFor(base, std::chrono::seconds(2));
}

// True while the last scan found only the home-menu DataModel and is recent.
// After the window the scan runs again, so a game that starts in a slot other
// than the voted one is still found (a stale offsets vote must not freeze on
// the menu DataModel).
bool menuRecent(uptr base) {
    return missedFor(base, std::chrono::seconds(10));
}

void rememberMiss(uptr base) {
    std::lock_guard hold(slotLock);
    slotCache.erase(base);
    menuProbe.erase(base);
    slotMiss[base] = std::chrono::steady_clock::now();
}

void rememberSlot(uptr base, uptr slot) {
    std::lock_guard hold(slotLock);
    slotCache[base] = slot;
    menuProbe.erase(base);
    slotMiss.erase(base);
}

// The home-menu DataModel is not a game. Keep it as the attachment target and
// remember the voted slot value, so calls skip rescans until Roblox changes
// it or the menu state gets old.
void rememberMenu(uptr base, uptr slot, uptr probe) {
    std::lock_guard hold(slotLock);
    slotCache[base] = slot;
    menuProbe[base] = probe;
    slotMiss[base] = std::chrono::steady_clock::now();
}

bool sameMenuProbe(uptr base, uptr probe) {
    std::lock_guard hold(slotLock);
    const auto found = menuProbe.find(base);
    return found != menuProbe.end() && found->second == probe;
}

} // namespace

namespace gov {

uptr game(HANDLE handle, uptr base) {
    if (!handle || !memory::valid(base))
        return 0;

    // Both the game DataModel and the home-menu DataModel ("LuaApp", place id
    // 0) pass chainGame while a game is loaded. A chain with a place id is the
    // game and wins; the menu chain is only a fallback, so the backend still
    // attaches and serves HTTP while Roblox shows the menu.
    uptr fallback = 0;

    const uptr cached = cachedSlot(base);
    if (cached) {
        const uptr found = chainGame(handle, base, cached);
        if (found && isLoaded(handle, found))
            return found;
        if (found)
            fallback = found;
    }

    const uptr voted = Offsets::FakeDataModel::Pointer;
    if (voted && voted != cached) {
        const uptr found = chainGame(handle, base, voted);
        if (found && isLoaded(handle, found)) {
            rememberSlot(base, voted);
            return found;
        }
        if (found && !fallback)
            fallback = found;
    }

    // Only the menu is up: skip the .data scan while the voted slot (the game
    // slot) is unchanged and the last scan is recent. When the voted slot
    // changes, or the menu state gets old, the scan runs again.
    const uptr probe = voted ? readQword(handle, base + voted) : 0;
    if (recentlyMissed(base) || (fallback && sameMenuProbe(base, probe) && menuRecent(base)))
        return fallback;

    // Single flight: concurrent callers wait for one scan and then reuse it.
    std::lock_guard hold(discoverLock);
    const uptr again = cachedSlot(base);
    if (again && again != cached) {
        const uptr found = chainGame(handle, base, again);
        if (found && isLoaded(handle, found))
            return found;
        if (found && !fallback)
            fallback = found;
    }
    if (recentlyMissed(base))
        return fallback;

    uptr foundGame = 0;
    const uptr found = scanSlot(handle, base, foundGame);
    if (!found) {
        rememberMiss(base);
        return fallback;
    }
    if (isLoaded(handle, foundGame)) {
        rememberSlot(base, found);
        return foundGame;
    }
    rememberMenu(base, found, probe);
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
