#include "dm.hpp"
#include "reflection.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <tlhelp32.h>
#include <vector>

// Windows call gate.
//
// The mac build ran game-thread work through the DataModel task queue. On
// Windows (no task-queue offsets) this file hooks a hot bound-function slot
// with a small stub. Every time the engine calls the hooked method the stub
// first calls the original function, then runs one pending command on the
// game thread and stores its result. The stub and command layout follow the
// working CleanEspBase gate (roblox-source-1-master/.../cheat/luavm/gate):
// the hook only wraps the slot for the duration of the call, the game thread
// executes arbitrary engine functions with the normal Windows x64 ABI.
//
// NONE of this is verified against a live client. Every step validates reads
// and fails cleanly; the property getter call shape for tasks::hit mirrors
// CleanEspBase's Lua property reader (luavm/game/props.cpp).

namespace tasks {

namespace {

constexpr uintptr_t stPending = 0x00; // u32: 1 = command waiting
constexpr uintptr_t stDone = 0x04;    // u32: 1 = stub executed the command
constexpr uintptr_t stFn = 0x08;      // u64: function to call
constexpr uintptr_t stA0 = 0x10;
constexpr uintptr_t stA1 = 0x18;
constexpr uintptr_t stA2 = 0x20;
constexpr uintptr_t stA3 = 0x28;
constexpr uintptr_t stRet = 0x30;   // u64: rax of the command
constexpr uintptr_t stCalls = 0x38; // u64: stub entry counter (cold detection)
constexpr uintptr_t stTid = 0x40;   // u64: optional thread filter (0 = any)
constexpr uintptr_t stA4 = 0x48;    // u64: 5th integer argument
constexpr uintptr_t stFret = 0x50;  // u64: xmm0 of the command
constexpr uintptr_t stXmm = 0x58;   // u64: xmm0 argument

constexpr size_t kStatePageSize = 0x1000;
constexpr size_t kStubOrigOff = 0x1F; // imm64 orig inside the stub
constexpr DWORD kTimeoutMs = 3000;

// Read-only Instance getters first (they hold no locks and cannot deadlock);
// Clone is last because it can take the DataModel write lock.
const char* const kCandidates[] = {"IsA", "GetAttribute", "FindFirstChild", "GetChildren", "FindFirstChildOfClass", "WaitForChild", "GetDescendants", "Clone"};
constexpr int kCandidateCount = static_cast<int>(sizeof(kCandidates) / sizeof(kCandidates[0]));
constexpr uint64_t kAllCold = (1ULL << kCandidateCount) - 1;

thread_local State* bound = nullptr;

struct StubCode {
    std::vector<uint8_t> bytes;
    size_t origLoad = 0;
};

void put(std::vector<uint8_t>& out, std::initializer_list<uint8_t> data) {
    out.insert(out.end(), data.begin(), data.end());
}

void put32(std::vector<uint8_t>& out, uint32_t value) {
    const auto* p = reinterpret_cast<const uint8_t*>(&value);
    out.insert(out.end(), p, p + 4);
}

void put64(std::vector<uint8_t>& out, uint64_t value) {
    const auto* p = reinterpret_cast<const uint8_t*>(&value);
    out.insert(out.end(), p, p + 8);
}

// Stub layout (state in r10):
//   lock inc [r10+calls]; if !pending jump orig
//   take: atomically claim pending, call orig (keeps engine semantics and the
//   caller's return value), then call fn(a0..a4, xmm0), store rax/xmm0, done=1,
//   restore the original return value and return.
StubCode buildStub(uintptr_t state, uintptr_t orig) {
    StubCode stub;
    auto& c = stub.bytes;

    put(c, {0x49, 0xBA}); // mov r10, imm64 state
    put64(c, state);
    put(c, {0xF0, 0x49, 0xFF, 0x42, static_cast<uint8_t>(stCalls)}); // lock inc qword [r10+calls]
    put(c, {0x41, 0x83, 0x3A, 0x00});                              // cmp dword [r10], 0
    put(c, {0x0F, 0x85});                                          // jne slow
    const size_t jneSlow = c.size();
    put32(c, 0);

    const size_t pass = c.size();
    put(c, {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00}); // jmp qword [rip+0]
    stub.origLoad = c.size();
    put64(c, orig);

    const size_t slow = c.size();
    put(c, {0x49, 0x8B, 0x42, static_cast<uint8_t>(stTid)}); // mov rax, [r10+tid]
    put(c, {0x48, 0x85, 0xC0});                              // test rax, rax
    put(c, {0x74, 0x00});                                    // je take
    const size_t jeTake = c.size() - 1;
    put(c, {0x65, 0x4C, 0x8B, 0x1C, 0x25}); // mov r11, gs:[0x48]
    put32(c, 0x48);
    put(c, {0x4C, 0x39, 0xD8}); // cmp rax, r11
    put(c, {0x0F, 0x85});       // jne pass
    const size_t jnePass1 = c.size();
    put32(c, 0);

    const size_t take = c.size();
    put(c, {0xB8, 0x01, 0x00, 0x00, 0x00}); // mov eax, 1
    put(c, {0x45, 0x31, 0xDB});             // xor r11d, r11d
    put(c, {0xF0, 0x45, 0x0F, 0xB1, 0x1A}); // lock cmpxchg [r10], r11d
    put(c, {0x0F, 0x85});                   // jne pass
    const size_t jnePass2 = c.size();
    put32(c, 0);

    put(c, {0x48, 0x81, 0xEC}); // sub rsp, 0xA8 (shadow space + 5th arg slot)
    put32(c, 0xA8);
    put(c, {0x4C, 0x89, 0x94, 0x24}); // mov [rsp+0x80], r10
    put32(c, 0x80);
    put(c, {0x48, 0xB8}); // mov rax, orig
    put64(c, orig);
    put(c, {0xFF, 0xD0});                // call rax (original function, original args)
    put(c, {0x48, 0x89, 0x84, 0x24});    // mov [rsp+0x88], rax
    put32(c, 0x88);
    put(c, {0x0F, 0x11, 0x84, 0x24});    // movups [rsp+0x90], xmm0
    put32(c, 0x90);
    put(c, {0x4C, 0x8B, 0x94, 0x24});    // mov r10, [rsp+0x80]
    put32(c, 0x80);
    put(c, {0x49, 0x8B, 0x42, static_cast<uint8_t>(stFn)}); // mov rax, [r10+fn]
    put(c, {0x49, 0x8B, 0x4A, static_cast<uint8_t>(stA0)}); // mov rcx, [r10+a0]
    put(c, {0x49, 0x8B, 0x52, static_cast<uint8_t>(stA1)}); // mov rdx, [r10+a1]
    put(c, {0x4D, 0x8B, 0x42, static_cast<uint8_t>(stA2)}); // mov r8,  [r10+a2]
    put(c, {0x4D, 0x8B, 0x4A, static_cast<uint8_t>(stA3)}); // mov r9,  [r10+a3]
    put(c, {0x4D, 0x8B, 0x5A, static_cast<uint8_t>(stA4)}); // mov r11, [r10+a4]
    put(c, {0x4C, 0x89, 0x5C, 0x24, 0x20});                 // mov [rsp+0x20], r11
    put(c, {0xF3, 0x41, 0x0F, 0x7E, 0x42, static_cast<uint8_t>(stXmm)}); // movq xmm0, [r10+xmm]
    put(c, {0xF3, 0x41, 0x0F, 0x7E, 0x4A, static_cast<uint8_t>(stXmm)}); // movq xmm1, [r10+xmm]
    put(c, {0xFF, 0xD0});                // call rax (pending command)
    put(c, {0x4C, 0x8B, 0x94, 0x24});    // mov r10, [rsp+0x80]
    put32(c, 0x80);
    put(c, {0x49, 0x89, 0x42, static_cast<uint8_t>(stRet)});  // mov [r10+ret], rax
    put(c, {0x66, 0x41, 0x0F, 0xD6, 0x42, static_cast<uint8_t>(stFret)}); // movq [r10+fret], xmm0
    put(c, {0x41, 0xC7, 0x42, static_cast<uint8_t>(stDone)}); // mov dword [r10+done], 1
    put32(c, 1);
    put(c, {0x48, 0x8B, 0x84, 0x24}); // mov rax, [rsp+0x88]
    put32(c, 0x88);
    put(c, {0x0F, 0x10, 0x84, 0x24}); // movups xmm0, [rsp+0x90]
    put32(c, 0x90);
    put(c, {0x48, 0x81, 0xC4}); // add rsp, 0xA8
    put32(c, 0xA8);
    put(c, {0xC3}); // ret

    auto rel32 = [&](size_t at, size_t target) {
        const int32_t rel = static_cast<int32_t>(static_cast<intptr_t>(target) - static_cast<intptr_t>(at + 4));
        std::memcpy(c.data() + at, &rel, sizeof(rel));
    };
    rel32(jneSlow, slow);
    rel32(jnePass1, pass);
    rel32(jnePass2, pass);
    c[jeTake] = static_cast<uint8_t>(take - (jeTake + 1));
    return stub;
}

bool isExecutableProtect(DWORD protection) {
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

uintptr_t readSizeOfImage(HANDLE handle, uintptr_t base) {
    uint32_t lfanew = 0;
    if (!memory::read(handle, base + 0x3C, &lfanew, sizeof(lfanew)) || lfanew < 0x40 || lfanew > 0x1000)
        return 0;
    uint32_t size = 0;
    if (!memory::read(handle, base + lfanew + 0x50, &size, sizeof(size)) || size < 0x10000 || size > 0x40000000)
        return 0;
    return size;
}

// A stale stub from an earlier run (crash without clear) is recognised by its
// first instruction and the embedded original pointer.
uintptr_t unwrapStale(HANDLE handle, uintptr_t fn, uintptr_t base, size_t moduleSize) {
    uint8_t head[2]{};
    if (!memory::read(handle, fn, head, sizeof(head)) || head[0] != 0x49 || head[1] != 0xBA)
        return 0;

    uint8_t jump[2]{};
    if (!memory::read(handle, fn + kStubOrigOff - 6, jump, sizeof(jump)) || jump[0] != 0xFF || jump[1] != 0x25)
        return 0;

    uintptr_t orig = 0;
    if (!memory::read(handle, fn + kStubOrigOff, &orig, sizeof(orig)) || orig < base || orig >= base + moduleSize)
        return 0;
    return orig;
}

bool moduleRange(HANDLE process, const wchar_t* name, uintptr_t& base, size_t& size) {
    const DWORD pid = GetProcessId(process);
    if (!pid)
        return false;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;

    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Module32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, name) == 0) {
                base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                size = entry.modBaseSize;
                found = base != 0 && size != 0;
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

// Looks for an unused run of padding (int3 / zero / nop bytes) inside the
// executable sections of a loaded module. Used instead of VirtualAllocEx so
// the stub lives in an existing executable image (CFG-valid).
uintptr_t findCaveIn(HANDLE process, uintptr_t base, size_t size, size_t need, bool ccOnly) {
    uintptr_t addr = base + 0x1000;
    const uintptr_t limit = base + size;
    std::vector<uint8_t> buffer;
    MEMORY_BASIC_INFORMATION info{};

    while (addr < limit && VirtualQueryEx(process, reinterpret_cast<const void*>(addr), &info, sizeof(info))) {
        const uintptr_t regionBase = reinterpret_cast<uintptr_t>(info.BaseAddress);
        const uintptr_t regionEnd = regionBase + info.RegionSize;
        if (regionEnd <= addr)
            break;

        const bool usable = info.State == MEM_COMMIT && !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && isExecutableProtect(info.Protect);
        if (usable) {
            const uintptr_t from = regionBase > addr ? regionBase : addr;
            const uintptr_t to = regionEnd < limit ? regionEnd : limit;
            const size_t length = to > from ? static_cast<size_t>(to - from) : 0;
            if (length >= need && length <= 0x1000000) {
                buffer.resize(length);
                if (memory::read(process, from, buffer.data(), buffer.size())) {
                    size_t run = 0;
                    for (size_t i = 0; i < buffer.size(); ++i) {
                        const uint8_t value = buffer[i];
                        const bool padding = value == 0xCC || (!ccOnly && (value == 0x00 || value == 0x90));
                        if (!padding) {
                            run = 0;
                            continue;
                        }
                        if (++run < need + 0x10)
                            continue;

                        const uintptr_t start = from + i + 1 - run;
                        const uintptr_t cave = (start + 0x0F) & ~static_cast<uintptr_t>(0x0F);
                        if (cave + need <= start + run)
                            return cave;
                    }
                }
            }
        }

        addr = regionEnd;
    }
    return 0;
}

uintptr_t findExecCave(HANDLE process, size_t need) {
    static const wchar_t* const dlls[] = {
        L"winsta.dll", L"win32u.dll", L"uxtheme.dll", L"dwmapi.dll", L"msctf.dll", L"TextInputFramework.dll",
        L"CoreMessaging.dll", L"imm32.dll", L"gdi32.dll", L"ole32.dll", L"combase.dll", L"shcore.dll",
    };

    for (int pass = 0; pass < 2; ++pass) {
        for (const wchar_t* name : dlls) {
            uintptr_t base = 0;
            size_t size = 0;
            if (!moduleRange(process, name, base, size))
                continue;
            const uintptr_t cave = findCaveIn(process, base, size, need, pass == 0);
            if (cave)
                return cave;
        }
    }
    return 0;
}

// Without this CFG kills the process on the first call of a VirtualAllocEx
// stub.
bool markCfg(HANDLE process, uintptr_t target) {
    static FARPROC proc = []() -> FARPROC {
        const char* modules[] = {"kernelbase.dll", "kernel32.dll", "api-ms-win-core-memory-l1-1-3.dll"};
        for (const char* module : modules) {
            HMODULE handle = GetModuleHandleA(module);
            if (!handle)
                handle = LoadLibraryA(module);
            if (!handle)
                continue;
            FARPROC found = GetProcAddress(handle, "SetProcessValidCallTargets");
            if (found)
                return found;
        }
        return nullptr;
    }();
    if (!proc)
        return false;

    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const size_t page = info.dwPageSize ? info.dwPageSize : 0x1000;
    struct Entry {
        ULONG_PTR Offset;
        ULONG Flags;
    } entry{};
    entry.Offset = target & (page - 1);
    entry.Flags = 0x1; // CFG_CALL_TARGET_VALID

    using Fn = BOOL(WINAPI*)(HANDLE, PVOID, SIZE_T, ULONG, void*);
    return reinterpret_cast<Fn>(proc)(process, reinterpret_cast<void*>(target & ~(page - 1)), page, 1, &entry) != 0;
}

bool cfgEnabled(HANDLE process) {
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY policy{};
    if (!GetProcessMitigationPolicy(process, ProcessControlFlowGuardPolicy, &policy, sizeof(policy)))
        return false;
    return policy.EnableControlFlowGuard != 0;
}

// Drops the hook record. Stub blocks and the state page are intentionally not
// freed while the client is alive: the game thread may still be inside the
// stub, so leaking a page is safer than freeing executing code.
void forget(State& state, bool close) {
    if (state.block && state.slot && state.handle) {
        uintptr_t current = 0;
        if (memory::read(state.handle, state.slot, &current, sizeof(current)) && current == state.block)
            memory::write(state.handle, state.slot, &state.original, sizeof(state.original));
    }
    state.block = 0;
    state.slot = 0;
    state.original = 0;
    state.candidate = -1;
    state.cave = false;

    if (close) {
        if (state.handle)
            CloseHandle(state.handle);
        state.handle = nullptr;
        state.pid = 0;
        state.statePage = 0;
        state.cold = 0;
        state.epoch = 0;
    }
}

bool installLocked(State& state) {
    const HANDLE handle = state.handle;
    const uintptr_t base = memory::base();
    if (!base)
        return false;
    const size_t moduleSize = static_cast<size_t>(readSizeOfImage(handle, base));
    if (!moduleSize)
        return false;

    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1)
            state.cold = 0;

        for (int i = 0; i < kCandidateCount; ++i) {
            if (pass == 0 && (state.cold & (1ULL << i)))
                continue;

            const auto slots = reflection::boundSlots(kCandidates[i]);
            for (uintptr_t slot : slots) {
                uintptr_t current = 0;
                if (!memory::read(handle, slot, &current, sizeof(current)) || !current)
                    continue;

                const uintptr_t orig = (current >= base && current < base + moduleSize) ? current : unwrapStale(handle, current, base, moduleSize);
                if (!orig)
                    continue; // foreign hook or invalid slot

                if (!state.statePage) {
                    state.statePage = reinterpret_cast<uintptr_t>(VirtualAllocEx(handle, nullptr, kStatePageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
                    if (!state.statePage)
                        return false;
                }

                const StubCode code = buildStub(state.statePage, orig);
                uintptr_t block = findExecCave(handle, code.bytes.size());
                bool cave = block != 0;
                if (block) {
                    if (!memory::writeProtected(handle, block, code.bytes.data(), code.bytes.size()))
                        continue;
                } else {
                    block = reinterpret_cast<uintptr_t>(VirtualAllocEx(handle, nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
                    if (!block)
                        continue;
                    if (!memory::writeProtected(handle, block, code.bytes.data(), code.bytes.size())) {
                        VirtualFreeEx(handle, reinterpret_cast<void*>(block), 0, MEM_RELEASE);
                        continue;
                    }
                    const bool marked = markCfg(handle, block);
                    if (cfgEnabled(handle) && !marked) {
                        VirtualFreeEx(handle, reinterpret_cast<void*>(block), 0, MEM_RELEASE);
                        continue;
                    }
                }
                FlushInstructionCache(handle, reinterpret_cast<const void*>(block), code.bytes.size());

                if (!memory::write(handle, slot, &block, sizeof(block))) {
                    continue; // stub block is left allocated
                }

                uintptr_t verify = 0;
                if (!memory::read(handle, slot, &verify, sizeof(verify)) || verify != block) {
                    memory::write(handle, slot, &orig, sizeof(orig));
                    continue;
                }

                state.block = block;
                state.slot = slot;
                state.original = orig;
                state.candidate = i;
                state.cave = cave;
                state.epoch = api::current() ? api::current()->epoch.load() : 0;
                return true;
            }
        }
    }

    return false;
}

bool ensureLocked(State& state) {
    const HANDLE current = memory::processHandle();
    const pid_t pid = memory::processId();
    if (!current || !pid)
        return false;

    if (state.handle && state.pid != pid) {
        // Another client process is bound on this thread now (the handle is a
        // duplicate, so compare pids, not handle values).
        forget(state, true);
    }

    if (state.block) {
        uintptr_t value = 0;
        if (memory::read(state.handle, state.slot, &value, sizeof(value)) && value == state.block)
            return true;
        // The engine rebuilt the descriptor or someone replaced our stub.
        state.block = 0;
        state.slot = 0;
        state.original = 0;
        state.candidate = -1;
        state.cave = false;
    }

    if (!state.handle) {
        if (!DuplicateHandle(GetCurrentProcess(), current, GetCurrentProcess(), &state.handle, 0, FALSE, DUPLICATE_SAME_ACCESS))
            return false;
        state.pid = pid;
    }

    return installLocked(state);
}

bool invokeLocked(State& state, uintptr_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t xmm0, uintptr_t* ret, bool& cold) {
    cold = false;
    const HANDLE handle = state.handle;
    const uintptr_t page = state.statePage;

    uint64_t callsBefore = 0;
    if (!memory::read(handle, page + stCalls, &callsBefore, sizeof(callsBefore)))
        return false;

    const uint32_t zero = 0;
    const uint64_t zero64 = 0;
    if (!memory::write(handle, page + stDone, &zero, sizeof(zero)) ||
        !memory::write(handle, page + stRet, &zero64, sizeof(zero64)) ||
        !memory::write(handle, page + stFn, &fn, sizeof(fn)) ||
        !memory::write(handle, page + stA0, &a0, sizeof(a0)) ||
        !memory::write(handle, page + stA1, &a1, sizeof(a1)) ||
        !memory::write(handle, page + stA2, &a2, sizeof(a2)) ||
        !memory::write(handle, page + stA3, &a3, sizeof(a3)) ||
        !memory::write(handle, page + stA4, &a4, sizeof(a4)) ||
        !memory::write(handle, page + stXmm, &xmm0, sizeof(xmm0)))
        return false;

    // pending is written last so the stub never sees a half-written command.
    const uint32_t one = 1;
    if (!memory::write(handle, page + stPending, &one, sizeof(one)))
        return false;

    bool ok = false;
    int readFailures = 0;
    const ULONGLONG deadline = GetTickCount64() + kTimeoutMs;
    while (GetTickCount64() < deadline) {
        uint32_t done = 0;
        if (!memory::read(handle, page + stDone, &done, sizeof(done))) {
            if (++readFailures > 3)
                break;
            Sleep(1);
            continue;
        }
        if (done == 1) {
            uint64_t value = 0;
            if (ret && !memory::read(handle, page + stRet, &value, sizeof(value)))
                break;
            if (ret)
                *ret = static_cast<uintptr_t>(value);
            ok = true;
            break;
        }
        if (WaitForSingleObject(handle, 0) == WAIT_OBJECT_0)
            break; // client exited
        Sleep(1);
    }

    if (!ok) {
        // A command that completed right at the timeout still counts.
        uint32_t done = 0;
        if (memory::read(handle, page + stDone, &done, sizeof(done)) && done == 1) {
            uint64_t value = 0;
            if (!ret || memory::read(handle, page + stRet, &value, sizeof(value))) {
                if (ret)
                    *ret = static_cast<uintptr_t>(value);
                ok = true;
            }
        }
    }

    if (!ok) {
        memory::write(handle, page + stPending, &zero, sizeof(zero));
        uint64_t callsAfter = 0;
        if (memory::read(handle, page + stCalls, &callsAfter, sizeof(callsAfter)))
            cold = callsAfter == callsBefore;
    }
    return ok;
}

bool writeFrame(const localplayer::Data& player, const Frame& frame) {
    if (!memory::valid(player.primitive) || !Offsets::Primitive::CFrame)
        return false;
    for (float value : frame.value) {
        if (!std::isfinite(value))
            return false;
    }

    if (!memory::write(player.primitive + Offsets::Primitive::CFrame, frame.value, sizeof(frame.value)))
        return false;

    const visual::Vec3 zero{};
    if (Offsets::Primitive::AssemblyLinearVelocity)
        memory::write(player.primitive + Offsets::Primitive::AssemblyLinearVelocity, zero);
    if (Offsets::Primitive::AssemblyAngularVelocity)
        memory::write(player.primitive + Offsets::Primitive::AssemblyAngularVelocity, zero);
    return true;
}

} // namespace

void use(State* state) {
    bound = state;
}

State* active() {
    return bound;
}

void poll(State& state) {
    std::lock_guard<std::mutex> guard(state.lock);
    if (!state.block || !state.handle)
        return;

    uintptr_t value = 0;
    if (!memory::read(state.handle, state.slot, &value, sizeof(value)) || value != state.block) {
        // Slot no longer points at our stub (descriptor rebuilt): drop the
        // record; the next call installs a fresh gate.
        state.block = 0;
        state.slot = 0;
        state.original = 0;
        state.candidate = -1;
        state.cave = false;
    }
}

void clear(State& state) {
    std::lock_guard<std::mutex> guard(state.lock);
    forget(state, true);
}

bool call(uintptr_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uintptr_t* ret, uint64_t a4) {
    State* state = bound;
    if (!state || !fn)
        return false;

    for (int attempt = 0; attempt < kCandidateCount * 2 + 2; ++attempt) {
        std::lock_guard<std::mutex> guard(state->lock);
        if (!ensureLocked(*state))
            return false;

        bool cold = false;
        if (invokeLocked(*state, fn, a0, a1, a2, a3, a4, 0, ret, cold))
            return true;
        if (!cold)
            return false;

        // The hooked slot never fired: blacklist it and try the next one.
        if (state->candidate >= 0 && state->candidate < kCandidateCount)
            state->cold |= (1ULL << state->candidate);
        forget(*state, false);
        if ((state->cold & kAllCold) == kAllCold)
            state->cold = 0;
    }

    return false;
}

bool method(uintptr_t object, const char* name, bool setter, Method& out) {
    if (!memory::valid(object) || !name || !*name)
        return false;

    const uintptr_t desc = reflection::property(object, name);
    if (!desc)
        return false;

    // The returned entry is the accessor vtable function: call it as
    // fn(accessor, ...) on the game thread (accessor = reflection::accessor).
    const uintptr_t fn = setter ? reflection::setter(desc) : reflection::getter(desc);
    if (!fn)
        return false;

    out.fn = fn;
    out.off = reflection::propertyOffset(desc);
    return true;
}

// Moves the character root through the CFrame property setter on the game
// thread (the mac build did the same through the DataModel task queue). The
// setter entry is called as setter(accessor, instance, CFrame*) - checked
// live on the 2026-12-31 client. A raw primitive write alone is overwritten
// by the physics step, so it is only the fallback.
static bool applyFrame(const localplayer::Data& player, const Frame& frame) {
    if (!memory::valid(player.primitive))
        return false;
    for (float value : frame.value) {
        if (!std::isfinite(value))
            return false;
    }

    bool moved = false;
    if (memory::valid(player.hrp)) {
        const uintptr_t desc = reflection::property(player.hrp, "CFrame");
        const uintptr_t acc = reflection::accessor(desc);
        const uintptr_t setter = reflection::setter(desc);
        if (acc && setter) {
            const uintptr_t value = memory::allocate(64);
            if (value) {
                uintptr_t rax = 0;
                const bool written = memory::write(value, frame.value, sizeof(frame.value)) &&
                    call(setter, acc, player.hrp, value, 0, &rax);
                // A timed-out call can still run on the game thread and read
                // this buffer, so only free it after a confirmed completion.
                if (written)
                    memory::deallocate(value, 64);
                moved = written;
            }
        }
    }

    if (!moved && !writeFrame(player, frame))
        return false;

    const visual::Vec3 zero{};
    if (Offsets::Primitive::AssemblyLinearVelocity)
        memory::write(player.primitive + Offsets::Primitive::AssemblyLinearVelocity, zero);
    if (Offsets::Primitive::AssemblyAngularVelocity)
        memory::write(player.primitive + Offsets::Primitive::AssemblyAngularVelocity, zero);
    return true;
}

bool hit(const localplayer::Data& player, float height, bool move, Frame& frame, const Frame* target) {
    if (!std::isfinite(height) || !memory::valid(player.player) || !memory::valid(player.primitive))
        return false;
    if (!Offsets::Player::Mouse || !Offsets::Primitive::CFrame)
        return false;

    const uintptr_t mouse = memory::read<uintptr_t>(player.player + Offsets::Player::Mouse);
    if (!memory::valid(mouse) || instance::className(mouse) != "PlayerMouse")
        return false;

    const uintptr_t desc = reflection::property(mouse, "Hit");
    const uintptr_t acc = reflection::accessor(desc);
    const uintptr_t getter = reflection::getter(desc);
    if (!acc || !getter)
        return false;

    float point[3]{};
    if (target) {
        for (int i = 0; i < 3; ++i)
            point[i] = target->value[i + 9];
    } else {
        // PlayerMouse.Hit: the accessor entry is called as
        // getter(accessor, out, instance) and writes the 12-float CFrame at
        // out+0 (live check 2026-12-31; no Variant header on this client).
        const uintptr_t out = memory::allocate(64);
        if (!out)
            return false;

        uint8_t zeros[64]{};
        if (!memory::write(out, zeros, sizeof(zeros))) {
            memory::deallocate(out, 64);
            return false;
        }

        uintptr_t rax = 0;
        const bool completed = call(getter, acc, out, mouse, 0, &rax);
        Frame result{};
        const bool ok = completed && memory::read(out, result.value, sizeof(result.value));
        // Free only after confirmed completion: a timed-out call can still run
        // on the game thread and write into this buffer.
        if (completed)
            memory::deallocate(out, 64);
        if (!ok)
            return false;

        point[0] = result.value[9];
        point[1] = result.value[10] + height;
        point[2] = result.value[11];
        if (point[0] == 0.0f && point[1] == height && point[2] == 0.0f)
            return false;
    }

    for (float value : point) {
        if (!std::isfinite(value))
            return false;
    }

    frame = {};
    if (move) {
        // Keep the current rotation from the primitive's CFrame and only
        // replace the position (frame values 9..11), like the mac setter path.
        Frame current{};
        if (!memory::read(player.primitive + Offsets::Primitive::CFrame, current.value, sizeof(current.value)))
            return false;
        for (float value : current.value) {
            if (!std::isfinite(value))
                return false;
        }
        current.value[9] = point[0];
        current.value[10] = point[1];
        current.value[11] = point[2];
        if (!applyFrame(player, current))
            return false;
        frame = current;
    } else {
        frame.value[9] = point[0];
        frame.value[10] = point[1];
        frame.value[11] = point[2];
    }

    return true;
}

bool moveTo(const localplayer::Data& player, const Frame& frame) {
    if (!applyFrame(player, frame))
        return false;
    if (auto* client = api::current())
        client->moved = true;
    return true;
}

// Windows has no verified LogService::Print path (offset unavailable in the
// Windows dump); callers treat false as "print unavailable".
bool print(int type, const std::string& text) {
    (void)type;
    (void)text;
    return false;
}

}
