#include "dm.hpp"
#include "overlay/draw.hpp"
#include <cmath>
#include <string>

// Silent aim target helper: a line from the cursor to the redirected point, a
// ring around it and the target name (port of overlay/silent.mm).

namespace overlay::draw {

void silent(ImDrawList* list, float width, float height, ImVec2 mouse) {
    auto* client = api::current();
    if (!list || !client || width <= 0 || height <= 0)
        return;

    const auto& cfg = config::current();
    if (!features::on(features::Name::Aimbot) || !aimbot::silent() || !cfg.aimbot.silentHelpers)
        return;

    visual::State state{};
    if (!visual::state(memory::base(), state) || state.width <= 0 || state.height <= 0)
        return;

    bool hasPoint = false;
    visual::Vec3 point{};
    std::string name;
    {
        std::lock_guard hold(client->silentLock);
        hasPoint = client->hasSilentPoint;
        point = client->silentPoint;
        name = client->silentName;
    }
    if (!hasPoint)
        return;

    float scaleX = width / state.width;
    float scaleY = height / state.height;
    ImU32 color = parseHexColor(cfg.fovcircle.color);

    visual::Vec2 screen{};
    if (!visual::project(state, point, screen))
        return;
    if (!std::isfinite(screen.x) || !std::isfinite(screen.y))
        return;
    if (screen.x < 0 || screen.x > state.width || screen.y < 0 || screen.y > state.height)
        return;

    ImVec2 target(screen.x * scaleX, screen.y * scaleY);
    ImU32 shadow = IM_COL32(0, 0, 0, 204);

    list->AddLine(mouse, target, shadow, 3.5f);
    list->AddLine(mouse, target, color, 1.5f);

    list->AddCircle(target, 6.0f, shadow, 0, 4.0f);
    list->AddCircle(target, 6.0f, color, 0, 2.0f);

    if (name.empty())
        return;
    ImFont* font = fontMedium();
    float size = 13.0f;
    ImVec2 textSize = measure(font, size, name.c_str());
    outlined(list, font, size, ImVec2(target.x + 9.0f, target.y - textSize.y * 0.5f), rgba(0.949f, 0.933f, 1.0f), IM_COL32(0, 0, 0, 255), name.c_str());
}

}
