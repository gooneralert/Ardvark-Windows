#pragma once

#include <imgui.h>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>

// Overlay drawing helpers shared by the Win32/D3D11 overlay window
// (overlay_win.cpp) and the per-feature draw code. Sizes are the overlay
// client area in pixels; frame coordinates are Roblox viewport pixels and are
// scaled into that area by each helper.
namespace overlay::draw {

void frames(ImDrawList* list, float width, float height, ImVec2 mouse);
void fov(ImDrawList* list, float width, float height, ImVec2 mouse);
void silent(ImDrawList* list, float width, float height, ImVec2 mouse);
void radar(ImDrawList* list, float width, float height);
void pftracers(ImDrawList* list, float width, float height);

// Radar mouse controls (client-area coordinates).
bool radarContains(float width, float height, ImVec2 point);
void radarDown(float width, float height, ImVec2 point);
void radarDragged(ImVec2 delta);
void radarUp();
void radarScroll(float deltaY);

// Fonts loaded by the overlay; null when no font file was found (callers fall
// back to the ImGui default font).
ImFont* fontRegular();
ImFont* fontMedium();
// Proxima Soft Bold (Ardvark ESP name font); null when the embedded resource
// is missing (callers fall back to fontMedium()).
ImFont* fontEsp();

// Uploads an RGBA8 image into a cached overlay texture and returns its
// ImTextureID (0 on failure). slot separates independent images.
ImTextureID uploadTexture(int slot, int width, int height, const void* rgba);

inline ImU32 rgba(float r, float g, float b, float a = 1.0f) {
    return IM_COL32(static_cast<int>(r * 255.0f + 0.5f), static_cast<int>(g * 255.0f + 0.5f),
        static_cast<int>(b * 255.0f + 0.5f), static_cast<int>(a * 255.0f + 0.5f));
}

inline ImU32 withAlpha(ImU32 color, float alpha) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    c.w = alpha;
    return ImGui::ColorConvertFloat4ToU32(c);
}

// "#RRGGBB" -> opaque colour; anything else -> white (same as the mac code).
inline ImU32 parseHexColor(const std::string& color) {
    if (color.size() != 7 || color[0] != '#')
        return IM_COL32_WHITE;
    char* end = nullptr;
    auto rgb = std::strtoul(color.c_str() + 1, &end, 16);
    if (end != color.c_str() + 7)
        return IM_COL32_WHITE;
    return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, 255);
}

inline ImVec2 measure(ImFont* font, float size, const char* text) {
    if (!text || !text[0])
        return ImVec2(0.0f, 0.0f);
    if (!font)
        return ImGui::CalcTextSize(text);
    return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
}

// Text with a 1px dark outline on all eight sides.
inline void outlined(ImDrawList* list, ImFont* font, float size, ImVec2 pos, ImU32 color, ImU32 outline, const char* text) {
    if (!list || !text || !text[0])
        return;
    if (!font) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (dx || dy)
                    list->AddText(ImVec2(pos.x + (float)dx, pos.y + (float)dy), outline, text);
        list->AddText(pos, color, text);
        return;
    }
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (dx || dy)
                list->AddText(font, size, ImVec2(pos.x + (float)dx, pos.y + (float)dy), outline, text);
    list->AddText(font, size, pos, color, text);
}

}
