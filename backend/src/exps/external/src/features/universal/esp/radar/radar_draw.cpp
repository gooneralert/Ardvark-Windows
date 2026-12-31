#include "dm.hpp"
#include "overlay/draw.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

extern "C" float frameWidth(void);
extern "C" float frameHeight(void);

// Radar panel: software raster of the 3D map and blips, drawn into the ImGui
// overlay through a streamed texture (port of esp/radar/radar.mm).

namespace overlay::draw {
namespace {

struct Rect {
    float x = 0;
    float y = 0;
    float w = 0;
    float h = 0;
};

struct Vert {
    float x, y, z;
};

// Panel/rasters state is per overlay thread: every overlay renders its own
// client's radar.
struct RadarUi {
    Rect panel{};
    Rect bounds{};
    bool hasPanel = false;
    bool moving = false;
    bool moved = false;
    bool right = true;
    bool bottom = false;
    float dist = 0;
    std::chrono::steady_clock::time_point panelTime = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point fadeTime = std::chrono::steady_clock::now();
    int lastW = 0;
    int lastH = 0;

    std::vector<float> zbuf, pDepth, rDepth, fDepth, glowMap, roofFade;
    std::vector<uint8_t> shade, pShade, rShade, fShade;
    std::vector<std::array<float, 3>> tint, pTint, pTeam, rTint, fTint, glowTint;
};

thread_local RadarUi ui;

float panelSize(float width, float height) {
    float fw = frameWidth();
    if (fw <= 0)
        return 0;
    const auto& cfg = config::current().radar;
    float sizePx = (cfg.size > 0 ? cfg.size : 150.0f) * width / fw;
    float cap = std::min(width, height) * 0.78f;
    return std::clamp(sizePx, std::min(80.0f, cap), cap);
}

Rect panelRect(float width, float height, float sizePx) {
    if (radar::orbit()) {
        float size = std::min(std::min(width, height) * 0.65f, sizePx * 2.5f);
        return {width * 0.5f - size * 0.5f, height * 0.5f - size * 0.5f, size, size};
    }
    float x = ui.right ? width - sizePx - 12.0f : 12.0f;
    float y = ui.bottom ? height - sizePx - 12.0f : 12.0f;
    return {x, y, sizePx, sizePx};
}

Rect radarPanel(float width, float height) {
    float sizePx = panelSize(width, height);
    if (sizePx <= 0)
        return {};
    Rect target = panelRect(width, height, sizePx);
    auto now = std::chrono::steady_clock::now();
    float dt = std::clamp(std::chrono::duration<float>(now - ui.panelTime).count(), 0.0f, 0.1f);
    ui.panelTime = now;
    if (!ui.hasPanel) {
        ui.panel = target;
        ui.hasPanel = true;
    }
    if (!ui.moving) {
        float mix = 1.0f - std::exp(-14.0f * dt);
        ui.panel.x += (target.x - ui.panel.x) * mix;
        ui.panel.y += (target.y - ui.panel.y) * mix;
        ui.panel.w += (target.w - ui.panel.w) * mix;
        ui.panel.h += (target.h - ui.panel.h) * mix;
    }
    ui.bounds = {0, 0, width, height};
    return ui.panel;
}

bool containsPoint(const Rect& panel, ImVec2 point) {
    if (config::current().text("radar", "shape") == "Circle") {
        float cx = panel.x + panel.w * 0.5f;
        float cy = panel.y + panel.h * 0.5f;
        float r = panel.w * 0.5f;
        float dx = point.x - cx;
        float dy = point.y - cy;
        return dx * dx + dy * dy <= r * r;
    }
    return point.x >= panel.x && point.y >= panel.y && point.x <= panel.x + panel.w && point.y <= panel.y + panel.h;
}

uint8_t shadeFace(Vert a, Vert b, Vert c) {
    float ex1 = b.x - a.x, ey1 = b.y - a.y, ez1 = b.z - a.z;
    float ex2 = c.x - a.x, ey2 = c.y - a.y, ez2 = c.z - a.z;
    float nx = ey1 * ez2 - ez1 * ey2;
    float ny = ez1 * ex2 - ex1 * ez2;
    float nz = ex1 * ey2 - ey1 * ex2;
    float len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (len < 1e-8f)
        return 90;
    nx /= len;
    ny /= len;
    nz /= len;
    float lit = nx * 0.40f - ny * 0.85f - nz * 0.35f;
    if (lit < 0.0f)
        lit *= 0.25f;
    float t = std::clamp(0.28f + 0.72f * lit, 0.22f, 1.0f);
    return static_cast<uint8_t>(t * 255.0f + 0.5f);
}

void triangle(std::vector<float>& zbuf, std::vector<uint8_t>& shade, std::vector<std::array<float, 3>>& tint, int w, int h,
    Vert a, Vert b, Vert c, uint8_t s, const float* color, std::vector<std::array<float, 3>>* team = nullptr, const float* teamColor = nullptr) {
    float minx = std::floor(std::min({a.x, b.x, c.x}));
    float maxx = std::ceil(std::max({a.x, b.x, c.x}));
    float miny = std::floor(std::min({a.y, b.y, c.y}));
    float maxy = std::ceil(std::max({a.y, b.y, c.y}));
    if (!std::isfinite(minx) || !std::isfinite(maxx) || !std::isfinite(miny) || !std::isfinite(maxy) || maxx < 0 || maxy < 0 || minx >= w || miny >= h)
        return;
    int x0 = static_cast<int>(std::clamp(minx, 0.0f, static_cast<float>(w - 1)));
    int x1 = static_cast<int>(std::clamp(maxx, 0.0f, static_cast<float>(w - 1)));
    int y0 = static_cast<int>(std::clamp(miny, 0.0f, static_cast<float>(h - 1)));
    int y1 = static_cast<int>(std::clamp(maxy, 0.0f, static_cast<float>(h - 1)));

    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 1e-6f)
        return;
    float inv = 1.0f / area;

    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            float px = x + 0.5f;
            float py = y + 0.5f;
            float w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) * inv;
            float w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) * inv;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f)
                continue;
            float z = w0 * a.z + w1 * b.z + w2 * c.z;
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            if (z < zbuf[i] - 0.001f) {
                zbuf[i] = z;
                shade[i] = s;
                tint[i] = {color[0], color[1], color[2]};
                if (team && teamColor)
                    (*team)[i] = {teamColor[0], teamColor[1], teamColor[2]};
            }
        }
    }
}

void quad(std::vector<float>& zbuf, std::vector<uint8_t>& shade, std::vector<std::array<float, 3>>& tint, int w, int h,
    Vert v0, Vert v1, Vert v2, Vert v3, const float* color, std::vector<std::array<float, 3>>* team = nullptr, const float* teamColor = nullptr) {
    uint8_t s = shadeFace(v0, v1, v2);
    triangle(zbuf, shade, tint, w, h, v0, v1, v2, s, color, team, teamColor);
    triangle(zbuf, shade, tint, w, h, v0, v2, v3, s, color, team, teamColor);
}

void raster(ImDrawList* list, float width, float height, const Rect& panel, const radar::Snapshot& snap, bool circle) {
    if (frameWidth() <= 0)
        return;

    const auto& cfg = config::current();
    const float ox = panel.x;
    const float oy = panel.y;
    const int bw = std::max(1, static_cast<int>(std::lround(panel.w)));
    const int bh = std::max(1, static_cast<int>(std::lround(panel.h)));
    const float centerX = ox + panel.w * 0.5f;
    const float centerY = oy + panel.h * 0.5f;
    const float scale = panel.w * 0.5f - 2.0f;
    const float localCenter = panel.w * 0.5f;
    const size_t pixelCount = static_cast<size_t>(bw) * static_cast<size_t>(bh);

    ui.zbuf.assign(pixelCount, std::numeric_limits<float>::infinity());
    ui.shade.assign(pixelCount, 0);
    ui.tint.assign(pixelCount, {0.2f, 0.22f, 0.25f});

    static constexpr int kFaces[6][4] = {
        {0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4},
        {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5},
    };

    auto toVert = [&](const radar::Box& box, int i) -> Vert {
        return {
            localCenter + box.corners[i].x * scale,
            localCenter + box.corners[i].y * scale,
            box.cornerDepth[i],
        };
    };

    for (const auto& box : snap.boxes) {
        if (!box.onRadar || (!snap.orbiting && box.roof))
            continue;
        if (snap.orbiting) {
            for (const auto& face : kFaces) {
                if (!box.cornerOk[face[0]] || !box.cornerOk[face[1]] || !box.cornerOk[face[2]] || !box.cornerOk[face[3]])
                    continue;
                quad(ui.zbuf, ui.shade, ui.tint, bw, bh, toVert(box, face[0]), toVert(box, face[1]), toVert(box, face[2]), toVert(box, face[3]), box.color);
            }
        } else if (box.cornerOk[0] && box.cornerOk[1] && box.cornerOk[2] && box.cornerOk[3]) {
            auto v0 = toVert(box, 0), v1 = toVert(box, 1), v2 = toVert(box, 2), v3 = toVert(box, 3);
            triangle(ui.zbuf, ui.shade, ui.tint, bw, bh, v0, v1, v2, 255, box.color);
            triangle(ui.zbuf, ui.shade, ui.tint, bw, bh, v0, v2, v3, 255, box.color);
        }
    }

    ui.pDepth.assign(pixelCount, std::numeric_limits<float>::infinity());
    ui.pShade.assign(pixelCount, 0);
    ui.pTint.assign(pixelCount, {0, 0, 0});
    ui.pTeam.assign(pixelCount, {0, 0, 0});
    if (cfg.text("radar", "target_display") == "3D_Parts") {
        for (const auto& box : snap.players) {
            if (snap.orbiting) {
                for (const auto& face : kFaces) {
                    if (box.cornerOk[face[0]] && box.cornerOk[face[1]] && box.cornerOk[face[2]] && box.cornerOk[face[3]]) {
                        quad(ui.pDepth, ui.pShade, ui.pTint, bw, bh, toVert(box, face[0]), toVert(box, face[1]), toVert(box, face[2]), toVert(box, face[3]), box.color, &ui.pTeam, box.team);
                    }
                }
            } else if (box.cornerOk[2] && box.cornerOk[3] && box.cornerOk[7] && box.cornerOk[6]) {
                auto a = toVert(box, 2), b = toVert(box, 3), c = toVert(box, 7), d = toVert(box, 6);
                triangle(ui.pDepth, ui.pShade, ui.pTint, bw, bh, a, b, c, 255, box.color, &ui.pTeam, box.team);
                triangle(ui.pDepth, ui.pShade, ui.pTint, bw, bh, a, c, d, 255, box.color, &ui.pTeam, box.team);
            }
        }
    }

    ui.rDepth.assign(pixelCount, std::numeric_limits<float>::infinity());
    ui.rShade.assign(pixelCount, 0);
    ui.rTint.assign(pixelCount, {0, 0, 0});
    ui.fDepth.assign(pixelCount, std::numeric_limits<float>::infinity());
    ui.fShade.assign(pixelCount, 0);
    ui.fTint.assign(pixelCount, {0, 0, 0});
    if (!snap.orbiting) {
        for (const auto& box : snap.boxes) {
            if (!box.roof || !box.cornerOk[0] || !box.cornerOk[1] || !box.cornerOk[2] || !box.cornerOk[3])
                continue;
            auto a = toVert(box, 0), b = toVert(box, 1), c = toVert(box, 2), d = toVert(box, 3);
            triangle(ui.rDepth, ui.rShade, ui.rTint, bw, bh, a, b, c, 255, box.color);
            triangle(ui.rDepth, ui.rShade, ui.rTint, bw, bh, a, c, d, 255, box.color);
            if (box.fade) {
                triangle(ui.fDepth, ui.fShade, ui.fTint, bw, bh, a, b, c, 255, box.color);
                triangle(ui.fDepth, ui.fShade, ui.fTint, bw, bh, a, c, d, 255, box.color);
            }
        }
    }

    std::vector<uint8_t> px(pixelCount * 4, 0);
    const bool playerGlow = cfg.radar.playerGlow && cfg.text("radar", "target_display") == "3D_Parts";
    if (playerGlow) {
        ui.glowMap.assign(pixelCount, 0.0f);
        ui.glowTint.assign(pixelCount, {0, 0, 0});
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                size_t src = static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x);
                if (!ui.pShade[src])
                    continue;
                for (int dy = -4; dy <= 4; ++dy) {
                    int ny = y + dy;
                    if (ny < 0 || ny >= bh)
                        continue;
                    for (int dx = -4; dx <= 4; ++dx) {
                        int nx = x + dx;
                        if (nx < 0 || nx >= bw)
                            continue;
                        float value = std::max(0.0f, 0.55f - std::sqrt(static_cast<float>(dx * dx + dy * dy)) * 0.1f);
                        size_t dst = static_cast<size_t>(ny) * static_cast<size_t>(bw) + static_cast<size_t>(nx);
                        if (value > ui.glowMap[dst]) {
                            ui.glowMap[dst] = value;
                            ui.glowTint[dst] = ui.pTeam[src];
                        }
                    }
                }
            }
        }
    }

    auto now = std::chrono::steady_clock::now();
    float dt = std::clamp(std::chrono::duration<float>(now - ui.fadeTime).count(), 0.0f, 0.1f);
    ui.fadeTime = now;
    if (ui.lastW != bw || ui.lastH != bh) {
        ui.roofFade.assign(pixelCount, 0.0f);
        ui.lastW = bw;
        ui.lastH = bh;
    }
    float fadeMix = 1.0f - std::exp(-12.0f * dt);
    auto lit = [&](int x, int y) -> bool {
        if (x < 0 || y < 0 || x >= bw || y >= bh)
            return false;
        return ui.shade[static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x)] != 0;
    };
    for (int y = 0; y < bh; ++y) {
        for (int x = 0; x < bw; ++x) {
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x);
            size_t o = i * 4;
            if (!ui.shade[i] && !ui.rShade[i] && !ui.pShade[i]) {
                px[o] = px[o + 1] = px[o + 2] = 0;
                px[o + 3] = 0;
                continue;
            }
            bool edge = !lit(x - 1, y) || !lit(x + 1, y) || !lit(x, y - 1) || !lit(x, y + 1);
            float light = edge ? 0.48f : 0.72f + (ui.shade[i] / 255.0f) * 0.28f;
            bool roof = ui.rShade[i] && ui.rDepth[i] < ui.zbuf[i];
            bool fade = roof && ui.fShade[i] && std::abs(ui.fDepth[i] - ui.rDepth[i]) < 0.001f;
            ui.roofFade[i] += ((fade ? 1.0f : 0.0f) - ui.roofFade[i]) * fadeMix;
            float rAlpha = roof && cfg.radar.setRoofOpacity ? 1.0f - (1.0f - cfg.radar.roofOpacity / 100.0f) * ui.roofFade[i] : (roof ? 1.0f : 0.0f);
            float bAlpha = ui.shade[i] ? 1.0f : 0.0f;
            float opacity = rAlpha + bAlpha * (1.0f - rAlpha);
            for (int c = 0; c < 3; ++c) {
                float color = opacity > 0 ? (ui.rTint[i][c] * rAlpha + ui.tint[i][c] * light * bAlpha * (1.0f - rAlpha)) / opacity : 0;
                px[o + c] = static_cast<uint8_t>(std::clamp(color * 255.0f, 0.0f, 255.0f));
            }
            px[o + 3] = static_cast<uint8_t>(opacity * 255.0f + 0.5f);
        }
    }

    for (int y = 0; y < bh; ++y) {
        for (int x = 0; x < bw; ++x) {
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x);
            size_t o = i * 4;
            if (ui.pShade[i]) {
                for (int c = 0; c < 3; ++c)
                    px[o + c] = static_cast<uint8_t>(std::clamp(ui.pTint[i][c] * 0.85f + ui.pTeam[i][c] * 0.15f, 0.0f, 1.0f) * 255.0f);
                px[o + 3] = 255;
                continue;
            }
            float glow = playerGlow ? ui.glowMap[i] : 0.0f;
            if (glow > 0) {
                for (int c = 0; c < 3; ++c)
                    px[o + c] = static_cast<uint8_t>(px[o + c] * (1.0f - glow) + ui.glowTint[i][c] * 255.0f * glow);
                px[o + 3] = std::max<uint8_t>(px[o + 3], static_cast<uint8_t>(glow * 255.0f));
            }
        }
    }

    if (circle) {
        float ccx = bw * 0.5f;
        float ccy = bh * 0.5f;
        float rr = std::min(ccx, ccy) - 1.0f;
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                float dx = x + 0.5f - ccx;
                float dy = y + 0.5f - ccy;
                if (dx * dx + dy * dy > rr * rr)
                    px[(static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x)) * 4 + 3] = 0;
            }
        }
    }

    ImTextureID texture = uploadTexture(0, bw, bh, px.data());
    if (!texture)
        return;
    list->AddImage(ImTextureRef(texture), ImVec2(ox, oy), ImVec2(ox + static_cast<float>(bw), oy + static_cast<float>(bh)));

    for (const auto& blip : snap.blips) {
        if (!blip.onRadar || cfg.text("radar", "target_display") != "2D_Dot")
            continue;
        if (!std::isfinite(blip.at.x) || !std::isfinite(blip.at.y))
            continue;
        float r = blip.local ? 4.5f : 3.8f;
        float x = blip.at.x;
        float y = blip.at.y;
        if (circle) {
            float len = std::hypot(x, y);
            float max = std::max(0.0f, scale - r - 2.5f) / scale;
            if (len > max && len > 0) {
                x = x * max / len;
                y = y * max / len;
            }
        } else {
            x = std::clamp(x, -1.0f, 1.0f);
            y = std::clamp(y, -1.0f, 1.0f);
        }
        ImVec2 p(centerX + x * scale, centerY + y * scale);
        float half = panel.w * 0.5f;
        bool inside = circle
            ? ((p.x - centerX) * (p.x - centerX) + (p.y - centerY) * (p.y - centerY) <= (half - 1.0f) * (half - 1.0f))
            : (p.x >= panel.x + 1.0f && p.x <= panel.x + panel.w - 1.0f && p.y >= panel.y + 1.0f && p.y <= panel.y + panel.h - 1.0f);
        if (!inside)
            continue;
        float stem = blip.height * 14.0f;
        list->AddLine(p, ImVec2(p.x, p.y - stem), rgba(blip.color[0], blip.color[1], blip.color[2], 0.8f), 1.5f);

        list->AddCircleFilled(p, r + 1.5f, rgba(0, 0, 0, 0.85f), 16);
        list->AddCircleFilled(p, r, rgba(blip.color[0], blip.color[1], blip.color[2]), 16);
        list->AddCircle(p, r, rgba(1.0f, 1.0f, 1.0f, 0.85f), 16, 0.8f);
    }
}

}

bool radarContains(float width, float height, ImVec2 point) {
    if (!config::current().radar.enabled || frameWidth() <= 0)
        return false;
    Rect panel = radarPanel(width, height);
    if (panel.w <= 0)
        return false;
    return containsPoint(panel, point);
}

void radarDown(float width, float height, ImVec2 point) {
    if (!config::current().radar.enabled)
        return;
    if (radar::orbit()) {
        if (!radarContains(width, height, point)) {
            radar::setOrbit(false);
            return;
        }
        radar::setDragging(true);
        return;
    }
    if (radarContains(width, height, point)) {
        ui.moving = true;
        ui.moved = false;
        ui.dist = 0;
    }
}

void radarDragged(ImVec2 delta) {
    if (!config::current().radar.enabled)
        return;
    if (ui.moving) {
        ui.dist += std::hypot(delta.x, delta.y);
        ui.moved = ui.dist > 4.0f;
        if (ui.moved) {
            float maxX = std::max(0.0f, ui.bounds.w - ui.panel.w);
            float maxY = std::max(0.0f, ui.bounds.h - ui.panel.h);
            ui.panel.x = std::clamp(ui.panel.x + delta.x, 0.0f, maxX);
            ui.panel.y = std::clamp(ui.panel.y + delta.y, 0.0f, maxY);
        }
    } else if (radar::orbit() && radar::isDragging()) {
        radar::drag(delta.x, delta.y);
    }
}

void radarUp() {
    if (ui.moving) {
        ui.moving = false;
        if (ui.moved) {
            ui.right = ui.panel.x + ui.panel.w * 0.5f >= ui.bounds.w * 0.5f;
            ui.bottom = ui.panel.y + ui.panel.h * 0.5f >= ui.bounds.h * 0.5f;
        } else {
            radar::setOrbit(true);
        }
    }
    radar::setDragging(false);
}

void radarScroll(float deltaY) {
    if (!config::current().radar.enabled || deltaY == 0)
        return;
    radar::pinch(deltaY * 0.01f);
}

void radar(ImDrawList* list, float width, float height) {
    if (!list || !config::current().radar.enabled)
        return;

    radar::Snapshot snap;
    {
        auto* client = api::current();
        if (!client)
            return;
        std::lock_guard hold(client->radarLock);
        snap = client->radar;
    }

    if (frameWidth() <= 0)
        return;
    Rect panel = radarPanel(width, height);
    if (panel.w <= 0 || panel.h <= 0)
        return;

    const bool circle = config::current().text("radar", "shape") == "Circle";
    if (snap.orbiting)
        list->AddRectFilled(ImVec2(0, 0), ImVec2(width, height), rgba(0, 0, 0, 0.30f));

    ImVec2 plateCenter(panel.x + panel.w * 0.5f, panel.y + panel.h * 0.5f);
    if (circle)
        list->AddCircleFilled(plateCenter, panel.w * 0.5f, IM_COL32(0, 0, 0, 255), 72);
    else
        list->AddRectFilled(ImVec2(panel.x, panel.y), ImVec2(panel.x + panel.w, panel.y + panel.h), IM_COL32(0, 0, 0, 255));

    raster(list, width, height, panel, snap, circle);
}

}
