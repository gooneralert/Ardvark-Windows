#include "dm.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <tlhelp32.h>
#include <vector>

namespace memory {

static HANDLE process = nullptr;
static pid_t pid = 0;
static uptr imageBase = 0;
static thread_local Target* current = nullptr;

static constexpr wchar_t kRobloxProcess[] = L"RobloxPlayerBeta.exe";

void use(Target* target) {
    current = target;
}

void setProcess(HANDLE handle) {
    process = handle;
    imageBase = 0;
}

HANDLE processHandle() {
    return current ? current->handle : process;
}

pid_t processId() {
    return current ? current->pid : pid;
}

bool valid(uptr addr) {
    if (addr <= 0x10000)
        return false;
    if (addr >= 0x7FFFFFFFFFFF)
        return false;
    if (addr == 0xCCCCCCCCCCCCCCCCULL)
        return false;

    return true;
}

static bool isExecutable(DWORD protection) {
    switch (protection & 0xFF) {
    case PAGE_EXECUTE:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    default:
        return false;
    }
}

bool protect(HANDLE target, uptr addr, size_t size, DWORD protection, DWORD* old) {
    if (!target || !addr || !size)
        return false;

    DWORD previous = 0;
    if (!VirtualProtectEx(target, reinterpret_cast<void*>(addr), size, protection, &previous))
        return false;
    if (old)
        *old = previous;
    return true;
}

bool read(HANDLE target, uptr addr, void* out, size_t size) {
    if (!valid(addr) || !out || !size || !target)
        return false;

    SIZE_T got = 0;
    return ReadProcessMemory(target, reinterpret_cast<const void*>(addr), out, size, &got) != 0 && got == size;
}

bool read(uptr addr, void* out, size_t size) {
    return read(processHandle(), addr, out, size);
}

using NtWriteVirtualMemoryFn = LONG (NTAPI *)(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);

static NtWriteVirtualMemoryFn ntWriteFn() {
    static const NtWriteVirtualMemoryFn fn = []() -> NtWriteVirtualMemoryFn {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll)
            return nullptr;
        return reinterpret_cast<NtWriteVirtualMemoryFn>(GetProcAddress(ntdll, "NtWriteVirtualMemory"));
    }();
    return fn;
}

static std::atomic<uint64_t> writeCalls{0};
static std::atomic<uint64_t> writeFast{0};
static std::atomic<uint64_t> writeFallbacks{0};

// WriteProcessMemory takes ~0.4 ms per 8-byte store when the target page is a
// Roblox Luau heap page (allocated and module pages take a few microseconds).
// NtWriteVirtualMemory on the same slot takes ~1 us, so use it first and keep
// WriteProcessMemory plus the VirtualProtectEx window as the fallback for
// protected pages.
static bool ntWrite(HANDLE target, uptr addr, const void* in, size_t size) {
    NtWriteVirtualMemoryFn fn = ntWriteFn();
    if (!fn)
        return false;
    SIZE_T put = 0;
    LONG status = fn(target, reinterpret_cast<PVOID>(addr), const_cast<void*>(in), size, &put);
    return status >= 0 && put == size;
}

WriteStats writeStats() {
    WriteStats out;
    out.calls = writeCalls.load(std::memory_order_relaxed);
    out.fast = writeFast.load(std::memory_order_relaxed);
    out.fallbacks = writeFallbacks.load(std::memory_order_relaxed);
    return out;
}

bool write(HANDLE target, uptr addr, const void* in, size_t size) {
    if (!valid(addr) || !in || !size || !target)
        return false;

    writeCalls.fetch_add(1, std::memory_order_relaxed);
    if (ntWrite(target, addr, in, size)) {
        writeFast.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    SIZE_T put = 0;
    if (WriteProcessMemory(target, reinterpret_cast<void*>(addr), in, size, &put) && put == size)
        return true;

    // Read-only pages (code, vtables, const tables) are retried under a
    // temporary RWX window.
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQueryEx(target, reinterpret_cast<const void*>(addr), &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || isExecutable(info.Protect))
        return false;

    DWORD old = 0;
    if (!VirtualProtectEx(target, reinterpret_cast<void*>(addr), size, PAGE_READWRITE, &old))
        return false;

    writeFallbacks.fetch_add(1, std::memory_order_relaxed);
    bool ok = ntWrite(target, addr, in, size);
    if (!ok) {
        put = 0;
        ok = WriteProcessMemory(target, reinterpret_cast<void*>(addr), in, size, &put) && put == size;
    }
    DWORD restored = 0;
    VirtualProtectEx(target, reinterpret_cast<void*>(addr), size, old, &restored);
    return ok;
}

bool write(uptr addr, const void* in, size_t size) {
    return write(processHandle(), addr, in, size);
}

bool writeProtected(HANDLE target, uptr addr, const void* in, size_t size) {
    if (!target || !addr || !in || !size)
        return false;

    DWORD old = 0;
    bool changed = VirtualProtectEx(target, reinterpret_cast<void*>(addr), size, PAGE_EXECUTE_READWRITE, &old) != 0;
    SIZE_T put = 0;
    bool ok = WriteProcessMemory(target, reinterpret_cast<void*>(addr), in, size, &put) != 0 && put == size;
    if (changed) {
        DWORD restored = 0;
        VirtualProtectEx(target, reinterpret_cast<void*>(addr), size, old, &restored);
    }
    return ok;
}

bool isX86() {
    // Windows port: only x64 targets are attached (inspect rejects WOW64), so
    // the 32-bit mac code path never applies. Returning true here made
    // fullbright and nofog return on their first line.
    const Target* target = current;
    return target && target->arch != CPU_TYPE_X86_64;
}

// Roblox strings use the MSVC std::string layout: length at +0x10, inline
// data below 16 bytes, otherwise a heap pointer at +0.
std::string readString(uptr addr, size_t limit) {
    if (!valid(addr))
        return {};

    int32_t len = 0;
    if (!read(addr + Offsets::RobloxString::Size, &len, sizeof(len)) || len <= 0 || static_cast<uint64_t>(len) > limit)
        return {};

    uptr data = addr;
    if (static_cast<uint64_t>(len) > Offsets::RobloxString::SsoCapacity) {
        if (!read(addr, &data, sizeof(data)) || !valid(data))
            return {};
    }

    std::string out(static_cast<size_t>(len), '\0');
    if (!read(data, out.data(), static_cast<size_t>(len)))
        return {};

    return out;
}

static bool readModuleBase(pid_t targetPid, uptr& outBase, bool& x64) {
    outBase = 0;
    x64 = false;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, static_cast<DWORD>(targetPid));
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;

    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, kRobloxProcess) == 0) {
                outBase = reinterpret_cast<uptr>(entry.modBaseAddr);
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    if (!outBase)
        return false;

    BOOL wow64 = FALSE;
    HANDLE probe = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(targetPid));
    if (!probe)
        return false;
    x64 = IsWow64Process(probe, &wow64) && !wow64;
    CloseHandle(probe);
    return x64;
}

bool inspect(pid_t targetPid, Target& out) {
    out = {};

    if (targetPid <= 0)
        return false;

    HANDLE handle = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION, FALSE, static_cast<DWORD>(targetPid));
    if (!handle)
        return false;

    uptr image = 0;
    bool x64 = false;
    if (!readModuleBase(targetPid, image, x64) || !x64) {
        CloseHandle(handle);
        return false;
    }

    out.handle = handle;
    out.pid = targetPid;
    out.base = image;
    out.arch = CPU_TYPE_X86_64;
    return true;
}

void release(Target& target) {
    if (target.handle) {
        CloseHandle(target.handle);
        target.handle = nullptr;
    }
    target = {};
}

static bool findRoblox(pid_t& outPid) {
    outPid = 0;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, kRobloxProcess) == 0) {
                outPid = static_cast<pid_t>(entry.th32ProcessID);
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

// Attaches the global default target to the first Roblox client. The API
// server uses per-process Targets through memory::use() instead.
bool attach() {
    pid_t targetPid = 0;
    if (!findRoblox(targetPid))
        return false;

    Target target{};
    if (!inspect(targetPid, target))
        return false;

    if (process && process != target.handle)
        CloseHandle(process);

    process = target.handle;
    pid = target.pid;
    imageBase = target.base;
    return true;
}

uptr base() {
    if (current)
        return current->base;
    return imageBase;
}

uptr allocate(size_t size) {
    auto target = processHandle();
    if (!target || !size)
        return 0;

    void* block = VirtualAllocEx(target, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return reinterpret_cast<uptr>(block);
}

bool deallocate(uptr addr, size_t size) {
    auto target = processHandle();
    if (!target || !addr || !size)
        return false;

    return VirtualFreeEx(target, reinterpret_cast<void*>(addr), 0, MEM_RELEASE) != 0;
}

}
