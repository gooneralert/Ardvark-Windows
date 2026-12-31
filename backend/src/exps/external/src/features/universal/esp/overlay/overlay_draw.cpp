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

}
