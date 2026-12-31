#include "dm.hpp"
#include "fisch.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <thread>
#include <vector>

// Auto fish state machine: cast, shake, breaks and random adjust. Reeling and
// the rod minigames run in their own threads (reel.cpp / rodmodes.cpp).
namespace fisch::autofish {

namespace {

using Clock = std::chrono::steady_clock;
using FischConfig = decltype(config::Data::fisch);

constexpr int keyReturn = VK_RETURN; // Windows VK (was mac key code 36)

enum class Phase { Idle, Casting, Reeling, Shaking };

std::mt19937 rng{std::random_device{}()};
std::atomic<bool> resetRequested{false};

// Live diagnostics (read by GET fisch/state).
std::atomic<int> dPhase{0};
std::atomic<int> dStep{0};
std::atomic<long long> dBeat{0};
std::atomic<unsigned long long> dLoops{0}, dCasts{0}, dCatches{0};
std::atomic<int> dTool{0}, dShake{0}, dReel{0};

long long monoMs() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now().time_since_epoch()).count();
}

void setStep(int step) {
    dStep.store(step);
}

double unit() {
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    return dist(rng);
}

double vary(double base, double spread, double lo, double hi) {
    double value = base;
    if (spread > 0.0)
        value = base + (unit() * 2.0 - 1.0) * spread;
    return std::clamp(value, lo, hi);
}

void sleepMs(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

bool viewportSize(float& width, float& height) {
    visual::State state{};
    if (!visual::state(memory::base(), state) || state.width <= 0.0f || state.height <= 0.0f)
        return false;
    width = state.width;
    height = state.height;
    return true;
}

visual::Vec2 clampAim(visual::Vec2 aim) {
    float width = 2560.0f;
    float height = 1440.0f;
    viewportSize(width, height);
    aim.x = std::clamp(aim.x, 32.0f, std::max(32.0f, width - 32.0f));
    aim.y = std::clamp(aim.y, 32.0f, std::max(32.0f, height - 32.0f));
    return aim;
}

// The script checks GuiObjects at the point; without that read, use the
// center-low fallback point it ends on.
visual::Vec2 safeCastAim() {
    float width = 2560.0f;
    float height = 1440.0f;
    viewportSize(width, height);
    return clampAim({width * 0.5f, height * 0.36f});
}

int slotKey(const std::string& slot) {
    static const int keys[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'}; // Windows VK digits (was mac key codes)
    int index = slot.empty() ? 0 : slot[0] - '1';
    if (index < 0 || index > 8)
        index = 0;
    return keys[index];
}

// ---------------------------------------------------------------------------
// GUI lookups
// ---------------------------------------------------------------------------

struct Reel {
    uintptr_t track = 0;
};

// One reel liveness owner (reel.cpp): shown, enabled GUI with motion.
Reel findReel() {
    return {reel::guiOpen() ? static_cast<uintptr_t>(1) : 0};
}

uintptr_t findDescendant(uintptr_t root, const std::string& wanted, int depth) {
    if (!memory::valid(root) || depth < 0)
        return 0;

    bool more = false;
    auto list = instance::children(root, 0, 256, &more);
    for (auto child : list) {
        if (memory::valid(child) && instance::name(child) == wanted)
            return child;
    }
    if (depth == 0)
        return 0;

    for (auto child : list) {
        if (!memory::valid(child))
            continue;
        auto found = findDescendant(child, wanted, depth - 1);
        if (found)
            return found;
    }
    return 0;
}

bool buttonClass(const std::string& name) {
    return name == "GuiButton" || name == "TextButton" || name == "ImageButton";
}

uintptr_t findDescendantButton(uintptr_t root, int depth) {
    if (!memory::valid(root) || depth < 0)
        return 0;

    bool more = false;
    auto list = instance::children(root, 0, 256, &more);
    for (auto child : list) {
        if (memory::valid(child) && buttonClass(instance::className(child)))
            return child;
    }
    if (depth == 0)
        return 0;

    for (auto child : list) {
        if (!memory::valid(child))
            continue;
        auto found = findDescendantButton(child, depth - 1);
        if (found)
            return found;
    }
    return 0;
}

uintptr_t findShake() {
    static uintptr_t cachedGui = 0;
    static uintptr_t cachedBtn = 0;

    if (cachedBtn && cachedGui) {
        if (memory::valid(cachedGui) && memory::valid(cachedBtn) && guiShown(cachedBtn) && guiShown(cachedGui))
            return cachedBtn;
        cachedGui = 0;
        cachedBtn = 0;
    }

    auto gui = findGui("shake");
    if (!gui || !guiShown(gui))
        return 0;

    auto zone = findChild(gui, "safezone");
    auto btn = zone ? findChild(zone, "button") : 0;
    if (!btn)
        btn = findDescendant(gui, "button", 4);
    if (!btn)
        btn = findDescendantButton(gui, 4);
    if (btn && guiShown(btn)) {
        cachedGui = gui;
        cachedBtn = btn;
        return btn;
    }
    return 0;
}

uintptr_t findTool() {
    auto ch = character();
    return ch ? findChildOfClass(ch, "Tool") : 0;
}

bool rodCasted() {
    auto tool = findTool();
    if (!tool)
        return false;

    auto flag = findDescendant(tool, "casted", 3);
    if (flag) {
        bool booleanValue = false;
        if (prop::boolean(flag, booleanValue) && booleanValue)
            return true;
        double numberValue = 0.0;
        if (prop::number(flag, numberValue) && numberValue == 1.0)
            return true;
    }
    return findShake() != 0 || findReel().track != 0;
}

int rodState() {
    auto tool = findTool();
    auto values = tool ? findChild(tool, "values") : 0;
    auto state = values ? findChild(values, "state") : 0;
    double value = 0.0;
    if (state && prop::number(state, value))
        return static_cast<int>(value);
    return 0;
}

// ---------------------------------------------------------------------------
// Input helpers
// ---------------------------------------------------------------------------

void clickGui(uintptr_t button, int insetY) {
    visual::Vec2 pos{}, size{};
    if (!prop::pos(button, pos) || !prop::size(button, size))
        return;
    auto aim = clampAim({pos.x + size.x * 0.5f, pos.y + size.y * 0.5f + static_cast<float>(insetY)});
    input::moveTo(aim.x, aim.y);
    sleepMs(20);
    input::leftClick(30);
}

void enterSpam(float delay) {
    hold(keyReturn, true);
    sleepMs(20);
    hold(keyReturn, false);
    sleepMs(std::clamp(static_cast<int>(delay * 1000.0f), 20, 1000));
}

// ---------------------------------------------------------------------------
// Water aim
// ---------------------------------------------------------------------------

struct WaterPart {
    basepart::Data data;
};

std::vector<WaterPart> waterParts() {
    std::vector<WaterPart> out;
    auto add = [&](uintptr_t inst) {
        if (out.size() >= 64 || !memory::valid(inst))
            return;
        if (!basepart::isaBasePart(instance::className(inst)))
            return;
        std::string name = instance::name(inst);
        for (char& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (name.find("dock") != std::string::npos)
            return;
        basepart::Data data{};
        if (basepart::read(inst, data, 100000.0f))
            out.push_back({data});
    };

    for (const char* path : {"Workspace.zones.fishing", "Workspace.world.water.seaVolumes"}) {
        auto root = instance::findFirstChild(path);
        if (!root)
            continue;
        bool more = false;
        auto list = instance::children(root, 0, 128, &more);
        for (auto child : list)
            add(child);
    }
    return out;
}

bool overWater(const WaterPart& part, const visual::Vec3& point, float margin = 0.0f) {
    auto rel = basepart::local(part.data, point);
    float hx = part.data.size.x * 0.5f;
    float hy = part.data.size.y * 0.5f;
    float hz = part.data.size.z * 0.5f;
    if (std::fabs(rel.x) > hx - margin || std::fabs(rel.z) > hz - margin)
        return false;
    return rel.y >= -hy - 6.0f && rel.y <= hy + 50.0f;
}

struct View {
    float width = 0.0f;
    float height = 0.0f;
    float tanHalf = 0.0f;
    visual::Vec3 origin{};
    visual::Vec3 right{};
    visual::Vec3 up{};
    visual::Vec3 forward{};
};

bool viewOf(View& view) {
    float width = 0.0f, height = 0.0f;
    if (!viewportSize(width, height))
        return false;
    auto cam = localplayer::camera();
    if (!memory::valid(cam))
        return false;
    float frame[12];
    if (!memory::read(cam + Offsets::Camera::CFrame, frame, sizeof(frame)))
        return false;
    for (float value : frame)
        if (!std::isfinite(value))
            return false;
    float fov = 70.0f;
    float readFov = 0.0f;
    if (memory::read(cam + Offsets::Camera::FieldOfView, &readFov, sizeof(readFov)) && std::isfinite(readFov) &&
        readFov >= 8.0f && readFov <= 120.0f)
        fov = readFov;
    view.width = width;
    view.height = height;
    view.origin = {frame[9], frame[10], frame[11]};
    view.right = {frame[0], frame[3], frame[6]};
    view.up = {frame[1], frame[4], frame[7]};
    view.forward = {-frame[2], -frame[5], -frame[8]};
    view.tanHalf = std::tan(fov * 0.5f * 3.14159265358979323846f / 180.0f);
    return view.tanHalf > 0.05f;
}

bool projectPoint(const View& view, const visual::Vec3& point, visual::Vec2& pixel) {
    float dx = point.x - view.origin.x;
    float dy = point.y - view.origin.y;
    float dz = point.z - view.origin.z;
    float cx = dx * view.right.x + dy * view.right.y + dz * view.right.z;
    float cy = dx * view.up.x + dy * view.up.y + dz * view.up.z;
    float cz = dx * view.forward.x + dy * view.forward.y + dz * view.forward.z;
    if (cz < 2.0f)
        return false;
    float aspect = view.width / view.height;
    float nx = cx / (cz * view.tanHalf * aspect);
    float ny = cy / (cz * view.tanHalf);
    pixel.x = (nx * 0.5f + 0.5f) * view.width;
    pixel.y = (0.5f - ny * 0.5f) * view.height;
    return true;
}

float rayPointDistance(const visual::Vec3& origin, const visual::Vec3& dir, const visual::Vec3& point) {
    float vx = point.x - origin.x;
    float vy = point.y - origin.y;
    float vz = point.z - origin.z;
    float along = vx * dir.x + vy * dir.y + vz * dir.z;
    if (along <= 0.0f)
        return std::sqrt(vx * vx + vy * vy + vz * vz);
    float px = vx - dir.x * along;
    float py = vy - dir.y * along;
    float pz = vz - dir.z * along;
    return std::sqrt(px * px + py * py + pz * pz);
}

bool rayHitsWater(const visual::Vec3& origin, const visual::Vec3& dir, const std::vector<WaterPart>& parts) {
    for (float dist = 8.0f; dist <= 120.0f; dist += 3.0f) {
        visual::Vec3 point{origin.x + dir.x * dist, origin.y + dir.y * dist, origin.z + dir.z * dist};
        for (const auto& part : parts)
            if (overWater(part, point))
                return true;
    }
    return false;
}

// The rod throws the bobber about 12 studs along the character's facing, not
// toward the camera or the click point. `facingXZ` reads the root part's
// facing; `facingWaterPoint` checks the landing spot for that facing; when it
// is dry, `waterTarget` picks the water surface point whose landing spot is
// over a water zone, preferring the direction the character already faces so
// the character turns once toward the water and then keeps casting the same
// way without turning again.
constexpr float kCastReach = 12.0f;

bool facingXZ(float& fx, float& fz) {
    auto hrp = rootPart();
    if (!memory::valid(hrp))
        return false;
    auto primitive = memory::read<uintptr_t>(hrp + Offsets::BasePart::Primitive);
    if (!memory::valid(primitive))
        return false;
    float frame[12]{};
    if (!memory::read(primitive + Offsets::Primitive::CFrame, frame, sizeof(frame)))
        return false;
    for (float value : frame)
        if (!std::isfinite(value))
            return false;
    fx = -frame[2];
    fz = -frame[8];
    float length = std::sqrt(fx * fx + fz * fz);
    if (length < 1e-3f)
        return false;
    fx /= length;
    fz /= length;
    return true;
}

// Cast directions that did not land in the water zone at the spot where the
// character stands (the fishing zone parts are boxes and can cover dry shore).
// A failed cast adds its direction here so the next try turns elsewhere. The
// list is dropped when the character moves to another spot.
struct BadCast {
    float fx = 0.0f, fz = 0.0f;
    float x = 0.0f, z = 0.0f;
};
std::vector<BadCast> badCasts;
constexpr float kBadCastAngle = 0.21f; // about 12 degrees

bool nearBadCast(float fx, float fz, const visual::Vec3& root) {
    for (const auto& bad : badCasts) {
        float dx = bad.x - root.x, dz = bad.z - root.z;
        if (dx * dx + dz * dz > 9.0f)
            continue;
        if (fx * bad.fx + fz * bad.fz > std::cos(kBadCastAngle))
            return true;
    }
    return false;
}

void rememberBadCast(float fx, float fz, const visual::Vec3& root) {
    badCasts.erase(std::remove_if(badCasts.begin(), badCasts.end(), [&](const BadCast& bad) {
        float dx = bad.x - root.x, dz = bad.z - root.z;
        return dx * dx + dz * dz > 9.0f;
    }), badCasts.end());
    if (nearBadCast(fx, fz, root))
        return;
    if (badCasts.size() >= 24)
        badCasts.erase(badCasts.begin());
    badCasts.push_back({fx, fz, root.x, root.z});
}

// Bobber landing point for the current facing when it falls on water.
bool facingWaterPoint(visual::Vec3& point) {
    float fx = 0.0f, fz = 0.0f;
    if (!facingXZ(fx, fz))
        return false;
    visual::Vec3 root{};
    if (!rootPos(root))
        return false;
    if (nearBadCast(fx, fz, root))
        return false;
    for (const auto& part : waterParts()) {
        float top = part.data.pos.y + part.data.size.y * 0.5f;
        if (top > root.y + 14.0f || top < root.y - 45.0f)
            continue;
        visual::Vec3 landing{root.x + fx * kCastReach, top + 0.3f, root.z + fz * kCastReach};
        if (overWater(part, landing, 0.5f)) {
            point = landing;
            return true;
        }
    }
    return false;
}

// Water surface point nearest the current facing whose landing spot for the
// direction toward it is over a water zone.
bool waterTarget(visual::Vec3& point) {
    visual::Vec3 root{};
    if (!rootPos(root))
        return false;
    auto parts = waterParts();
    if (parts.empty())
        return false;
    float faceX = 0.0f, faceZ = 0.0f;
    bool haveFace = facingXZ(faceX, faceZ);
    bool found = false;
    float bestScore = 0.0f;
    for (const auto& part : parts) {
        const auto& d = part.data;
        float top = d.pos.y + d.size.y * 0.5f;
        if (top > root.y + 14.0f || top < root.y - 45.0f)
            continue;
        float hx = d.size.x * 0.5f - 1.0f;
        float hz = d.size.z * 0.5f - 1.0f;
        if (hx < 1.0f || hz < 1.0f)
            continue;
        float cdx = d.pos.x - root.x, cdz = d.pos.z - root.z;
        float centerDistance = std::sqrt(cdx * cdx + cdz * cdz);
        float half = std::sqrt(hx * hx + hz * hz);
        if (centerDistance - half > 100.0f)
            continue;
        for (int ix = 0; ix < 13; ++ix) {
            for (int iz = 0; iz < 13; ++iz) {
                float fx = static_cast<float>(ix) / 12.0f * 2.0f - 1.0f;
                float fz = static_cast<float>(iz) / 12.0f * 2.0f - 1.0f;
                visual::Vec3 candidate{d.pos.x + fx * hx, top + 0.3f, d.pos.z + fz * hz};
                float dx = candidate.x - root.x;
                float dz = candidate.z - root.z;
                float reach = std::sqrt(dx * dx + dz * dz);
                if (reach < 1.5f || reach > 95.0f)
                    continue;
                float dirX = dx / reach, dirZ = dz / reach;
                if (nearBadCast(dirX, dirZ, root))
                    continue;
                visual::Vec3 landing{root.x + dirX * kCastReach, top + 0.3f, root.z + dirZ * kCastReach};
                bool overZone = false;
                for (const auto& other : parts) {
                    if (overWater(other, landing, 1.0f)) {
                        overZone = true;
                        break;
                    }
                }
                if (!overZone)
                    continue;
                float angle = haveFace ? std::acos(std::clamp(dirX * faceX + dirZ * faceZ, -1.0f, 1.0f)) : 0.0f;
                float score = angle * 40.0f + reach;
                if (!found || score < bestScore) {
                    found = true;
                    bestScore = score;
                    point = candidate;
                }
            }
        }
    }
    return found;
}

// Screen point for a water surface point that is a safe cast click: on
// screen, inside the cast box, clear of the local character and over water.
bool waterPixel(const visual::Vec3& point, visual::Vec2& pixel) {
    View view{};
    if (!viewOf(view))
        return false;
    if (!projectPoint(view, point, pixel))
        return false;
    float minX = view.width * 0.20f, maxX = view.width * 0.82f;
    float minY = view.height * 0.06f, maxY = view.height * 0.80f;
    if (pixel.x < minX || pixel.x > maxX || pixel.y < minY || pixel.y > maxY)
        return false;
    visual::Vec3 root{};
    if (!rootPos(root))
        return false;
    visual::Vec3 blockers[4] = {
        {root.x, root.y - 1.4f, root.z},
        {root.x, root.y + 0.3f, root.z},
        {root.x, root.y + 1.6f, root.z},
        {root.x, root.y + 2.6f, root.z},
    };
    visual::Vec3 dir{point.x - view.origin.x, point.y - view.origin.y, point.z - view.origin.z};
    float length = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    if (length < 1e-3f)
        return false;
    dir.x /= length;
    dir.y /= length;
    dir.z /= length;
    for (const auto& blocker : blockers)
        if (rayPointDistance(view.origin, dir, blocker) < 1.8f)
            return false;
    return rayHitsWater(view.origin, dir, waterParts());
}

// Make the next cast land on water. Nothing is written when the current
// facing already lands on water; otherwise the character turns once toward
// the nearest water point (the rod throws along the facing). The camera is
// never changed, so the view stays where the user put it.
bool ensureWaterFacing() {
    visual::Vec3 landing{};
    if (facingWaterPoint(landing))
        return true;
    visual::Vec3 point{};
    if (!waterTarget(point))
        return false;
    teleport::turnTo(point.x, point.y, point.z);
    sleepMs(90);
    return facingWaterPoint(landing);
}

// ---------------------------------------------------------------------------
// Cast power bar, pause and adjust
// ---------------------------------------------------------------------------

bool waitCastBar(double pct) {
    pct = std::clamp(pct, 1.0, 200.0);
    float want = static_cast<float>(pct / 100.0);
    float downAt = static_cast<float>((200.0 - pct) / 100.0);
    bool perfect = pct >= 99.0 && pct <= 100.0;

    auto started = Clock::now();
    uintptr_t target = 0;
    float prev = 0.0f;
    bool havePrev = false;
    bool rose = false;
    bool peaked = false;

    while (Clock::now() - started < std::chrono::seconds(4)) {
        if (!api::ready() || !config::current().fisch.enabled)
            return false;

        bool haveScale = false;
        float scale = 0.0f;
        if (target && !instance::parent(target)) {
            target = 0;
            havePrev = false;
            rose = false;
            peaked = false;
        }
        if (!target) {
            uintptr_t best = 0;
            float bestScale = 0.0f;
            auto scan = [&](uintptr_t parent) {
                if (!memory::valid(parent))
                    return;
                bool more = false;
                auto list = instance::children(parent, 0, 256, &more);
                for (auto gui : list) {
                    if (!memory::valid(gui))
                        continue;
                    auto name = instance::name(gui);
                    if (name != "power" && name != "thunderpower")
                        continue;
                    auto powerbar = findChild(gui, "powerbar");
                    auto bar = powerbar ? findChild(powerbar, "bar") : 0;
                    if (!bar)
                        continue;
                    float sx = 0.0f, sy = 0.0f;
                    if (!prop::scale(bar, sx, sy))
                        continue;
                    if (sy < 0.25f && (!best || sy < bestScale)) {
                        best = bar;
                        bestScale = sy;
                    }
                }
            };
            // The mac build only looked under HumanoidRootPart. The cast bar is
            // a game ScreenGui in PlayerGui on Windows, so check the old parent
            // first and fall back to PlayerGui (and the character model).
            scan(rootPart());
            if (!best)
                scan(playerGui());
            if (!best)
                scan(character());
            if (best) {
                target = best;
                prev = bestScale;
                havePrev = true;
                rose = false;
                peaked = false;
            }
        }
        if (target && instance::parent(target)) {
            float sx = 0.0f, sy = 0.0f;
            if (prop::scale(target, sx, sy)) {
                scale = sy;
                haveScale = true;
            }
        }

        if (haveScale) {
            if (!havePrev) {
                prev = scale;
                havePrev = true;
            } else {
                float delta = scale - prev;
                if (delta < -0.15f || delta > 0.2f) {
                    target = 0;
                    havePrev = false;
                    rose = false;
                    peaked = false;
                } else {
                    if (delta > 0.004f)
                        rose = true;
                    if (scale >= 0.94f)
                        peaked = true;
                    prev = scale;
                    if (pct > 100.0) {
                        if (peaked && delta < -0.004f && scale <= downAt)
                            return true;
                    } else if (perfect) {
                        if (rose && scale >= 0.945f && scale <= 0.985f)
                            return true;
                    } else if (rose && scale >= want) {
                        return true;
                    }
                }
            }
        }

        sleepMs(4);
    }
    return false;
}

bool waitPause(double seconds) {
    auto until = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000.0));
    while (Clock::now() < until) {
        if (!api::ready() || !config::current().fisch.enabled)
            return false;
        if (findReel().track || findShake())
            return false;
        sleepMs(20);
    }
    return true;
}

bool waitForCast() {
    auto started = Clock::now();
    while (Clock::now() - started < std::chrono::milliseconds(1500)) {
        if (rodCasted())
            return true;
        sleepMs(100);
    }
    return rodCasted();
}

bool moveRoot(const localplayer::Data& local, float x, float y, float z) {
    if (!memory::valid(local.primitive))
        return false;
    tasks::Frame frame{};
    if (!memory::read(local.primitive + Offsets::Primitive::CFrame, frame.value, sizeof(frame.value)))
        return false;
    frame.value[9] = x;
    frame.value[10] = y;
    frame.value[11] = z;
    if (tasks::moveTo(local, frame))
        return true;
    return basepart::setPosition(local.hrp, {x, y, z});
}

// The script walks a few studs with the humanoid pathfinder and walks back.
// Without pathfinding, step the root a few studs with the CFrame setter and
// put it back on the saved spot.
void doAdjust() {
    auto local = localplayer::get();
    if (!memory::valid(local.primitive) || !memory::valid(local.hrp))
        return;
    float saved[12];
    if (!memory::read(local.primitive + Offsets::Primitive::CFrame, saved, sizeof(saved)))
        return;

    int steps = 2 + static_cast<int>(rng() % 2);
    for (int i = 0; i < steps; ++i) {
        if (findReel().track || findShake() || !config::current().fisch.enabled)
            break;
        double angle = unit() * 3.14159265358979323846 * 2.0;
        float distance = static_cast<float>(2.0 + unit() * 4.0);
        float x = saved[9] + static_cast<float>(std::cos(angle)) * distance;
        float z = saved[11] + static_cast<float>(std::sin(angle)) * distance;
        if (!moveRoot(local, x, saved[10] + 3.0f, z))
            break;

        auto until = Clock::now() + std::chrono::milliseconds(static_cast<int>(150 + unit() * 450));
        bool stop = false;
        while (Clock::now() < until) {
            if (findReel().track || findShake() || !config::current().fisch.enabled) {
                stop = true;
                break;
            }
            sleepMs(25);
        }
        if (stop)
            break;
    }
    moveRoot(local, saved[9], saved[10] + 3.0f, saved[11]);
    ensureWaterFacing();
    sleepMs(150);
}

// ---------------------------------------------------------------------------
// Breaks
// ---------------------------------------------------------------------------

struct BreakState {
    Clock::time_point until{};
    Clock::time_point next{};
    bool hasNext = false;
};

void scheduleNextBreak(const FischConfig& cfg, Clock::time_point from, BreakState& state) {
    double every = cfg.breakEveryH * 3600.0 + cfg.breakEveryM * 60.0;
    double spread = cfg.breakEveryVar * 60.0;
    if (every <= 0.0) {
        state.hasNext = false;
        return;
    }
    double delay = vary(every, spread, std::max(30.0, every * 0.25), every * 2.0 + spread + 60.0);
    state.next = from + std::chrono::milliseconds(static_cast<long long>(delay * 1000.0));
    state.hasNext = true;
}

void startBreak(const FischConfig& cfg, Clock::time_point now, BreakState& state) {
    double duration = cfg.breakDurH * 3600.0 + cfg.breakDurM * 60.0;
    double spread = cfg.breakDurVar * 60.0;
    duration = vary(duration, spread, 20.0, std::max(30.0, duration + spread + 60.0));
    state.until = now + std::chrono::milliseconds(static_cast<long long>(duration * 1000.0));
    scheduleNextBreak(cfg, state.until, state);
}

void scheduleAdjust(const FischConfig& cfg, Clock::time_point from, Clock::time_point& next) {
    double delay = vary(cfg.adjustEvery, cfg.adjustSpread, 12.0, 240.0);
    next = from + std::chrono::milliseconds(static_cast<long long>(delay * 1000.0));
}

} // namespace

void resetStats() {
    resetRequested.store(true);
}

int run(bool) {
    bool wasEnabled = false;
    Phase phase = Phase::Idle;
    Clock::time_point phaseAt{};
    bool charging = false;
    BreakState breaks;
    auto adjustNext = Clock::now() + std::chrono::seconds(20);

    auto abortCharge = [&]() {
        if (!charging)
            return;
        charging = false;
        mouse(false);
    };

    while (!api::stopping()) {
        dBeat.store(monoMs());
        ++dLoops;
        dPhase.store(static_cast<int>(phase));
        setStep(0);
        if (!api::ready() || !inPlace()) {
            setStep(2);
            abortCharge();
            hold(keyReturn, false);
            wasEnabled = false;
            phase = Phase::Idle;
            sleepMs(50);
            continue;
        }

        if (resetRequested.exchange(false)) {
            abortCharge();
            hold(keyReturn, false);
            phase = Phase::Idle;
            breaks = {};
            adjustNext = Clock::now() + std::chrono::seconds(20);
            if (config::current().fisch.enabled)
                scheduleNextBreak(config::current().fisch, Clock::now(), breaks);
        }

        const auto& toggleKey = config::current().fisch.toggleKey;
        int hotkey = toggleKey.empty() ? -1 : toggleKey.front();
        if (hotkey >= 0 && input::pressed(hotkey) && !typing()) {
            bool next = !config::current().fisch.enabled;
            if (auto* client = api::current())
                client->settings->update("fisch", next ? "{\"enabled\":true}" : "{\"enabled\":false}");
            api::ready();
        }

        const auto& cfg = config::current().fisch;
        auto now = Clock::now();

        if (!cfg.enabled) {
            setStep(1);
            abortCharge();
            hold(keyReturn, false);
            wasEnabled = false;
            phase = Phase::Idle;
            sleepMs(50);
            continue;
        }

        if (!wasEnabled) {
            wasEnabled = true;
            scheduleNextBreak(cfg, now, breaks);
        }

        if (cfg.breaks) {
            if (breaks.until > now) {
                setStep(4);
                abortCharge();
                hold(keyReturn, false);
                sleepMs(250);
                continue;
            }
            if (breaks.hasNext && now >= breaks.next) {
                if (!findReel().track) {
                    startBreak(cfg, now, breaks);
                    continue;
                }
            }
        }

        if (rodmodes::rhythmActive()) {
            setStep(5);
            dReel.store(0);
            abortCharge();
            hold(keyReturn, false);
            phase = Phase::Reeling;
            sleepMs(50);
            continue;
        }

        auto reel = findReel();
        dReel.store(reel.track ? 1 : 0);
        dPhase.store(static_cast<int>(phase));
        if (reel.track) {
            setStep(6);
            abortCharge();
            hold(keyReturn, false);
            phase = Phase::Reeling;
            sleepMs(20);
            continue;
        }

        if (!focused()) {
            setStep(7);
            abortCharge();
            sleepMs(50);
            continue;
        }

        if (phase == Phase::Reeling) {
            ++dCatches;
            phase = Phase::Idle;
            phaseAt = now;
        }

        auto shake = findShake();
        dShake.store(shake ? 1 : 0);
        dTool.store(toolExists() ? 1 : 0);
        if (shake && cfg.autoShake && cfg.shakeMethod != "Value your client sends") {
            setStep(8);
            abortCharge();
            phase = Phase::Shaking;
            if (cfg.shakeMethod == "Click") {
                clickGui(shake, cfg.guiInsetY);
            } else if (cfg.shakeMethod == "Enter spam") {
                enterSpam(cfg.shakeDelay);
            } else {
                enterSpam(cfg.shakeDelay);
                clickGui(shake, cfg.guiInsetY);
            }
            sleepMs(20);
            continue;
        }

        if (phase == Phase::Casting) {
            dPhase.store(static_cast<int>(phase));
            setStep(9);
            if (now - phaseAt >= std::chrono::seconds(25)) {
                phase = Phase::Idle;
            } else if (now - phaseAt > std::chrono::milliseconds(1600) && !rodCasted()) {
                phase = Phase::Idle;
                setStep(19);
                continue;
            } else {
                sleepMs(20);
                continue;
            }
        }

        if (!cfg.autoCast) {
            setStep(10);
            sleepMs(50);
            continue;
        }

        if (!toolExists()) {
            setStep(cfg.autoEquip ? 12 : 11);
            if (cfg.autoEquip) {
                input::tap(slotKey(cfg.rodSlot));
                sleepMs(800);
            } else {
                sleepMs(100);
            }
            continue;
        }

        if (cfg.adjust && now >= adjustNext && !reel.track && !shake) {
            setStep(13);
            doAdjust();
            scheduleAdjust(cfg, Clock::now(), adjustNext);
            phase = Phase::Idle;
            continue;
        }

        if (!ensureWaterFacing()) {
            setStep(14);
            sleepMs(400);
            continue;
        }

        setStep(15);
        double pause = vary(cfg.castWait, cfg.castWaitVar, 0.0, 12.0);
        if (pause > 0.02 && !waitPause(pause))
            continue;

        abortCharge();
        visual::Vec3 waterPoint{};
        bool haveWater = facingWaterPoint(waterPoint);
        if (!haveWater && ensureWaterFacing())
            haveWater = facingWaterPoint(waterPoint);
        if (!haveWater) {
            sleepMs(200);
            continue;
        }
        visual::Vec2 pixel{};
        bool havePixel = waterPixel(waterPoint, pixel);
        auto aim = clampAim(havePixel ? pixel : safeCastAim());
        input::moveTo(aim.x, aim.y);
        sleepMs(50);

        double pct = vary(cfg.castPct, cfg.castVar, 1.0, 200.0);
        setStep(16);
        mouse(true);
        charging = true;
        bool charged = waitCastBar(pct);
        charging = false;
        mouse(false);
        ++dCasts;

        if (!api::ready() || !config::current().fisch.enabled) {
            phase = Phase::Idle;
            continue;
        }
        setStep(17);
        if (!waitForCast()) {
            setStep(18);
            // The power bar completed and the bobber still did not count as
            // cast: do not turn to this direction again at this spot, the
            // next try picks another water point. A charge that was cut short
            // (focus lost, disabled) says nothing about the direction.
            if (charged) {
                float castX = 0.0f, castZ = 0.0f;
                visual::Vec3 spot{};
                if (rootPos(spot) && facingXZ(castX, castZ))
                    rememberBadCast(castX, castZ, spot);
            }
            if (rodState() == 5 && !rodCasted()) {
                input::tap(slotKey(cfg.rodSlot));
                sleepMs(450);
                input::tap(slotKey(cfg.rodSlot));
                sleepMs(650);
            }
            phase = Phase::Idle;
            sleepMs(350);
            continue;
        }

        phase = Phase::Casting;
        phaseAt = Clock::now();
        dPhase.store(static_cast<int>(phase));
        setStep(9);
        sleepMs(20);
    }

    abortCharge();
    hold(keyReturn, false);
    return 0;
}

std::string diag() {
    static const char* names[] = {
        "start", "disabled", "notReady", "reset", "break", "rhythm", "reel", "unfocused",
        "shake", "castingWait", "autoCastOff", "noTool", "equipping", "adjust", "aimFail",
        "pause", "charging", "waitCast", "castRetry", "recast", "unknown"
    };
    int step = dStep.load();
    if (step < 0 || step > 19)
        step = 20;
    long long beat = dBeat.load();
    long long age = beat > 0 ? monoMs() - beat : -1;
    char buf[512];
    std::snprintf(buf, sizeof(buf),
        "{\"phase\":%d,\"step\":%d,\"stepName\":\"%s\",\"heartbeatAgeMs\":%lld,\"loops\":%llu,\"casts\":%llu,\"catches\":%llu,\"toolExists\":%s,\"shake\":%s,\"reel\":%s}",
        dPhase.load(), step, names[step], age, dLoops.load(), dCasts.load(), dCatches.load(),
        dTool.load() ? "true" : "false", dShake.load() ? "true" : "false", dReel.load() ? "true" : "false");
    std::string out = buf;
    out.pop_back();
    float fx = 0.0f, fz = 0.0f;
    if (facingXZ(fx, fz)) {
        char face[64];
        std::snprintf(face, sizeof(face), ",\"facing\":[%.3f,%.3f]}", fx, fz);
        out += face;
    } else {
        out += ",\"facing\":null}";
    }
    return out;
}

} // namespace fisch::autofish
