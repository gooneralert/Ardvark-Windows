#include "dm.hpp"
#include "overlay/draw.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>

// ESP frame drawing (port of esp/overlay/overlay.mm to ImGui draw lists).

namespace overlay::draw {
namespace {

ImU32 frameColor(const esp::Frame& frame) {
    return rgba(frame.color[0], frame.color[1], frame.color[2]);
}

// Outline colour: shift the hue a little and lower the saturation.
ImU32 teamStroke(ImU32 color) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    float h = 0, s = 0, v = 0;
    ImGui::ColorConvertRGBtoHSV(c.x, c.y, c.z, h, s, v);
    h = std::fmod(h + 3.0f / 360.0f, 1.0f);
    s = std::max(s - 0.08f, 0.0f);
    float r = 0, g = 0, b = 0;
    ImGui::ColorConvertHSVtoRGB(h, s, v, r, g, b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, 1.0f));
}

// Name / health text look: Ardvark ESP (ESP.cpp + EspLayout.h + EspText.cpp).
// Proxima Soft Bold, white text with a 1px black outline on all eight sides,
// name centred above the box, health text beside the box on the left.
ImFont* espFont() {
    ImFont* font = fontEsp();
    return font ? font : fontMedium();
}

// Ardvark health bar: 2px wide (1px on boxes under 36px), 3px gap (2px under
// 48px), a 1px black frame and a red-to-green fill that rises from the bottom.
float healthBarWidth(float boxHeight) {
    return boxHeight < 36.0f ? 1.0f : 2.0f;
}

float healthBarGap(float boxHeight) {
    return boxHeight < 48.0f ? 2.0f : 3.0f;
}

void healthBar(ImDrawList* list, const esp::Rect& box, float health) {
    float w = healthBarWidth(box.height);
    float x2 = box.x - healthBarGap(box.height);
    float x1 = x2 - w;
    float y1 = box.y;
    float y2 = box.y + box.height;
    list->AddRectFilled(ImVec2(x1 - 1.0f, y1 - 1.0f), ImVec2(x2 + 1.0f, y2 + 1.0f), IM_COL32(0, 0, 0, 255));
    health = std::clamp(health, 0.0f, 1.0f);
    float fill = std::floor((y2 - y1) * health + 0.5f);
    if (fill > 0.0f) {
        ImU32 color = IM_COL32(static_cast<int>(255.0f * (1.0f - health)), static_cast<int>(255.0f * health), 0, 255);
        list->AddRectFilled(ImVec2(x1, y2 - fill), ImVec2(x2, y2), color);
    }
}

void drawPlayer(ImDrawList* list, const esp::Frame& frame, float health, const esp::Rect& box) {
    if (box.width <= 0.0f || box.height <= 0.0f)
        return;

    const auto& cfg = config::current().esp;
    // Legacy ESP style "Engine_Chams" hides the ESP box while chams runs; the
    // standalone Chams toggle is independent of ESP.
    bool espOn = cfg.enabled && cfg.style != "Engine_Chams";
    bool nameOn = espOn && cfg.playerName;
    bool hpOn = espOn && cfg.healthLabel && frame.healthKnown;
    bool barOn = espOn && cfg.healthBar && frame.healthKnown;
    float line = std::max(2.0f, box.height * 0.008f);
    ImU32 team = frameColor(frame);
    ImU32 stroke = teamStroke(team);

    if (espOn && cfg.box && cfg.style != "3D_Box") {
        float x = box.x, y = box.y, r = box.x + box.width, b = box.y + box.height;
        if (cfg.style == "2D_Camera") {
            float w = box.width * 0.25f, h = box.height * 0.20f;
            list->AddLine(ImVec2(x, y + h), ImVec2(x, y), stroke, line);
            list->AddLine(ImVec2(x, y), ImVec2(x + w, y), stroke, line);
            list->AddLine(ImVec2(r - w, y), ImVec2(r, y), stroke, line);
            list->AddLine(ImVec2(r, y), ImVec2(r, y + h), stroke, line);
            list->AddLine(ImVec2(x, b - h), ImVec2(x, b), stroke, line);
            list->AddLine(ImVec2(x, b), ImVec2(x + w, b), stroke, line);
            list->AddLine(ImVec2(r - w, b), ImVec2(r, b), stroke, line);
            list->AddLine(ImVec2(r, b), ImVec2(r, b - h), stroke, line);
        } else {
            list->AddRect(ImVec2(x, y), ImVec2(r, b), stroke, 0.0f, line);
        }
    }

    if (barOn)
        healthBar(list, box, health);

    if (!nameOn && !hpOn)
        return;

    // Ardvark sizing: 13px base font, scaled down for small boxes (min 10px).
    float bh = box.height;
    float scale = 1.0f;
    if (bh < 40.0f && bh > 1.0f)
        scale = 0.75f + 0.25f * (bh / 40.0f);
    scale = std::clamp(scale, 0.75f, 1.0f);
    float size = std::max(13.0f * scale, 10.0f);
    float pad = 2.0f + (size / 13.0f) * 2.0f;
    float padL = pad + 2.0f;
    ImFont* font = espFont();
    const ImU32 outline = IM_COL32(0, 0, 0, 255);
    const ImU32 white = rgba(1.0f, 1.0f, 1.0f);

    if (nameOn && !frame.name.empty()) {
        ImVec2 nsize = measure(font, size, frame.name.c_str());
        float x = box.x + box.width * 0.5f - nsize.x * 0.5f;
        float y = std::max(box.y - pad - nsize.y, 0.0f);
        outlined(list, font, size, ImVec2(std::floor(x), std::floor(y)), white, outline, frame.name.c_str());
    }

    if (hpOn) {
        char value[32]{};
        if (barOn)
            std::snprintf(value, sizeof(value), "%.0f", frame.health);
        else
            std::snprintf(value, sizeof(value), "%.0f hp", frame.health);
        ImVec2 vsize = measure(font, size, value);
        // Health text sits to the left of the box (Ardvark health_text_side 2);
        // when the health bar is on, it clears the bar as well.
        float leftPad = padL + (barOn ? healthBarWidth(bh) + healthBarGap(bh) + 1.0f : 0.0f);
        float x = box.x - leftPad - vsize.x;
        float y = box.y + pad;
        outlined(list, font, size, ImVec2(std::floor(x), std::floor(y)), white, outline, value);
    }
}

}

void frames(ImDrawList* list, float width, float height, ImVec2 mouse) {
    thread_local std::unordered_map<std::string, float> healths;
    thread_local auto last = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    float dt = std::min(std::chrono::duration<float>(now - last).count(), 0.1f);
    float healthMix = 1.0f - std::exp(-18.0f * dt);
    last = now;

    auto* client = api::current();
    if (!list || !client)
        return;

    const auto& framesList = client->frames.frames;
    const auto& cfg = config::current();

    if (cfg.desync.enabled && cfg.desync.showPosition && client->frames.hasDesyncPosition) {
        auto local = localplayer::get();
        float team[3] = {0.949f, 0.953f, 0.953f};
        if (memory::valid(local.player))
            teams::color(local.player, team);
        float sx = width / std::max(client->frames.width, 1.0f);
        float sy = height / std::max(client->frames.height, 1.0f);
        ImVec2 point(client->frames.desyncPosition.x * sx, client->frames.desyncPosition.y * sy);
        ImVec2 star[10];
        for (int i = 0; i < 10; ++i) {
            float angle = -1.5707963f + i * 0.62831853f;
            float radius = i % 2 == 0 ? 10.0f : 4.0f;
            star[i] = ImVec2(point.x + std::cos(angle) * radius, point.y + std::sin(angle) * radius);
        }
        list->AddConcavePolyFilled(star, 10, rgba(team[0] * 0.42f, team[1] * 0.42f, team[2] * 0.42f, 0.9f));
        list->AddPolyline(star, 10, rgba(team[0], team[1], team[2]), ImDrawFlags_Closed, 2.0f);
    }

    for (const auto& frame : client->fischFrames) {
        if (frame.width <= 0 || frame.height <= 0 || width <= 0 || height <= 0 || !frame.visible)
            continue;
        float sx = width / frame.width;
        float sy = height / frame.height;
        esp::Rect box{frame.box.x * sx, frame.box.y * sy, frame.box.width * sx, frame.box.height * sy};
        ImU32 color = rgba(frame.color[0], frame.color[1], frame.color[2]);
        list->AddRect(ImVec2(box.x, box.y), ImVec2(box.x + box.width, box.y + box.height), color, 0.0f, 2.0f);
        if (!frame.name.empty()) {
            ImFont* font = fontRegular();
            ImVec2 size = measure(font, 12.0f, frame.name.c_str());
            outlined(list, font, 12.0f, ImVec2(box.x + box.width * 0.5f - size.x * 0.5f, box.y - size.y - 2.0f), color, IM_COL32(0, 0, 0, 255), frame.name.c_str());
        }
    }

    for (const auto& frame : framesList) {
        if (frame.width <= 0 || frame.height <= 0 || width <= 0 || height <= 0)
            continue;
        if (frame.offscreen)
            continue;

        float sx = width / frame.width;
        float sy = height / frame.height;
        esp::Rect box{frame.box.x * sx, frame.box.y * sy, frame.box.width * sx, frame.box.height * sy};

        bool espOn = cfg.esp.enabled && cfg.esp.style != "Engine_Chams";
        ImU32 stroke = teamStroke(frameColor(frame));
        float lineWidth = std::clamp(box.height * 0.006f, 1.5f, 3.0f);

        if (espOn && cfg.esp.box && cfg.esp.style == "3D_Box" && frame.box3d) {
            for (int i = 0; i < 8; i++) {
                for (int bit = 1; bit <= 4; bit *= 2) {
                    if (i & bit)
                        continue;
                    auto a = frame.corners[i], b = frame.corners[i | bit];
                    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y))
                        continue;
                    list->AddLine(ImVec2(a.x * sx, a.y * sy), ImVec2(b.x * sx, b.y * sy), stroke, lineWidth);
                }
            }
        }
        if (espOn && config::current().boolean("esp", "skeleton")) {
            for (const auto& bone : frame.bones) {
                list->AddLine(ImVec2(bone.first.x * sx, bone.first.y * sy), ImVec2(bone.second.x * sx, bone.second.y * sy), stroke, lineWidth);
            }
        }
        if (espOn && config::current().boolean("esp", "tracers") && frame.hasTracer) {
            ImVec2 start(frame.tracer[0].x * sx, frame.tracer[0].y * sy);
            if (config::current().text("esp", "tracer_origin") == "Mouse")
                start = mouse;
            list->AddLine(start, ImVec2(frame.tracer[1].x * sx, frame.tracer[1].y * sy), stroke, 1.5f);
        }

        if (!frame.visible)
            continue;

        float health = 0.0f;
        if (std::isfinite(frame.health) && std::isfinite(frame.maxHealth) && frame.maxHealth > 0.0f)
            health = std::min(std::max(frame.health / frame.maxHealth, 0.0f), 1.0f);

        auto [it, added] = healths.try_emplace(frame.name, health);
        if (!added)
            it->second += (health - it->second) * healthMix;

        drawPlayer(list, frame, it->second, box);
    }

    const auto& arrowCfg = config::current().esp;
    if (arrowCfg.enabled && arrowCfg.offscreenArrows && arrowCfg.style != "Engine_Chams" && width > 0 && height > 0) {
        ImVec2 center(width * 0.5f, height * 0.5f);
        float radius = 0.42f * std::min(width, height);
        for (const auto& frame : framesList) {
            if (!frame.offscreen)
                continue;
            float dx = frame.arrowX, dy = frame.arrowY;
            float length = std::hypot(dx, dy);
            if (!std::isfinite(length) || length < 0.0001f)
                continue;
            dx /= length;
            dy /= length;
            ImVec2 normal(-dy, dx);
            ImVec2 tip(center.x + dx * radius, center.y + dy * radius);
            ImVec2 base(tip.x - dx * 14.0f, tip.y - dy * 14.0f);
            ImU32 color = frameColor(frame);

            ImVec2 shadowA(tip.x + dx, tip.y + dy);
            ImVec2 shadowB(base.x + normal.x * 8.0f, base.y + normal.y * 8.0f);
            ImVec2 shadowC(base.x - normal.x * 8.0f, base.y - normal.y * 8.0f);
            list->AddTriangleFilled(shadowA, shadowB, shadowC, rgba(0, 0, 0, 0.78f));

            ImVec2 headB(base.x + normal.x * 7.0f, base.y + normal.y * 7.0f);
            ImVec2 headC(base.x - normal.x * 7.0f, base.y - normal.y * 7.0f);
            list->AddTriangleFilled(tip, headB, headC, color);

            if (!std::isfinite(frame.arrowDistance) || frame.arrowDistance < 0.0f)
                continue;
            char label[48]{};
            std::snprintf(label, sizeof(label), "%.0f studs", frame.arrowDistance);
            ImFont* font = fontMedium();
            ImVec2 size = measure(font, 12.0f, label);
            ImVec2 anchor(base.x - dx * 10.0f, base.y - dy * 10.0f);
            outlined(list, font, 12.0f, ImVec2(anchor.x - size.x * 0.5f, anchor.y + 2.0f), rgba(0.949f, 0.953f, 0.953f), IM_COL32(0, 0, 0, 255), label);
        }
    }

    if (framesList.empty())
        healths.clear();
}

namespace {

struct TracerColor {
    float r;
    float g;
    float b;
};

TracerColor tracerColor(const std::string& hex) {
    if (hex.size() != 7 || hex[0] != '#')
        return {1.0f, 1.0f, 1.0f};
    char* end = nullptr;
    unsigned long rgb = std::strtoul(hex.c_str() + 1, &end, 16);
    if (!end || *end != '\0')
        return {1.0f, 1.0f, 1.0f};
    return {
        static_cast<float>((rgb >> 16) & 0xff) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xff) / 255.0f,
        static_cast<float>(rgb & 0xff) / 255.0f
    };
}

TracerColor tracerMix(const TracerColor& a, const TracerColor& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

TracerColor tracerHsv(double h, float s, float v) {
    h = std::fmod(h, 1.0);
    if (h < 0.0)
        h += 1.0;
    double i = std::floor(h * 6.0);
    float f = static_cast<float>(h * 6.0 - i);
    float p = v * (1.0f - s);
    float q = v * (1.0f - f * s);
    float t = v * (1.0f - (1.0f - f) * s);
    switch (static_cast<int>(i) % 6) {
    case 0: return {v, t, p};
    case 1: return {q, v, p};
    case 2: return {p, v, t};
    case 3: return {p, q, v};
    case 4: return {t, p, v};
    default: return {v, p, q};
    }
}

visual::Vec3 tracerMix(const visual::Vec3& a, const visual::Vec3& b, float t) {
    return {
        static_cast<float>(a.x + (b.x - a.x) * t),
        static_cast<float>(a.y + (b.y - a.y) * t),
        static_cast<float>(a.z + (b.z - a.z) * t)
    };
}

visual::Vec3 tracerCross(const visual::Vec3& a, const visual::Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

bool tracerOnScreen(const visual::State& state, const visual::Vec3& world, ImVec2& out) {
    visual::Vec2 point{};
    if (!visual::project(state, world, point))
        return false;
    if (!std::isfinite(point.x) || !std::isfinite(point.y))
        return false;
    if (point.x < 0.0f || point.x > state.width || point.y < 0.0f || point.y > state.height)
        return false;
    out = ImVec2(point.x, point.y);
    return true;
}

bool tracerClip(const visual::State& state, const visual::Vec3& from, const visual::Vec3& to, ImVec2& out) {
    float low = 0.0f;
    float high = 1.0f;
    visual::Vec3 best = from;
    ImVec2 bestPoint{};
    bool found = false;
    for (int i = 0; i < 10; ++i) {
        float mid = (low + high) * 0.5f;
        ImVec2 point{};
        if (tracerOnScreen(state, tracerMix(from, to, mid), point)) {
            low = mid;
            bestPoint = point;
            found = true;
        } else {
            high = mid;
        }
    }
    if (found) {
        out = bestPoint;
        return true;
    }
    return tracerOnScreen(state, best, out);
}

void tracerLine(ImDrawList* list, ImVec2 a, ImVec2 b, const TracerColor& color, float alpha, float width) {
    if (!list || alpha <= 0.004f || width <= 0.05f)
        return;
    const float a01 = std::clamp(alpha, 0.0f, 1.0f);
    list->AddLine(a, b, IM_COL32(
        static_cast<int>(std::clamp(color.r, 0.0f, 1.0f) * 255.0f + 0.5f),
        static_cast<int>(std::clamp(color.g, 0.0f, 1.0f) * 255.0f + 0.5f),
        static_cast<int>(std::clamp(color.b, 0.0f, 1.0f) * 255.0f + 0.5f),
        static_cast<int>(a01 * 255.0f + 0.5f)), width);
}

} // namespace

// Phantom Forces shot tracers, drawn like the Lua script: each shot fades over
// its fade time and uses the selected trail style.
void pftracers(ImDrawList* list, float width, float height) {
    if (!list)
        return;
    const auto& cfg = config::current().pftracers;
    if (!cfg.enabled || width <= 0.0f || height <= 0.0f)
        return;
    auto* client = api::current();
    if (!client)
        return;
    std::vector<pftracers::Shot> shots;
    {
        std::lock_guard hold(client->pfTracerLock);
        shots = client->pfTracers;
    }
    if (shots.empty())
        return;

    visual::State state{};
    if (!visual::state(memory::base(), state) || state.width <= 0.0f || state.height <= 0.0f)
        return;

    const TracerColor primary = tracerColor(cfg.primaryColor);
    const TracerColor secondary = tracerColor(cfg.secondaryColor);
    const float sx = width / state.width;
    const float sy = height / state.height;
    const auto now = std::chrono::steady_clock::now();
    const double tick = std::chrono::duration<double>(now.time_since_epoch()).count();
    const float fadeTime = std::max(cfg.fadeTime, 0.1f);
    constexpr double pi = 3.14159265358979323846;
    int index = 0;

    for (const auto& shot : shots) {
        ++index;
        float age = std::chrono::duration<float>(now - shot.at).count();
        if (!std::isfinite(age) || age < 0.0f || age >= fadeTime)
            continue;
        float alpha = std::max(0.0f, 1.0f - age / fadeTime);
        if (alpha <= 0.01f)
            continue;

        visual::Vec3 delta{shot.end.x - shot.start.x, shot.end.y - shot.start.y, shot.end.z - shot.start.z};
        float distance = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
        if (!std::isfinite(distance) || distance < 0.0001f)
            continue;
        visual::Vec3 dir{delta.x / distance, delta.y / distance, delta.z / distance};

        visual::Vec3 up = std::fabs(dir.y) > 0.99f ? visual::Vec3{1.0f, 0.0f, 0.0f} : visual::Vec3{0.0f, 1.0f, 0.0f};
        visual::Vec3 right = tracerCross(dir, up);
        if (!visual::unit(right))
            continue;
        visual::Vec3 trueUp = tracerCross(right, dir);
        if (!visual::unit(trueUp))
            continue;

        float lengthFactor = std::clamp(distance / 150.0f, 0.05f, 0.75f);
        float freqRatio = std::clamp(distance / 250.0f, 0.15f, 1.6f);

        const std::string& style = cfg.style;
        int segments = std::clamp(cfg.segments, 1, 100);
        if (style == "Solid")
            segments = 1;
        else if (style == "Rope")
            segments = std::clamp(static_cast<int>(std::floor(12.0f * freqRatio)), 8, 24);

        auto wobble = [&](float t) -> visual::Vec3 {
            double p = t;
            if (p <= 0.0 || p >= 1.0)
                return {0.0f, 0.0f, 0.0f};
            double env = std::sin(p * pi);
            double stretch = 1.0 - p * p * 0.65;
            double ax = p * (5.0 * freqRatio) * stretch - tick * 10.0 + index;
            double ay = p * (11.0 * freqRatio) * stretch + tick * 12.0 - index;
            double wx = std::sin(ax) * 1.5 + std::cos(ax * 2.2) * 0.4;
            double wy = std::cos(ay) * 1.5 + std::sin(ay * 2.2) * 0.4;
            double scale = (1.5 + cfg.thickness * 0.5) * env * lengthFactor;
            return {
                static_cast<float>(right.x * wx * scale + trueUp.x * wy * scale),
                static_cast<float>(right.y * wx * scale + trueUp.y * wy * scale),
                static_cast<float>(right.z * wx * scale + trueUp.z * wy * scale)
            };
        };

        for (int segment = 1; segment <= segments; ++segment) {
            float t1 = static_cast<float>(segment - 1) / segments;
            float t2 = static_cast<float>(segment) / segments;
            visual::Vec3 p1 = tracerMix(shot.start, shot.end, t1);
            visual::Vec3 p2 = tracerMix(shot.start, shot.end, t2);
            if (style == "Rope") {
                visual::Vec3 o1 = wobble(t1);
                visual::Vec3 o2 = wobble(t2);
                p1 = {p1.x + o1.x, p1.y + o1.y, p1.z + o1.z};
                p2 = {p2.x + o2.x, p2.y + o2.y, p2.z + o2.z};
            }

            ImVec2 sp1{}, sp2{};
            bool on1 = tracerOnScreen(state, p1, sp1);
            bool on2 = tracerOnScreen(state, p2, sp2);
            bool draw = false;
            ImVec2 a{}, b{};
            if (on1 && on2) {
                a = sp1;
                b = sp2;
                draw = true;
            } else if (on1) {
                if (tracerClip(state, p1, p2, b)) {
                    a = sp1;
                    draw = true;
                }
            } else if (on2) {
                if (tracerClip(state, p2, p1, a)) {
                    b = sp2;
                    draw = true;
                }
            } else {
                visual::Vec3 mid = tracerMix(p1, p2, 0.5f);
                ImVec2 sm{};
                if (tracerOnScreen(state, mid, sm) && tracerClip(state, mid, p1, a) && tracerClip(state, mid, p2, b))
                    draw = true;
            }
            if (!draw)
                continue;

            a.x *= sx;
            a.y *= sy;
            b.x *= sx;
            b.y *= sy;

            TracerColor color = tracerMix(primary, secondary, t1);
            float thickness = cfg.thickness;
            if (style == "Pulse") {
                thickness = static_cast<float>(cfg.thickness * (1.0 + 0.4 * std::sin(tick * 12.0 + index + segment * 0.2)));
            } else if (style == "Rainbow") {
                color = tracerHsv(tick * 0.5 + static_cast<double>(t1) * 0.5, 0.85f, 1.0f);
            } else if (style == "Flicker") {
                color = tracerMix(primary, secondary, static_cast<float>(std::sin(tick * 15.0 + static_cast<double>(t1) * pi) * 0.5 + 0.5));
            }

            if (style == "Neon") {
                float neon = static_cast<float>(alpha * (0.85 + 0.15 * std::sin(tick * 8.0 + index * 0.5)));
                tracerLine(list, a, b, color, neon * 0.2f, thickness * 4.5f);
                tracerLine(list, a, b, color, neon * 0.7f, thickness * 1.8f);
                tracerLine(list, a, b, color, neon, thickness * 0.7f);
            } else if (style == "Rope") {
                float fade = (1.0f - t1) * 0.9f + 0.1f;
                float ropeAlpha = static_cast<float>(alpha * fade * (0.8 + 0.2 * std::sin(tick * 25.0 + index * 10.0 + segment)));
                float ropeThickness = cfg.thickness * fade;
                tracerLine(list, a, b, color, ropeAlpha * 0.2f, ropeThickness * 4.5f);
                tracerLine(list, a, b, color, ropeAlpha * 0.6f, ropeThickness * 1.8f);
                tracerLine(list, a, b, color, ropeAlpha, ropeThickness * 0.7f);
            } else {
                tracerLine(list, a, b, color, alpha, thickness);
            }
        }
    }
}

}
