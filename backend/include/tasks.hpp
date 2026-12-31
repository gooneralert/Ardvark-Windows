#pragma once

#include "roblox.hpp"
#include <cstdint>
#include <mutex>
#include <string>

// Windows game-thread calls. The mac build injected code into the DataModel
// task queue; on Windows a hot bound-function slot is wrapped by a small stub
// (see src/memory/tasks/win.cpp) and engine functions are invoked through it
// from the game thread.
namespace tasks {

struct Method {
    uintptr_t fn = 0;  // accessor entry (accessor vtable slot), see win.cpp
    uintptr_t off = 0;
};

struct Frame {
    float value[12]{};
};

// Per-client call gate state (owned by api::Client).
struct State {
    HANDLE handle = nullptr;   // duplicated process handle owned by the gate
    pid_t pid = 0;             // process the handle belongs to
    uintptr_t statePage = 0;   // remote RW page: command area + counters
    uintptr_t block = 0;       // remote stub currently installed in the slot
    uintptr_t slot = 0;        // hooked bound-function slot
    uintptr_t original = 0;    // function pointer the slot held before
    int candidate = -1;        // candidate index currently installed
    uint64_t cold = 0;         // bitmask of candidates that never fired
    bool cave = false;         // stub lives in a DLL code cave (not VirtualAllocEx)
    uint64_t epoch = 0;
    std::mutex lock;           // serializes gate commands

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
};

void use(State* state); // thread-local, set by api::bind()
State* active();
void poll(State& state);
void clear(State& state);

bool call(uintptr_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uintptr_t* ret, uint64_t a4 = 0);
bool method(uintptr_t object, const char* name, bool setter, Method& out);
bool hit(const localplayer::Data& player, float height, bool move, Frame& frame, const Frame* target = nullptr);
bool moveTo(const localplayer::Data& player, const Frame& frame);
bool print(int type, const std::string& text);

}
