#include "dm.hpp"
#include <cstring>

namespace memory::hooks {

bool write(const Hook& hook, uptr address, const void* data, size_t length) {
    return memory::write(hook.handle, address, data, length);
}

bool install(Hook& hook, uptr slot, uptr original, std::vector<uint8_t> code, uint64_t marker, const void* data, size_t length) {
    if (hook.block || code.empty() || code.size() > page || length > page)
        return false;

    auto process = memory::processHandle();
    if (!process)
        return false;

    uptr current = 0;
    if (!memory::read(process, slot, &current, sizeof(current)) || current != original)
        return false;

    HANDLE owned = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &owned, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return false;

    hook.handle = owned;
    hook.slot = slot;
    hook.original = original;
    hook.x86 = memory::isX86();

    uptr block = reinterpret_cast<uptr>(VirtualAllocEx(owned, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!block) {
        CloseHandle(owned);
        hook = {};
        return false;
    }
    hook.block = block;

    // The stub loads its data from the second page: block + page.
    auto address = block + page;
    bool found = false;
    for (size_t i = 0; i + sizeof(marker) <= code.size(); ++i) {
        if (std::memcmp(code.data() + i, &marker, sizeof(marker)))
            continue;
        std::memcpy(code.data() + i, &address, sizeof(address));
        found = true;
    }

    bool ok = found && write(hook, block, code.data(), code.size()) && write(hook, address, data, length);
    DWORD old = 0;
    if (ok)
        ok = VirtualProtectEx(owned, reinterpret_cast<void*>(block), page, PAGE_EXECUTE_READ, &old) != 0;
    if (ok)
        FlushInstructionCache(owned, reinterpret_cast<void*>(block), page);

    if (ok) {
        // Re-check the slot right before the switch so a concurrent engine
        // update (function descriptor rebuilt) never gets overwritten.
        current = 0;
        ok = memory::read(owned, slot, &current, sizeof(current)) && current == original &&
            write(hook, slot, &block, sizeof(block));
    }

    if (!ok) {
        VirtualFreeEx(owned, reinterpret_cast<void*>(block), 0, MEM_RELEASE);
        CloseHandle(owned);
        hook = {};
    }
    return ok;
}

bool remove(Hook& hook, size_t active) {
    if (!hook.block)
        return true;

    uptr current = 0;
    bool ok = memory::read(hook.handle, hook.slot, &current, sizeof(current));
    if (ok && current == hook.block) {
        ok = write(hook, hook.slot, &hook.original, sizeof(hook.original));
        current = ok ? hook.original : current;
    }

    // Someone else already replaced the slot: nothing of ours is reachable
    // from the game any more. The stub block is left allocated on purpose.
    if (ok && current != hook.block && current != hook.original) {
        CloseHandle(hook.handle);
        hook = {};
        return true;
    }

    if (ok && current == hook.original) {
        // Wait for threads that entered the stub before the slot was restored.
        // The data page holds the in-flight counter at `active`.
        bool idle = false;
        for (int i = 0; i < 100; ++i) {
            uint64_t count = 0;
            if (!memory::read(hook.handle, hook.block + page + active, &count, sizeof(count)))
                break;
            if (!count) {
                idle = true;
                break;
            }
            Sleep(5);
        }
        // If a thread is still inside, keep the stub mapped (leak one page)
        // instead of freeing code that is executing.
        if (idle)
            VirtualFreeEx(hook.handle, reinterpret_cast<void*>(hook.block), 0, MEM_RELEASE);
    }

    if (!ok)
        return false;

    CloseHandle(hook.handle);
    hook = {};
    return true;
}

}
