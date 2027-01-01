#include "dm.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

// Win32 input layer (replaces other/input.mm). Key and mouse codes are Windows
// virtual-key codes (VK_*); the config binding strings are parsed into the
// same code space.

namespace input {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxCode = 256;

std::mutex pollLock;
std::array<bool, kMaxCode> wasDown{};
std::array<std::atomic<pid_t>, kMaxCode> presses{};

long long traceNow() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count() % 1000000000LL;
}

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

bool rawDown(int code) {
    if (code < 0 || code >= kMaxCode)
        return false;
    return (GetAsyncKeyState(code) & 0x8000) != 0;
}

// Single-button helper uses the mac numbering (0 left, 1 right, 2 middle).
int buttonToVk(int code) {
    switch (code) {
    case 0: return VK_LBUTTON;
    case 1: return VK_RBUTTON;
    case 2: return VK_MBUTTON;
    case 3: return VK_XBUTTON1;
    case 4: return VK_XBUTTON2;
    default: return code;
    }
}

struct WindowPick {
    DWORD pid = 0;
    HWND hwnd = nullptr;
    int area = 0;
};

BOOL CALLBACK pickWindow(HWND hwnd, LPARAM param) {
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

HWND gameWindow() {
    pid_t pid = memory::processId();
    if (pid <= 0)
        return nullptr;
    WindowPick pick{static_cast<DWORD>(pid), nullptr, 0};
    EnumWindows(pickWindow, reinterpret_cast<LPARAM>(&pick));
    return pick.hwnd;
}

bool sendInputs(INPUT* inputs, size_t count) {
    if (!count)
        return false;
    return SendInput(static_cast<UINT>(count), inputs, sizeof(INPUT)) == count;
}

bool sendKey(int vk, bool down) {
    if (vk < 0 || vk >= kMaxCode)
        return false;
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = static_cast<WORD>(vk);
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
    in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    switch (vk) {
    case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN:
    case VK_PRIOR: case VK_NEXT: case VK_END: case VK_HOME:
    case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK:
    case VK_RCONTROL: case VK_RMENU: case VK_LWIN: case VK_RWIN: case VK_APPS:
        in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        break;
    default:
        break;
    }
    return sendInputs(&in, 1);
}

bool sendMouseButton(int vk, bool down) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    switch (vk) {
    case VK_LBUTTON: in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
    case VK_RBUTTON: in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
    case VK_MBUTTON: in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
    case VK_XBUTTON1:
        in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        in.mi.mouseData = XBUTTON1;
        break;
    case VK_XBUTTON2:
        in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        in.mi.mouseData = XBUTTON2;
        break;
    default:
        return false;
    }
    return sendInputs(&in, 1);
}

bool sendMouseDelta(int dx, int dy) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    return sendInputs(&in, 1);
}

// Foreground window belongs to the bound Roblox client.
bool front() {
    pid_t pid = memory::processId();
    if (pid <= 0)
        return false;
    HWND fg = GetForegroundWindow();
    if (!fg)
        return false;
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    return static_cast<pid_t>(fgPid) == pid;
}

bool computeFocused() {
    auto* client = api::current();
    if (!client)
        return front();
    if (!front())
        return false;
    bool menu = false;
    bool textbox = false;
    return localplayer::menuIsOpened(menu) && !menu &&
        localplayer::textboxIsFocused(textbox) && !textbox;
}

struct TraceEvent {
    int kind = 0;
    int posted = 0;
    long long t = 0;
    long long a = 0;
    long long b = 0;
    long long c = 0;
    long long d = 0;
    long long e = 0;
    float f[12]{};
    bool flag = false;
};

std::mutex traceLock;
std::array<TraceEvent, 2048> traceRing{};
size_t traceNext = 0;
size_t traceTotal = 0;
uint64_t cLoopHeld = 0, cPickFail = 0, cStateFail = 0, cAimCalls = 0;
uint64_t cEvents = 0, cCalClean = 0, cCalSkip = 0, cFailFocus = 0, cFailCam = 0;
uint64_t cPickOk = 0;
uint64_t cWorkerBuilds = 0;
long long tWorkerLast = 0;
uint64_t signalSeq = 0;
std::mutex signalLock;
std::condition_variable signalCv;
float tLastQYaw = 0.0f, tLastQPitch = 0.0f;
bool tLastClean = false;

float wrapAngle(float value) {
    constexpr float pi = 3.14159265358979323846f;
    while (value > pi)
        value -= 2.0f * pi;
    while (value < -pi)
        value += 2.0f * pi;
    return value;
}

struct AimState {
    float k = 0.0030f;                          // radians of camera turn per mouse count (yaw and pitch match in Roblox)
    float hwX = 0.0f;
    float hwY = 0.0f;
    float prevYaw = 0.0f;
    float prevPitch = 0.0f;
    float lastDYaw = 0.0f;
    float lastDPitch = 0.0f;
    float residualX = 0.0f;
    float residualY = 0.0f;
    bool awaiting = false;
    float sentX = 0.0f;
    float sentY = 0.0f;
    float sendYaw = 0.0f;
    float sendPitch = 0.0f;
    Clock::time_point sentAt{};
    bool havePrev = false;
    Clock::time_point lastCall{};
    Clock::time_point gainLast{};
};

bool sendAimStep(AimState& st, float errorYaw, float errorPitch, float smoothness) {
    float gain = aimstep::gain(smoothness, st.gainLast, nullptr, false);
    int64_t stepX = 0;
    int64_t stepY = 0;
    bool deadzone = std::hypot(errorYaw, errorPitch) < 0.0006f;
    if (deadzone) {
        st.residualX = st.residualY = 0.0f;
    } else {
        float wantX = -errorYaw * gain / st.k;
        float wantY = -errorPitch * gain / st.k;
        float length = std::hypot(wantX, wantY);
        if (!std::isfinite(length))
            return false;
        // Keep one step small. A wrong scale or a late game frame can then
        // never turn the camera far past the target in a single step.
        const float limit = 120.0f;
        if (length > limit) {
            wantX *= limit / length;
            wantY *= limit / length;
        }

        st.residualX += wantX;
        st.residualY += wantY;
        stepX = static_cast<int64_t>(std::llround(st.residualX));
        stepY = static_cast<int64_t>(std::llround(st.residualY));
        st.residualX -= static_cast<float>(stepX);
        st.residualY -= static_cast<float>(stepY);
    }

    bool posted = stepX != 0 || stepY != 0;

    {
        std::lock_guard hold(traceLock);
        ++cAimCalls;
        if (posted)
            ++cEvents;
        TraceEvent e;
        e.kind = 3;
        e.posted = posted ? 1 : 0;
        e.t = traceNow();
        e.a = stepX;
        e.b = stepY;
        e.c = static_cast<long long>(st.hwX);
        e.d = static_cast<long long>(st.hwY);
        e.f[0] = errorYaw;
        e.f[1] = errorPitch;
        e.f[2] = st.k;
        e.f[3] = st.k;
        e.f[4] = gain;
        e.f[5] = tLastQYaw;
        e.f[6] = tLastQPitch;
        e.f[7] = st.lastDYaw;
        e.f[8] = st.lastDPitch;
        e.flag = tLastClean;
        traceRing[traceNext] = e;
        traceNext = (traceNext + 1) % traceRing.size();
        ++traceTotal;
    }

    if (!posted)
        return true;
    if (!sendMouseDelta(static_cast<int>(stepX), static_cast<int>(stepY)))
        return false;
    st.awaiting = true;
    st.sentX = static_cast<float>(stepX);
    st.sentY = static_cast<float>(stepY);
    st.sendYaw = st.prevYaw;
    st.sendPitch = st.prevPitch;
    st.hwX = st.hwY = 0.0f;
    st.sentAt = Clock::now();
    return true;
}

} // namespace

void traceLoop(bool focused, bool held, bool mouse) {
    std::lock_guard hold(traceLock);
    ++cLoopHeld;
    TraceEvent e;
    e.kind = 1;
    e.t = traceNow();
    e.a = focused ? 1 : 0;
    e.b = mouse ? 1 : 0;
    e.flag = held;
    traceRing[traceNext] = e;
    traceNext = (traceNext + 1) % traceRing.size();
    ++traceTotal;
}

void tracePick(bool ok, int stage, uintptr_t target) {
    std::lock_guard hold(traceLock);
    if (stage == 0 && !ok)
        ++cStateFail;
    else if (stage == 1 && !ok)
        ++cPickFail;
    else if (stage == 2 && ok)
        ++cPickOk;
    TraceEvent e;
    e.kind = 2;
    e.t = traceNow();
    e.a = ok ? 1 : 0;
    e.b = stage;
    e.c = static_cast<long long>(target);
    traceRing[traceNext] = e;
    traceNext = (traceNext + 1) % traceRing.size();
    ++traceTotal;
}

uint64_t sequence() {
    std::lock_guard hold(signalLock);
    return signalSeq;
}

void wait(uint64_t seen, int ms) {
    std::unique_lock hold(signalLock);
    signalCv.wait_for(hold, std::chrono::milliseconds(ms), [&] { return signalSeq != seen; });
}

void traceWorker() {
    std::lock_guard hold(traceLock);
    ++cWorkerBuilds;
    tWorkerLast = traceNow();
}

std::string traceJson() {
    std::lock_guard hold(traceLock);
    std::string out;
    char buf[512];
    std::snprintf(buf, sizeof(buf),
        "{\"counters\":{\"loopHeld\":%llu,\"pickOk\":%llu,\"pickFail\":%llu,\"stateFail\":%llu,"
        "\"aimCalls\":%llu,\"events\":%llu,\"calClean\":%llu,\"calSkip\":%llu,\"failFocus\":%llu,\"failCam\":%llu,"
        "\"workerBuilds\":%llu,\"workerAgeMs\":%lld},"
        "\"events\":[",
        (unsigned long long)cLoopHeld, (unsigned long long)cPickOk, (unsigned long long)cPickFail,
        (unsigned long long)cStateFail, (unsigned long long)cAimCalls, (unsigned long long)cEvents,
        (unsigned long long)cCalClean, (unsigned long long)cCalSkip, (unsigned long long)cFailFocus,
        (unsigned long long)cFailCam, (unsigned long long)cWorkerBuilds,
        tWorkerLast ? traceNow() - tWorkerLast : -1LL);
    out += buf;
    size_t count = std::min(traceTotal, traceRing.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& e = traceRing[(traceNext + traceRing.size() - count + i) % traceRing.size()];
        if (e.kind == 1) {
            std::snprintf(buf, sizeof(buf), "%s{\"k\":1,\"t\":%lld,\"foc\":%lld,\"mouse\":%lld,\"held\":%d}",
                i ? "," : "", e.t, e.a, e.b, e.flag ? 1 : 0);
        } else if (e.kind == 2) {
            std::snprintf(buf, sizeof(buf), "%s{\"k\":2,\"t\":%lld,\"ok\":%lld,\"stage\":%lld,\"tgt\":%lld}",
                i ? "," : "", e.t, e.a, e.b, e.c);
        } else {
            std::snprintf(buf, sizeof(buf),
                "%s{\"k\":3,\"t\":%lld,\"post\":%d,\"sx\":%lld,\"sy\":%lld,\"hwX\":%lld,\"hwY\":%lld,"
                "\"ey\":%.5f,\"ep\":%.5f,\"ky\":%.6f,\"kp\":%.6f,\"g\":%.4f,\"qy\":%.3f,\"qp\":%.3f,"
                "\"cy\":%.5f,\"cp\":%.5f,\"clean\":%d}",
                i ? "," : "", e.t, e.posted, e.a, e.b, e.c, e.d,
                e.f[0], e.f[1], e.f[2], e.f[3], e.f[4], e.f[5], e.f[6], e.f[7], e.f[8], e.flag ? 1 : 0);
        }
        out += buf;
    }
    out += "]}";
    return out;
}

bool key(int code) {
    if (code < 0 || code >= kMaxCode)
        return false;
    return rawDown(code);
}

bool key(const std::vector<int>& codes) {
    if (codes.empty())
        return false;
    for (int code : codes) {
        if (!held(code))
            return false;
    }
    return true;
}

bool tap(int code) {
    if (!front() || code < 0 || code >= kMaxCode)
        return false;
    if (!sendKey(code, true))
        return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    sendKey(code, false);
    return true;
}

bool button(int code) {
    return rawDown(buttonToVk(code));
}

bool button(const std::vector<int>& codes) {
    return key(codes);
}

bool held(int code) {
    if (code < 0 || code >= kMaxCode)
        return false;
    return rawDown(code);
}

bool position(const visual::State& state, visual::Vec2& point) {
    if (state.width <= 0 || state.height <= 0)
        return false;
    HWND game = gameWindow();
    if (!game)
        return false;

    RECT rc{};
    POINT origin{0, 0};
    if (!GetClientRect(game, &rc) || !ClientToScreen(game, &origin))
        return false;
    float width = static_cast<float>(rc.right - rc.left);
    float height = static_cast<float>(rc.bottom - rc.top);
    if (width <= 0 || height <= 0)
        return false;

    POINT mouse{};
    if (!GetCursorPos(&mouse))
        return false;
    float scaleX = state.width / width;
    float scaleY = state.height / height;
    point.x = (mouse.x - origin.x) * scaleX;
    point.y = (mouse.y - origin.y) * scaleY;

    return point.x >= 0 && point.x <= state.width && point.y >= 0 && point.y <= state.height;
}

bool moveTo(float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y))
        return false;

    visual::State state{};
    if (!visual::state(memory::base(), state) || state.width <= 0 || state.height <= 0)
        return false;

    HWND game = gameWindow();
    if (!game)
        return false;
    RECT rc{};
    POINT origin{0, 0};
    if (!GetClientRect(game, &rc) || !ClientToScreen(game, &origin))
        return false;
    float boundsW = static_cast<float>(rc.right - rc.left);
    float boundsH = static_cast<float>(rc.bottom - rc.top);
    if (boundsW <= 0 || boundsH <= 0)
        return false;

    x = std::clamp(x, 0.0f, state.width);
    y = std::clamp(y, 0.0f, state.height);
    double screenX = origin.x + x * (boundsW / state.width);
    double screenY = origin.y + y * (boundsH / state.height);

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 1 || vh <= 1)
        return false;

    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = static_cast<LONG>(std::lround((screenX - vx) * 65535.0 / (vw - 1)));
    in.mi.dy = static_cast<LONG>(std::lround((screenY - vy) * 65535.0 / (vh - 1)));
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    return sendInputs(&in, 1);
}

bool leftDown() {
    return sendMouseButton(VK_LBUTTON, true);
}

bool leftUp() {
    return sendMouseButton(VK_LBUTTON, false);
}

bool leftClick(int ms) {
    if (!leftDown())
        return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(ms, 0, 1000)));
    leftUp();
    return true;
}

bool rightClick(int ms) {
    if (!sendMouseButton(VK_RBUTTON, true))
        return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(ms, 0, 1000)));
    sendMouseButton(VK_RBUTTON, false);
    return true;
}

bool down(int code) {
    if (!front() || code < 0 || code >= kMaxCode)
        return false;
    return sendKey(code, true);
}

bool up(int code) {
    if (!front() || code < 0 || code >= kMaxCode)
        return false;
    return sendKey(code, false);
}

bool typing() {
    bool box = false;
    return localplayer::textboxIsFocused(box) && box;
}

// Smooth mouse aim in camera-angle space (port of the mac aac1287 fix).
//
// We compute the remaining yaw/pitch angle, turn a small fraction of it into
// mouse counts, and learn the radians-per-count scale from the camera. One
// step is kept in flight at a time: the next step is sent only after the
// camera shows the last one, and the scale is updated only from that matched
// response. A late frame or a dropped event then never shrinks the scale and
// makes the next step overshoot. Windows sends relative mouse counts through
// SendInput and has no raw-mouse tap, so the hwX/hwY hand-movement correction
// stays zero here.
bool aim(uintptr_t cam, const visual::Vec3& point, float smoothness) {
    static thread_local AimState st;

    auto resetTracking = [&]() {
        st.hwX = st.hwY = 0.0f;
        st.residualX = st.residualY = 0.0f;
        st.awaiting = false;
        st.sentX = st.sentY = 0.0f;
        st.havePrev = false;
    };

    if (!focused() || !memory::valid(cam)) {
        resetTracking();
        { std::lock_guard hold(traceLock); ++cFailFocus; }
        return false;
    }

    float frame[12];
    if (!memory::read(cam + Offsets::Camera::CFrame, frame, sizeof(frame))) {
        resetTracking();
        { std::lock_guard hold(traceLock); ++cFailCam; }
        return false;
    }
    for (float value : frame) {
        if (!std::isfinite(value)) {
            resetTracking();
            { std::lock_guard hold(traceLock); ++cFailCam; }
            return false;
        }
    }

    visual::Vec3 pos{frame[9], frame[10], frame[11]};
    visual::Vec3 forward{-frame[2], -frame[5], -frame[8]};
    float flen = std::sqrt(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
    visual::Vec3 to{point.x - pos.x, point.y - pos.y, point.z - pos.z};
    float tlen = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
    if (!(flen > 1e-6f) || !(tlen > 1e-6f) || !std::isfinite(flen) || !std::isfinite(tlen)) {
        resetTracking();
        return false;
    }
    forward.x /= flen; forward.y /= flen; forward.z /= flen;
    to.x /= tlen; to.y /= tlen; to.z /= tlen;

    float yaw = std::atan2(-forward.x, -forward.z);
    float pitch = std::asin(std::clamp(forward.y, -1.0f, 1.0f));
    float targetYaw = std::atan2(-to.x, -to.z);
    float targetPitch = std::asin(std::clamp(to.y, -1.0f, 1.0f));
    float errorYaw = wrapAngle(targetYaw - yaw);
    float errorPitch = targetPitch - pitch;

    auto now = Clock::now();
    bool fresh = !st.havePrev || std::chrono::duration_cast<std::chrono::milliseconds>(now - st.lastCall).count() > 120;
    if (fresh) {
        resetTracking();
        st.prevYaw = yaw;
        st.prevPitch = pitch;
        st.lastDYaw = st.lastDPitch = 0.0f;
        st.havePrev = true;
        st.lastCall = now;
        // Discard mouse movement from before this aim press.
        return sendAimStep(st, errorYaw, errorPitch, smoothness);
    }

    st.lastCall = now;

    float dyaw = wrapAngle(yaw - st.prevYaw);
    float dpitch = pitch - st.prevPitch;
    st.lastDYaw = dyaw;
    st.lastDPitch = dpitch;
    st.prevYaw = yaw;
    st.prevPitch = pitch;

    // Mouse aim sends at 240 Hz but the game applies mouse events on display
    // frames. Wait for the camera to show the last step before sending the
    // next one; otherwise several steps stack up in one frame and the aim
    // overshoots, especially with no smoothing.
    if (st.awaiting) {
        float sinceYaw = wrapAngle(yaw - st.sendYaw);
        float sincePitch = pitch - st.sendPitch;
        float expectedYaw = -st.sentX * st.k;
        float expectedPitch = -st.sentY * st.k;
        float expected = std::hypot(expectedYaw, expectedPitch);
        bool resolved = false;
        bool clean = false;
        float appliedYaw = 0.0f;
        if (expected > 1e-6f) {
            // Remove the turn from hand movement so only our step is measured.
            appliedYaw = sinceYaw + st.hwX * st.k;
            float appliedPitch = sincePitch + st.hwY * st.k;
            float projection = (appliedYaw * expectedYaw + appliedPitch * expectedPitch) / expected;
            // Wait for most of the expected turn, so a camera that applies the
            // move over two frames does not open the gate after the first part.
            resolved = projection >= std::max(0.0005f, 0.75f * expected);
        }
        bool timedOut = now - st.sentAt > std::chrono::milliseconds(60);
        if (resolved || timedOut) {
            if (expected > 1e-6f) {
                clean = std::fabs(st.hwX) <= 1.0f && std::fabs(st.hwY) <= 1.0f;
                // Learn only from the yaw turn: a camera snap, recoil or a
                // missed event is ignored, and gun recoil only moves pitch.
                // A timeout still learns from a small but clear turn, so an
                // overestimated scale shrinks instead of stalling.
                bool clearYaw = std::fabs(appliedYaw) >= 0.0003f && appliedYaw * expectedYaw > 0.0f;
                if (clean && std::fabs(expectedYaw) >= 0.002f && clearYaw) {
                    float q = appliedYaw / expectedYaw;
                    if (std::isfinite(q) && q >= 0.03f && q <= 20.0f) {
                        float factor = 0.3f + 0.7f * std::clamp(q, 0.3f, 3.0f);
                        st.k = std::clamp(st.k * factor, 0.0002f, 0.02f);
                        tLastQYaw = q;
                        tLastQPitch = q;
                    }
                }
            }
            tLastClean = clean;
            { std::lock_guard hold(traceLock); if (clean) ++cCalClean; else ++cCalSkip; }
            st.awaiting = false;
            st.sentX = st.sentY = 0.0f;
            st.hwX = st.hwY = 0.0f;
        }
    }

    if (st.awaiting)
        return true;
    return sendAimStep(st, errorYaw, errorPitch, smoothness);
}

bool pressed(int code) {
    if (code < 0 || code >= kMaxCode)
        return false;

    auto* client = api::current();
    return client && client->keys[code].exchange(false);
}

pid_t take(int code) {
    if (code < 0 || code >= kMaxCode)
        return 0;

    bool down = rawDown(code);
    std::lock_guard hold(pollLock);
    if (down && !wasDown[code])
        presses[code].store(memory::processId(), std::memory_order_relaxed);
    wasDown[code] = down;
    return presses[code].exchange(0, std::memory_order_relaxed);
}

void update() {
    auto* client = api::current();
    if (!client)
        return;

    bool now = computeFocused();
    bool before = client->input.exchange(now, std::memory_order_relaxed);
    client->inputId = static_cast<uint64_t>(nowMs());
    if (before != now) {
        {
            std::lock_guard hold(signalLock);
            ++signalSeq;
        }
        signalCv.notify_all();
    }
}

bool focused() {
    auto* client = api::current();
    if (!client)
        return front();

    thread_local long long checkedAt = 0;
    long long now = nowMs();
    if (now - checkedAt >= 10) {
        update();
        checkedAt = now;
    }
    return client->input.load(std::memory_order_relaxed);
}

bool robloxFocused() {
    if (!front())
        return false;

    bool menu = false;
    if (!localplayer::menuIsOpened(menu))
        return true;
    return !menu;
}

bool flyFocused() {
    return focused();
}

}
