#pragma once

#include "platform.hpp"
#include "offsets.hpp"
#include <string>
#include <cstdint>
#include <cstddef>
#include <vector>

namespace memory {

using uptr = uintptr_t;

struct Target {
    HANDLE handle = nullptr;   // process handle owned by the Attachment
    pid_t pid = 0;
    uptr base = 0;
    cpu_type_t arch = CPU_TYPE_X86_64;
};

// A hook block in the target: `code` lives at block, its data at block + page.
// The 8-byte marker in the code is replaced with the data address.
struct Hook {
    HANDLE handle = nullptr;   // duplicated handle owned by the hook
    uptr block = 0;
    uptr slot = 0;
    uptr original = 0;
    bool x86 = true;
};

namespace hooks {

inline constexpr size_t page = 4096;
inline constexpr size_t size = page * 2;

bool install(Hook& hook, uptr slot, uptr original, std::vector<uint8_t> code, uint64_t marker, const void* data, size_t length);
bool write(const Hook& hook, uptr address, const void* data, size_t length);
bool remove(Hook& hook, size_t active);

}

void use(Target* target);
bool isX86();
bool valid(uptr addr);
bool read(uptr addr, void* out, size_t size);
bool read(HANDLE process, uptr addr, void* out, size_t size);
bool write(uptr addr, const void* in, size_t size);
bool write(HANDLE process, uptr addr, const void* in, size_t size);

// Counters of memory::write() paths, for /pfmods/state diagnostics.
struct WriteStats {
    uint64_t calls = 0;
    uint64_t fast = 0;
    uint64_t fallbacks = 0;
};
WriteStats writeStats();
// Temporarily makes the pages writable, writes, then restores the protection.
bool writeProtected(HANDLE process, uptr addr, const void* in, size_t size);
bool protect(HANDLE process, uptr addr, size_t size, DWORD protection, DWORD* old = nullptr);
std::string readString(uptr addr, size_t limit = 256);

void setProcess(HANDLE process);
HANDLE processHandle();
pid_t processId();

bool attach();
bool inspect(pid_t pid, Target& out);
void release(Target& target);
uptr base();
uptr allocate(size_t size);
bool deallocate(uptr addr, size_t size);

template <typename T>
T read(uptr addr) {
    T v{};
    memory::read(addr, &v, sizeof(T));
    return v;
}

template <typename T>
bool write(uptr addr, T v) {
    return memory::write(addr, &v, sizeof(T));
}

}
