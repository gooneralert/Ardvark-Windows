#include "dm.hpp"
#include "overlay/draw.hpp"
#include <algorithm>
#include <cmath>

extern "C" float frameWidth(void);
extern "C" float frameHeight(void);

// Aim FOV circle (port of fovcircle/fov.mm).

namespace overlay::draw {

void fov(ImDrawList* list, float width, float height, ImVec2 mouse) {
    const auto& cfg = config::current();
    if (!list || !cfg.fovcircle.enabled)
        return;

    float fw = frameWidth();
    float fh = frameHeight();
    if (fw <= 0 || fh <= 0 || width <= 0 || height <= 0)
        return;

    float rx = cfg.fovcircle.radius * width / fw;
    float ry = cfg.fovcircle.radius * height / fh;
    float radius = 0.5f * (rx + ry);
    if (!(radius > 0.5f) || !std::isfinite(radius))
        return;

    // Silent aim picks around the cursor, so the circle follows the cursor
    // there too. Other aimbot modes aim around the screen centre.
    bool silent = features::on(features::Name::Aimbot) && aimbot::silent();
    ImVec2 center = silent ? mouse : ImVec2(width * 0.5f, height * 0.5f);
    ImU32 color = parseHexColor(cfg.fovcircle.color);

    if (cfg.fovcircle.fill) {
        float alpha = 1.0f - std::clamp(cfg.fovcircle.fillTransparency, 0.0f, 100.0f) / 100.0f;
        list->AddCircleFilled(center, radius, withAlpha(color, alpha), 96);
    }
    float thickness = std::max(cfg.fovcircle.thickness, 0.5f);
    list->AddCircle(center, radius, IM_COL32(0, 0, 0, 204), 96, thickness + 2.0f);
    list->AddCircle(center, radius, color, 96, thickness);
}

}
