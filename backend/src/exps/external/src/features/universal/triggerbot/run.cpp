#include "dm.hpp"
#include <windows.h>
#include <chrono>
#include <thread>

// Triggerbot loop (port of triggerbot/run.mm). Injected clicks use SendInput;
// `over()` checks that the topmost window under the cursor is the Roblox
// client window.

namespace triggerbot {

namespace {

HWND clientWindow() {
    struct Pick {
        DWORD pid = 0;
        HWND hwnd = nullptr;
        int area = 0;
    };
    Pick pick{static_cast<DWORD>(memory::processId()), nullptr, 0};
    if (!pick.pid)
        return nullptr;
    EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
        auto* p = reinterpret_cast<Pick*>(param);
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != p->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER))
            return TRUE;
        wchar_t cls[64]{};
        GetClassNameW(hwnd, cls, 64);
        if (_wcsicmp(cls, L"WINDOWSCLIENT") != 0 && _wcsicmp(cls, L"Roblox") != 0)
            return TRUE;
        RECT rc{};
        if (!GetClientRect(hwnd, &rc))
            return TRUE;
        int area = (rc.right - rc.left) * (rc.bottom - rc.top);
        if (area < 200 * 150 || area <= p->area)
            return TRUE;
        p->area = area;
        p->hwnd = hwnd;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&pick));
    return pick.hwnd;
}

// True when the cursor is over the Roblox client and no other top-level window
// covers it (the overlay is click-through).
bool over() {
    if (!memory::processId())
        return false;
    POINT point{};
    if (!GetCursorPos(&point))
        return false;
    HWND hit = WindowFromPoint(point);
    if (!hit)
        return false;
    HWND root = GetAncestor(hit, GA_ROOT);
    HWND game = clientWindow();
    return root && game && root == game;
}

bool clickDown() {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    return SendInput(1, &in, sizeof(in)) == 1;
}

bool clickUp() {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    return SendInput(1, &in, sizeof(in)) == 1;
}

}

int run(bool) {
    auto next = std::chrono::steady_clock::time_point{};
    auto reaction = std::chrono::steady_clock::time_point{};
    uintptr_t seen = 0;
    bool upPending = false;

    while (!api::stopping()) {
        bool menu = false;
        if (!api::ready() || !features::on(features::Name::Triggerbot)) {
            if (upPending) {
                clickUp();
                upPending = false;
            }
            seen = 0;
            next = {};
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }

        if (!localplayer::menuIsOpened(menu) || menu) {
            if (upPending) {
                clickUp();
                upPending = false;
            }
            seen = 0;
            next = {};
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        auto now = std::chrono::steady_clock::now();
        if (upPending) {
            if (now < next && input::focused()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            clickUp();
            upPending = false;
            next = std::chrono::steady_clock::now() + std::chrono::milliseconds(delay());
            continue;
        }

        if (!input::focused()) {
            seen = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        bool silent = features::on(features::Name::Aimbot) && aimbot::silent();
        auto player = silent ? api::current()->silentTarget.load() : target(memory::base());
        if (!player) {
            seen = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (player != seen) {
            seen = player;
            next = {};
            reaction = std::chrono::steady_clock::now() + std::chrono::milliseconds(reactionTime());
        }
        if (now < next) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (std::chrono::steady_clock::now() < reaction) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        if (!over()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        if (input::focused() && clickDown()) {
            upPending = true;
            next = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    if (upPending)
        clickUp();
    return 0;
}

}
