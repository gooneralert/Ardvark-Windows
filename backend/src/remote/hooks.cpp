#include "dm.hpp"
#include "remote.hpp"
#include <cstring>

// Windows remote-capture hooks are not available (see PORTING.md). The
// decode/format code stays portable; only the installer is a stub.

namespace remote::core {

bool check(uintptr_t addr, const uint8_t* want, size_t len) {
    if (!want || len == 0 || len > 64)
        return false;

    uint8_t got[64]{};
    return memory::read(addr, got, len) && std::memcmp(got, want, len) == 0;
}

bool dead(HANDLE task) {
    if (!task)
        return true;

    DWORD code = 0;
    return GetExitCodeProcess(task, &code) == 0 || code != STILL_ACTIVE;
}

bool Hook::install(HANDLE task, uintptr_t slotAddr, uintptr_t origAddr, const uint8_t* prologue, size_t prologueLen, bool vtableSlot, std::vector<uint8_t> code, uint64_t marker, const void* data, size_t dataLen, size_t activeField) {
    (void)task;
    (void)slotAddr;
    (void)origAddr;
    (void)prologue;
    (void)prologueLen;
    (void)vtableSlot;
    (void)code;
    (void)marker;
    (void)data;
    (void)dataLen;
    (void)activeField;
    return false;
}

bool Hook::remove(HANDLE task) {
    (void)task;
    return true;
}

}
