// Win32 overlay window glue for the Tauri UI (port of rbx_window.m).
// Exports the same C ABI the Rust side declares; every export the mac file
// provides exists here so lib.rs can call one shared set of externs.
#include <windows.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

typedef void (*AltPress)(void);

static DWORD g_overlayPid;
static HWND g_overlay;
static HWND g_lastRoblox;
static HWND g_returnWindow;
static bool g_textInput;

// ---------------------------------------------------------------- processes

typedef struct {
    DWORD pid;
    bool roblox;
    DWORD stamp;
} PidCacheEntry;

static PidCacheEntry g_pidCache[8];

static bool isRobloxPid(DWORD pid) {
    if (!pid)
        return false;
    const DWORD now = GetTickCount();
    for (int i = 0; i < 8; ++i) {
        if (g_pidCache[i].pid == pid && now - g_pidCache[i].stamp < 2000) {
            g_pidCache[i].stamp = now;
            return g_pidCache[i].roblox;
        }
    }

    bool roblox = false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        wchar_t path[MAX_PATH];
        DWORD length = MAX_PATH;
        if (QueryFullProcessImageNameW(process, 0, path, &length)) {
            const wchar_t* base = path;
            for (const wchar_t* p = path; *p; ++p) {
                if (*p == L'\\' || *p == L'/')
                    base = p + 1;
            }
            roblox = _wcsicmp(base, L"RobloxPlayerBeta.exe") == 0;
        }
        CloseHandle(process);
    }

    static int slot = 0;
    g_pidCache[slot] = (PidCacheEntry){ pid, roblox, now };
    slot = (slot + 1) & 7;
    return roblox;
}

typedef struct {
    DWORD pid;
    HWND best;
    long score;
} WindowSearch;

static BOOL CALLBACK enumRobloxWindow(HWND hwnd, LPARAM param) {
    WindowSearch* search = (WindowSearch*)param;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (search->pid ? pid != search->pid : !isRobloxPid(pid))
        return TRUE;

    RECT client;
    if (!GetClientRect(hwnd, &client))
        return TRUE;
    const long area = (client.right - client.left) * (client.bottom - client.top);
    if (area <= 0)
        return TRUE;

    // Prefer the game viewport class (WINDOWSCLIENT) over Roblox helper windows.
    wchar_t name[64] = {0};
    GetClassNameW(hwnd, name, 64);
    long score = area;
    if (wcscmp(name, L"WINDOWSCLIENT") != 0)
        score /= 2;

    if (score > search->score) {
        search->score = score;
        search->best = hwnd;
    }
    return TRUE;
}

static HWND robloxForPid(DWORD pid) {
    WindowSearch search = { pid, NULL, 0 };
    EnumWindows(enumRobloxWindow, (LPARAM)&search);
    return search.best;
}

static HWND findRobloxWindow(void) {
    HWND target = NULL;

    HWND foreground = GetForegroundWindow();
    DWORD foregroundPid = 0;
    if (foreground)
        GetWindowThreadProcessId(foreground, &foregroundPid);
    if (isRobloxPid(foregroundPid))
        target = robloxForPid(foregroundPid);

    if (!target && g_lastRoblox && IsWindow(g_lastRoblox) && IsWindowVisible(g_lastRoblox)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(g_lastRoblox, &pid);
        if (isRobloxPid(pid))
            target = g_lastRoblox;
    }

    if (!target) {
        WindowSearch search = { 0, NULL, 0 };
        EnumWindows(enumRobloxWindow, (LPARAM)&search);
        target = search.best;
    }

    if (target)
        g_lastRoblox = target;
    return target;
}

// ------------------------------------------------------------- window meter

double rbxRefreshRate(void) {
    DEVMODEW mode;
    memset(&mode, 0, sizeof(mode));
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
        return (double)mode.dmDisplayFrequency;
    return 60.0;
}

// The overlay follows the Roblox *client* area (the game viewport). Coordinates
// are physical screen pixels; the Rust side places the window with
// PhysicalPosition / PhysicalSize.
bool rbxContentRect(double* out, uint32_t* id, bool* needsOrder, bool* below, bool* focused) {
    if (!out || !id || !needsOrder || !below || !focused)
        return false;

    HWND roblox = findRobloxWindow();
    if (!roblox || IsIconic(roblox))
        return false;

    RECT client;
    if (!GetClientRect(roblox, &client))
        return false;
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width < 100 || height < 100)
        return false;

    POINT origin = { client.left, client.top };
    if (!ClientToScreen(roblox, &origin))
        return false;
    if (origin.x <= -30000 || origin.y <= -30000) // minimized windows report -32000
        return false;

    out[0] = origin.x;
    out[1] = origin.y;
    out[2] = width;
    out[3] = height;

    DWORD robloxPid = 0;
    GetWindowThreadProcessId(roblox, &robloxPid);
    *id = (uint32_t)(uintptr_t)roblox;
    *below = false;

    HWND foreground = GetForegroundWindow();
    DWORD foregroundPid = 0;
    if (foreground)
        GetWindowThreadProcessId(foreground, &foregroundPid);
    *focused = foregroundPid == robloxPid || foregroundPid == g_overlayPid;
    *needsOrder = true;
    return true;
}

// Place the overlay so its *client* area matches the Roblox client rect.
// Tauri's set_size goes through tao's set_inner_size, which adds the hidden
// undecorated-shadow margins (8 px left/right, 1/8 px top/bottom): the window
// lands 8 px too far right and 16x9 px too large, so the UI never reaches the
// left edge of the screen. SetWindowPos takes the full window rect, so add the
// current client-to-window margins here instead.
bool placeOverlay(void* window, double x, double y, double width, double height) {
    HWND hwnd = (HWND)window;
    if (!hwnd || !IsWindow(hwnd))
        return false;

    RECT wr = {0}, cr = {0};
    POINT origin = {0, 0};
    if (!GetWindowRect(hwnd, &wr) || !GetClientRect(hwnd, &cr) || !ClientToScreen(hwnd, &origin))
        return false;

    const int clientW = cr.right - cr.left;
    const int clientH = cr.bottom - cr.top;
    const int left = origin.x - wr.left;
    const int top = origin.y - wr.top;
    const int right = (wr.right - wr.left) - clientW - left;
    const int bottom = (wr.bottom - wr.top) - clientH - top;
    const int winW = (int)lround(width) + left + right;
    const int winH = (int)lround(height) + top + bottom;
    if (winW <= 0 || winH <= 0)
        return false;

    return SetWindowPos(hwnd, NULL, (int)lround(x) - left, (int)lround(y) - top, winW, winH,
        SWP_NOZORDER | SWP_NOACTIVATE) != 0;
}

void orderWindow(void* window, uint32_t id, bool below, bool focused) {
    (void)id;
    (void)below;
    HWND hwnd = (HWND)window;
    if (!hwnd || !IsWindow(hwnd) || g_textInput)
        return;

    // TOPMOST keeps the overlay above Roblox without taking activation.
    SetWindowPos(hwnd, focused ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void orderOut(void* window) {
    HWND hwnd = (HWND)window;
    if (!hwnd || !IsWindow(hwnd))
        return;

    if (g_textInput) {
        g_textInput = false;
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE);
    }
    ShowWindow(hwnd, SW_HIDE);
}

void makeOverlay(void* window) {
    HWND hwnd = (HWND)window;
    if (!hwnd || !IsWindow(hwnd))
        return;

    g_overlay = hwnd;
    g_overlayPid = GetCurrentProcessId();

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    ex = (ex & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    // A layered window without attributes is treated as fully transparent by
    // hit testing, so clicks would pass through even with WS_EX_TRANSPARENT
    // cleared. LWA_ALPHA with 255 keeps the layered surface hit-testable (the
    // WebView2 alpha background still lets Roblox show through) and the
    // window stays layered for its whole life, so no white flash.
    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// Text fields (and the keybind picker) need real keyboard focus. WS_EX_NOACTIVATE
// is dropped only while a text field is active, then the previous foreground
// window (Roblox) is put back so the backend sees Roblox as focused again.
void setTextInput(void* window, bool active) {
    HWND hwnd = (HWND)window;
    if (!hwnd || !IsWindow(hwnd))
        return;
    if (g_textInput == active)
        return;
    g_textInput = active;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (active) {
        HWND foreground = GetForegroundWindow();
        if (foreground && foreground != hwnd)
            g_returnWindow = foreground;
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_NOACTIVATE);

        // The click that focused the field was handled by the WebView2
        // process, so this process does not own the foreground and a plain
        // SetForegroundWindow is refused by the Windows foreground lock.
        // Attach to the foreground thread's input queue while activating.
        DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, NULL) : 0;
        DWORD thisThread = GetCurrentThreadId();
        bool attached = foregroundThread && foregroundThread != thisThread &&
            AttachThreadInput(thisThread, foregroundThread, TRUE);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        if (attached)
            AttachThreadInput(thisThread, foregroundThread, FALSE);
        // Do not SetFocus(hwnd) on the top-level window: that takes focus away
        // from the WebView2 child for a moment (the DOM input blurs and the
        // bind picker cancels). Activation sends WM_SETFOCUS to the window and
        // wry's subclass moves focus into the webview itself.
        return;
    }

    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE);
    if (GetForegroundWindow() == hwnd) {
        HWND back = g_returnWindow;
        if (!back || !IsWindow(back))
            back = findRobloxWindow();
        if (back)
            SetForegroundWindow(back);
    }
    g_returnWindow = NULL;
}

// Window-relative cursor position in logical (CSS) pixels, matching the webview.
bool mouseLocation(void* window, double* x, double* y) {
    HWND hwnd = (HWND)window;
    if (!hwnd || !IsWindow(hwnd) || !x || !y)
        return false;

    POINT point;
    if (!GetCursorPos(&point) || !ScreenToClient(hwnd, &point))
        return false;

    UINT dpi = 96;
    const UINT windowDpi = GetDpiForWindow(hwnd);
    if (windowDpi >= 48 && windowDpi <= 480)
        dpi = windowDpi;

    *x = point.x * 96.0 / dpi;
    *y = point.y * 96.0 / dpi;
    return true;
}

// Click-through toggle for the Tauri overlay window: enabled means the
// overlay accepts the mouse (cursor is over a UI hit rect or a drag is
// captured); disabled makes the window pass mouse input through to Roblox.
// WS_EX_LAYERED stays set for the whole life of the window: removing it makes
// the DWM blur / transparent WebView2 surface fall back to the white default
// background, which is the full-window white flash. Only WS_EX_TRANSPARENT
// is toggled; with WS_EX_TRANSPARENT set the layered window (and the WebView2
// child) is skipped by hit testing, so mouse input passes through to Roblox.
void setMouseEvents(void* window, bool enabled) {
    HWND hwnd = (HWND)window;
    if (!hwnd || !IsWindow(hwnd))
        return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    LONG_PTR next = enabled ? (ex & ~WS_EX_TRANSPARENT) : (ex | WS_EX_LAYERED | WS_EX_TRANSPARENT);
    if (next == ex)
        return;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// The webview sets its own cursor through CSS.
void setPointerCursor(int cursor) {
    (void)cursor;
}

// ---------------------------------------------------------------- modifiers

static AltPress g_altCallback;

static DWORD WINAPI altWatchThread(LPVOID param) {
    (void)param;
    bool wasDown = false;
    for (;;) {
        const bool down = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
        if (down && !wasDown && g_altCallback)
            g_altCallback();
        wasDown = down;
        Sleep(15);
    }
    return 0;
}

void startAltTap(AltPress callback) {
    g_altCallback = callback;
    HANDLE thread = CreateThread(NULL, 0, altWatchThread, NULL, 0, NULL);
    if (thread)
        CloseHandle(thread);
}

int mouseButtons(void) {
    int mask = 0;
    if (GetAsyncKeyState(VK_LBUTTON) & 0x8000)
        mask |= 1;
    if (GetAsyncKeyState(VK_RBUTTON) & 0x8000)
        mask |= 2;
    if (GetAsyncKeyState(VK_MBUTTON) & 0x8000)
        mask |= 4;
    return mask;
}

bool shiftHeld(void) {
    return (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
}

// "command" in the UI is the mac Command key; on Windows it is Ctrl.
bool commandHeld(void) {
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
}

// Windows has no accessibility / input-monitoring grants to request.
int requestPermissions(void) {
    return 7;
}

int checkPermissions(void) {
    return 3;
}
