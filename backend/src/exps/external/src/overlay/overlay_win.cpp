#include "dm.hpp"
#include "overlay/draw.hpp"

#include <d3d11.h>
#include <dxgi.h>
#include <dwmapi.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

// Win32 overlay: one layered, click-through, topmost window per client that
// follows the Roblox client area and renders with D3D11 + ImGui. Replaces the
// Cocoa overlay in overlay.m.

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

extern "C" void updateFrames(uintptr_t base);
extern "C" bool useRbx(void* rbx);
extern "C" bool showOverlay(void);
extern "C" pid_t rbxPid(void);
extern "C" uintptr_t rbxBase(void);

namespace {

constexpr wchar_t kOverlayClass[] = L"ArdvarkOverlay";

std::atomic<int> g_overlayCount{0};
std::atomic<int> g_wheelDelta{0};

struct TexEntry {
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    int width = 0;
    int height = 0;
};

// Per overlay-thread state (each window has its own device and ImGui context).
thread_local ID3D11Device* tlDevice = nullptr;
thread_local ID3D11DeviceContext* tlContext = nullptr;
thread_local ImFont* tlRegular = nullptr;
thread_local ImFont* tlMedium = nullptr;
thread_local ImFont* tlEsp = nullptr;
thread_local std::unordered_map<int, TexEntry> tlTextures;

struct OverlayState {
    HWND hwnd = nullptr;
    int width = 0;
    int height = 0;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain* swap = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
};

LRESULT CALLBACK overlayProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam))
        return 1;
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

// Mouse wheel for radar zoom, read through raw input on a message-only
// window. A low-level mouse hook (WH_MOUSE_LL) would send every mouse move in
// the system through this process and add input delay.
LRESULT CALLBACK rawInputProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INPUT) {
        RAWINPUT input{};
        UINT size = sizeof(input);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1) &&
            input.header.dwType == RIM_TYPEMOUSE && (input.data.mouse.usButtonFlags & RI_MOUSE_WHEEL))
            g_wheelDelta.fetch_add(static_cast<short>(input.data.mouse.usButtonData), std::memory_order_relaxed);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void rawInputThread() {
    static const wchar_t className[] = L"ArdvarkRawInput";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = rawInputProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, className, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (hwnd) {
        RAWINPUTDEVICE device{};
        device.usUsagePage = 0x01; // generic desktop controls
        device.usUsage = 0x02;     // mouse
        device.dwFlags = RIDEV_INPUTSINK; // also while Roblox has focus
        device.hwndTarget = hwnd;
        RegisterRawInputDevices(&device, 1, sizeof(device));
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

bool registerClass(HINSTANCE instance) {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [&] {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_CLASSDC;
        wc.lpfnWndProc = overlayProc;
        wc.hInstance = instance;
        wc.lpszClassName = kOverlayClass;
        ok = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    });
    return ok;
}

struct WindowPick {
    DWORD pid = 0;
    HWND hwnd = nullptr;
    int area = 0;
};

BOOL CALLBACK pickGameWindow(HWND hwnd, LPARAM param) {
    auto* pick = reinterpret_cast<WindowPick*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != pick->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER))
        return TRUE;

    wchar_t cls[64]{};
    GetClassNameW(hwnd, cls, 64);
    if (_wcsicmp(cls, L"WINDOWSCLIENT") != 0 && _wcsicmp(cls, L"Roblox") != 0)
        return TRUE;

    RECT rc{};
    if (!GetClientRect(hwnd, &rc))
        return TRUE;
    int area = (rc.right - rc.left) * (rc.bottom - rc.top);
    if (area < 200 * 150 || area <= pick->area)
        return TRUE;

    pick->area = area;
    pick->hwnd = hwnd;
    return TRUE;
}

// Main Roblox window of a client process (largest visible WINDOWSCLIENT/Roblox
// top-level window), or null.
HWND gameWindow(pid_t pid) {
    if (pid <= 0)
        return nullptr;
    WindowPick pick{static_cast<DWORD>(pid), nullptr, 0};
    EnumWindows(pickGameWindow, reinterpret_cast<LPARAM>(&pick));
    return pick.hwnd;
}

bool fileExists(const std::string& path) {
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// RCDATA resource compiled into the exe by CMake (fonts.rc.in): 101 is
// Proxima Soft Bold, the Ardvark ESP name font.
const void* embeddedFont(int id, size_t& bytes) {
    bytes = 0;
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res)
        return nullptr;
    DWORD size = SizeofResource(module, res);
    HGLOBAL data = LoadResource(module, res);
    const void* ptr = data ? LockResource(data) : nullptr;
    if (!ptr || !size)
        return nullptr;
    bytes = size;
    return ptr;
}

std::string fontFile(const char* name) {
    std::string dirs[6];
    int count = 0;
#ifdef ARDVARK_FONTS
    if (ARDVARK_FONTS[0])
        dirs[count++] = std::string(ARDVARK_FONTS) + "/";
#endif
    char exe[MAX_PATH]{};
    if (GetModuleFileNameA(nullptr, exe, MAX_PATH)) {
        std::string path(exe);
        auto slash = path.find_last_of("\\/");
        if (slash != std::string::npos) {
            std::string dir = path.substr(0, slash + 1);
            dirs[count++] = dir + "fonts/";
            dirs[count++] = dir + "resources/fonts/";
            dirs[count++] = dir + "../frontend/src/assets/fonts/";
            dirs[count++] = dir + "../../frontend/src/assets/fonts/";
        }
    }
    for (int i = 0; i < count && i < 6; ++i) {
        std::string full = dirs[i] + name;
        if (fileExists(full))
            return full;
    }
    return {};
}

void releaseRtv(OverlayState& state) {
    if (state.rtv) {
        state.rtv->Release();
        state.rtv = nullptr;
    }
}

void createRtv(OverlayState& state) {
    ID3D11Texture2D* back = nullptr;
    if (state.swap && SUCCEEDED(state.swap->GetBuffer(0, IID_PPV_ARGS(&back)))) {
        state.device->CreateRenderTargetView(back, nullptr, &state.rtv);
        back->Release();
    }
}

bool initDevice(OverlayState& state) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = state.hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &state.swap, &state.device, nullptr, &state.context)))
        return false;
    createRtv(state);
    return state.rtv != nullptr;
}

void resizeDevice(OverlayState& state, int width, int height) {
    if (!state.swap || !state.context || width < 1 || height < 1)
        return;
    state.context->OMSetRenderTargets(0, nullptr, nullptr);
    releaseRtv(state);
    if (FAILED(state.swap->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0)))
        return;
    createRtv(state);
    state.width = width;
    state.height = height;
}

void shutdownDevice(OverlayState& state) {
    releaseRtv(state);
    if (state.swap) {
        state.swap->Release();
        state.swap = nullptr;
    }
    if (state.context) {
        state.context->Release();
        state.context = nullptr;
    }
    if (state.device) {
        state.device->Release();
        state.device = nullptr;
    }
}

void overlayThread(void* rbx, int index) {
    (void)index;
    timeBeginPeriod(1);

    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registerClass(instance)) {
        timeEndPeriod(1);
        return;
    }

    static std::once_flag rawOnce;
    std::call_once(rawOnce, [] {
        std::thread(rawInputThread).detach();
    });

    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        kOverlayClass, L"Ardvark Overlay", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!hwnd) {
        timeEndPeriod(1);
        return;
    }
    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    OverlayState state;
    state.hwnd = hwnd;
    if (!initDevice(state)) {
        shutdownDevice(state);
        DestroyWindow(hwnd);
        timeEndPeriod(1);
        return;
    }

    tlDevice = state.device;
    tlContext = state.context;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImFont* regular = nullptr;
    ImFont* medium = nullptr;
    ImFont* esp = nullptr;
    {
        std::string reg = fontFile("Cera Pro Regular.otf");
        if (!reg.empty())
            regular = io.Fonts->AddFontFromFileTTF(reg.c_str(), 13.0f);
        std::string med = fontFile("Cera Pro Medium.otf");
        if (!med.empty())
            medium = io.Fonts->AddFontFromFileTTF(med.c_str(), 13.0f);
        size_t espBytes = 0;
        if (const void* espData = embeddedFont(101, espBytes)) {
            ImFontConfig cfg;
            cfg.FontDataOwnedByAtlas = false;
            cfg.OversampleH = 3;
            cfg.OversampleV = 2;
            cfg.RasterizerMultiply = 1.15f;
            esp = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(espData), static_cast<int>(espBytes), 13.0f, &cfg);
        }
        if (!regular && !medium && !esp)
            io.Fonts->AddFontDefault();
    }
    tlRegular = regular;
    tlMedium = medium;
    tlEsp = esp;

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(state.device, state.context);

    using Clock = std::chrono::steady_clock;
    const auto frameTime = std::chrono::microseconds(16667); // 60 Hz
    auto next = Clock::now();

    bool visible = false;
    bool lastLmb = false;
    ImVec2 lastMouse(0.0f, 0.0f);

    while (!api::stopping()) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        bool ready = useRbx(rbx);
        pid_t pid = rbxPid();
        HWND game = ready ? gameWindow(pid) : nullptr;
        bool foreground = game && GetForegroundWindow() == game;
        bool show = game && !IsIconic(game) && ready && foreground && showOverlay();

        if (!show) {
            if (visible) {
                ShowWindow(hwnd, SW_HIDE);
                visible = false;
            }
            if (lastLmb) {
                overlay::draw::radarUp();
                lastLmb = false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            next = Clock::now();
            continue;
        }

        RECT rc{};
        POINT origin{0, 0};
        if (!GetClientRect(game, &rc) || !ClientToScreen(game, &origin)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        int width = rc.right - rc.left;
        int height = rc.bottom - rc.top;
        if (width < 1 || height < 1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        if (GetWindow(hwnd, GW_OWNER) != game)
            SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(game));

        RECT current{};
        GetWindowRect(hwnd, &current);
        if (!visible || current.left != origin.x || current.top != origin.y ||
            current.right - current.left != width || current.bottom - current.top != height) {
            SetWindowPos(hwnd, HWND_TOPMOST, origin.x, origin.y, width, height, SWP_NOACTIVATE | (visible ? 0 : SWP_SHOWWINDOW));
        }
        if (!visible) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            visible = true;
        }
        if (width != state.width || height != state.height)
            resizeDevice(state, width, height);

        POINT cursor{};
        GetCursorPos(&cursor);
        POINT local = cursor;
        ScreenToClient(hwnd, &local);
        ImVec2 mouse(static_cast<float>(local.x), static_cast<float>(local.y));

        int wheel = g_wheelDelta.exchange(0, std::memory_order_relaxed);
        if (wheel != 0 && overlay::draw::radarContains(static_cast<float>(width), static_cast<float>(height), mouse))
            overlay::draw::radarScroll(static_cast<float>(wheel) / static_cast<float>(WHEEL_DELTA));

        bool lmb = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (lmb && !lastLmb) {
            lastMouse = mouse;
            overlay::draw::radarDown(static_cast<float>(width), static_cast<float>(height), mouse);
        } else if (lmb && lastLmb) {
            overlay::draw::radarDragged(ImVec2(mouse.x - lastMouse.x, mouse.y - lastMouse.y));
            lastMouse = mouse;
        } else if (!lmb && lastLmb) {
            overlay::draw::radarUp();
        }
        lastLmb = lmb;

        updateFrames(rbxBase());

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ImDrawList* list = ImGui::GetForegroundDrawList();
        float fw = static_cast<float>(width);
        float fh = static_cast<float>(height);
        overlay::draw::pftracers(list, fw, fh);
        overlay::draw::frames(list, fw, fh, mouse);
        overlay::draw::fov(list, fw, fh, mouse);
        overlay::draw::silent(list, fw, fh, mouse);
        overlay::draw::radar(list, fw, fh);
        ImGui::Render();

        const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        state.context->OMSetRenderTargets(1, &state.rtv, nullptr);
        state.context->ClearRenderTargetView(state.rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        state.swap->Present(0, 0);

        next += frameTime;
        if (next < Clock::now())
            next = Clock::now();
        else
            std::this_thread::sleep_until(next);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    tlRegular = nullptr;
    tlMedium = nullptr;
    tlEsp = nullptr;
    for (auto& [slot, entry] : tlTextures) {
        if (entry.srv)
            entry.srv->Release();
        if (entry.texture)
            entry.texture->Release();
    }
    tlTextures.clear();
    tlDevice = nullptr;
    tlContext = nullptr;

    shutdownDevice(state);
    DestroyWindow(hwnd);
    timeEndPeriod(1);
}

}

namespace overlay::draw {

ImFont* fontRegular() {
    return tlRegular;
}

ImFont* fontMedium() {
    return tlMedium;
}

ImFont* fontEsp() {
    return tlEsp;
}

ImTextureID uploadTexture(int slot, int width, int height, const void* rgba) {
    if (!tlDevice || !tlContext || width <= 0 || height <= 0 || !rgba)
        return 0;

    TexEntry& entry = tlTextures[slot];
    if (!entry.texture || entry.width != width || entry.height != height) {
        if (entry.srv) {
            entry.srv->Release();
            entry.srv = nullptr;
        }
        if (entry.texture) {
            entry.texture->Release();
            entry.texture = nullptr;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(tlDevice->CreateTexture2D(&desc, nullptr, &entry.texture))) {
            entry = {};
            return 0;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = desc.Format;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        if (FAILED(tlDevice->CreateShaderResourceView(entry.texture, &view, &entry.srv))) {
            entry.texture->Release();
            entry = {};
            return 0;
        }
        entry.width = width;
        entry.height = height;
    }

    D3D11_BOX box{0, 0, 0, static_cast<UINT>(width), static_cast<UINT>(height), 1};
    tlContext->UpdateSubresource(entry.texture, 0, &box, rgba, static_cast<UINT>(width) * 4, 0);
    return reinterpret_cast<ImTextureID>(entry.srv);
}

}

// Entry used by overlay::run() in overlay.cpp. Returns at once; the window and
// its render loop live on their own thread until the backend stops.
extern "C" int start(void* rbx) {
    ++g_overlayCount;
    std::thread(overlayThread, rbx, g_overlayCount.load()).detach();
    return 0;
}
