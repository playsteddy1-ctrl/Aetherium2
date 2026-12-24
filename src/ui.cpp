#include "ui.h"

#include "common.h"

#include "imgui.h"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>

namespace aetherium::ui {
namespace {

// ---------------------------------------------------------------------------
// Aetherium "Crimson & Silver" translucent glass palette
// ---------------------------------------------------------------------------
const ImVec4 kObsidian(0.04f, 0.04f, 0.05f, 0.50f); // Smoked Obsidian Glass
const ImVec4 kCard(0.08f, 0.08f, 0.10f, 0.44f);     // Frosted Card
const ImVec4 kBorder(0.95f, 0.96f, 0.98f, 0.16f);   // Paper-White border
const ImVec4 kCrimson(0.94f, 0.27f, 0.27f, 1.00f);  // Origami Crimson accent
const ImVec4 kSilver(0.95f, 0.96f, 0.98f, 1.00f);   // Silver-White text

const char* const kTabNames[4] = { "Performance", "PvP", "QoL", "HUD" };

ImFont* g_BodyFont = nullptr;
ImFont* g_TitleFont = nullptr;

// Embedded Aetherium logo texture; 0 until overlay.cpp uploads it.
ImTextureID g_LogoTexture = 0;
float g_LogoAspect = 4.0f / 3.0f;

// Render-thread UI state (always touched under g_ImGuiMutex).
int g_ActiveTab = 0;
bool g_TestToggle = true;
float g_ToggleAnim = 1.0f;
bool g_KeystrokesEnabled = true;
float g_KeystrokesAnim = 1.0f;
// Normalized keystrokes position: (0,0) = top-left margin, (1,1) = bottom-right margin.
ImVec2 g_KeystrokesPosNorm(1.0f, 1.0f);
float g_GlassOpacity = 0.50f;
ImVec2 g_WindowPos(0.0f, 0.0f);
bool g_WindowPosInitialized = false;
bool g_HeaderDrag = false;

ImU32 Col(const ImVec4& c, float alphaMultiplier = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, std::clamp(c.w * alphaMultiplier, 0.0f, 1.0f)));
}

ImVec2 Add(const ImVec2& a, const ImVec2& b) { return ImVec2(a.x + b.x, a.y + b.y); }
ImVec2 Sub(const ImVec2& a, const ImVec2& b) { return ImVec2(a.x - b.x, a.y - b.y); }

ImFont* BodyFont() { return g_BodyFont != nullptr ? g_BodyFont : ImGui::GetFont(); }
ImFont* TitleFont() { return g_TitleFont != nullptr ? g_TitleFont : BodyFont(); }

ImFont* TryLoadFont(const char* path, float pixelSize) {
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        return nullptr;
    }
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 1;
    config.PixelSnapH = true;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path, pixelSize, &config);
}

// Origami mark: a diamond split into a light left facet and a shaded right facet.
// Used only as a fallback if the logo texture is unavailable.
void DrawOrigamiMark(ImDrawList* dl, const ImVec2& center, float radius, ImU32 accent) {
    const ImVec2 top(center.x, center.y - radius);
    const ImVec2 right(center.x + radius * 0.82f, center.y);
    const ImVec2 bottom(center.x, center.y + radius);
    const ImVec2 left(center.x - radius * 0.82f, center.y);

    dl->AddQuadFilled(top, right, bottom, left, accent);
    dl->AddTriangleFilled(top, left, bottom, IM_COL32(255, 255, 255, 34)); // lit facet
    dl->AddTriangleFilled(top, right, bottom, IM_COL32(0, 0, 0, 48));     // shaded facet
    dl->AddLine(top, bottom, IM_COL32(255, 255, 255, 64), 1.0f);          // crease
}

// Embedded Aetherium "A" logo, centered at `center` and scaled to `height`
// (width follows the texture aspect). Falls back to the vector mark while the
// texture is not available (e.g. before the first GPU upload).
void DrawLogo(ImDrawList* dl, const ImVec2& center, float height, float alpha = 1.0f) {
    if (g_LogoTexture != 0 && height > 0.0f) {
        const float width = height * g_LogoAspect;
        const ImVec2 minPos(center.x - width * 0.5f, center.y - height * 0.5f);
        const float a = std::clamp(alpha, 0.0f, 1.0f);
        dl->AddImage(g_LogoTexture, minPos, ImVec2(minPos.x + width, minPos.y + height), ImVec2(0.0f, 0.0f),
                     ImVec2(1.0f, 1.0f), IM_COL32(255, 255, 255, static_cast<int>(a * 255.0f + 0.5f)));
        return;
    }
    DrawOrigamiMark(dl, center, height * 0.38f, Col(kCrimson, alpha));
}

// ---------------------------------------------------------------------------
// Keystrokes HUD widget
// ---------------------------------------------------------------------------

bool IsKeyDown(int virtualKey) {
    return (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
}

void DrawKeyBox(ImDrawList* dl, ImFont* font, const ImVec2& minPos, const ImVec2& maxPos, const char* label,
                bool pressed) {
    const float rounding = 9.0f;
    const ImU32 fill = pressed ? Col(ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.76f))
                               : Col(ImVec4(0.04f, 0.04f, 0.05f, 0.58f));
    const ImU32 border = pressed ? Col(ImVec4(1.0f, 0.56f, 0.56f, 0.85f)) : Col(kBorder, 0.90f);

    dl->AddRectFilled(minPos, maxPos, fill, rounding);
    dl->AddRectFilled(Add(minPos, ImVec2(1.0f, 1.0f)),
                      ImVec2(maxPos.x - 1.0f, minPos.y + (maxPos.y - minPos.y) * 0.45f),
                      pressed ? IM_COL32(255, 255, 255, 24) : IM_COL32(255, 255, 255, 7), rounding,
                      ImDrawFlags_RoundCornersTop);
    dl->AddRect(minPos, maxPos, border, rounding, 0, 1.0f);

    const ImVec2 textSize = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, label);
    const ImVec2 textPos(minPos.x + (maxPos.x - minPos.x - textSize.x) * 0.5f,
                         minPos.y + (maxPos.y - minPos.y - textSize.y) * 0.5f - 0.5f);
    dl->AddText(font, font->FontSize, textPos,
                pressed ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.82f)), label);
}

// Keystrokes module: W on top, A S D in the middle, Shift + Space on the bottom
// row. Defaults to the bottom-right corner; while the ClickGUI is open the
// widget can be dragged anywhere on screen. The position is stored normalized
// so it scales with resolution / fullscreen changes.
void DrawKeystrokes(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < 180.0f || io.DisplaySize.y < 180.0f) {
        return;
    }

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* font = BodyFont();

    const float keySize = 42.0f;
    const float gap = 6.0f;
    const float totalW = keySize * 3.0f + gap * 2.0f; // 138
    const float totalH = keySize * 3.0f + gap * 2.0f; // 138
    const float margin = 22.0f;

    const float rangeX = std::max(0.0f, io.DisplaySize.x - margin * 2.0f - totalW);
    const float rangeY = std::max(0.0f, io.DisplaySize.y - margin * 2.0f - totalH);
    ImVec2 pos(margin + std::clamp(g_KeystrokesPosNorm.x, 0.0f, 1.0f) * rangeX,
               margin + std::clamp(g_KeystrokesPosNorm.y, 0.0f, 1.0f) * rangeY);
    if (rangeX <= 0.0f) {
        pos.x = 0.0f;
    }
    if (rangeY <= 0.0f) {
        pos.y = 0.0f;
    }

    if (menuOpen) {
        // Cursor is free while the ClickGUI is open, so the widget becomes a
        // draggable window. Created before the ClickGUI so the ClickGUI stays on
        // top when they overlap.
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(ImVec2(totalW, totalH));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        const ImGuiWindowFlags dragFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                                           ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                           ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("##KeystrokesDrag", nullptr, dragFlags)) {
            ImGui::SetCursorScreenPos(pos);
            ImGui::InvisibleButton("##keystrokes_drag", ImVec2(totalW, totalH));
            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();
            if (hovered || active) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
            if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const float newX = pos.x + io.MouseDelta.x;
                const float newY = pos.y + io.MouseDelta.y;
                if (rangeX > 0.0f) {
                    g_KeystrokesPosNorm.x = std::clamp((newX - margin) / rangeX, 0.0f, 1.0f);
                    pos.x = margin + g_KeystrokesPosNorm.x * rangeX;
                }
                if (rangeY > 0.0f) {
                    g_KeystrokesPosNorm.y = std::clamp((newY - margin) / rangeY, 0.0f, 1.0f);
                    pos.y = margin + g_KeystrokesPosNorm.y * rangeY;
                }
            }
            if (hovered || active) {
                ImDrawList* dragDl = ImGui::GetWindowDrawList();
                dragDl->AddRect(pos, ImVec2(pos.x + totalW, pos.y + totalH), Col(kCrimson, 0.90f), 12.0f, 0, 1.5f);
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    const float x0 = pos.x;
    const float y0 = pos.y;

    const bool wDown = IsKeyDown('W');
    const bool aDown = IsKeyDown('A');
    const bool sDown = IsKeyDown('S');
    const bool dDown = IsKeyDown('D');
    const bool shiftDown = IsKeyDown(VK_LSHIFT) || IsKeyDown(VK_RSHIFT);
    const bool spaceDown = IsKeyDown(VK_SPACE);

    // Row 1: W centered above S.
    const float wX = x0 + keySize + gap;
    DrawKeyBox(dl, font, ImVec2(wX, y0), ImVec2(wX + keySize, y0 + keySize), "W", wDown);

    // Row 2: A S D.
    const float row1Y = y0 + keySize + gap;
    DrawKeyBox(dl, font, ImVec2(x0, row1Y), ImVec2(x0 + keySize, row1Y + keySize), "A", aDown);
    DrawKeyBox(dl, font, ImVec2(x0 + keySize + gap, row1Y), ImVec2(x0 + keySize * 2.0f + gap, row1Y + keySize), "S",
               sDown);
    DrawKeyBox(dl, font, ImVec2(x0 + (keySize + gap) * 2.0f, row1Y),
               ImVec2(x0 + (keySize + gap) * 2.0f + keySize, row1Y + keySize), "D", dDown);

    // Row 3: Shift + Space.
    const float row2Y = row1Y + keySize + gap;
    const float shiftW = 58.0f;
    const float spaceW = totalW - shiftW - gap; // 74
    DrawKeyBox(dl, font, ImVec2(x0, row2Y), ImVec2(x0 + shiftW, row2Y + keySize), "Shift", shiftDown);
    DrawKeyBox(dl, font, ImVec2(x0 + shiftW + gap, row2Y), ImVec2(x0 + totalW, row2Y + keySize), "Space", spaceDown);
}

// Small translucent pill shown for the first 8 seconds after injection.
void DrawPillBadge(ULONGLONG injectTickMs, ULONGLONG durationMs) {
    const ULONGLONG now = GetTickCount64();
    if (now < injectTickMs) {
        return;
    }
    const double elapsed = static_cast<double>(now - injectTickMs) / 1000.0;
    const double total = static_cast<double>(durationMs) / 1000.0;
    if (elapsed >= total) {
        return;
    }

    const double fadeStart = total - 0.75;
    float alpha = 1.0f;
    if (elapsed > fadeStart) {
        alpha = static_cast<float>(std::clamp((total - elapsed) / (total - fadeStart), 0.0, 1.0));
    }

    ImFont* font = BodyFont();
    const char* label = "Aetherium Client [Press L]";
    const float fontSize = font->FontSize;
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);

    const float padX = 14.0f;
    const float padY = 8.0f;
    const float markH = 20.0f;
    const float markW = markH * g_LogoAspect;
    const float gap = 8.0f;
    const float width = padX + markW + gap + textSize.x + padX;
    const float height = textSize.y + padY * 2.0f;
    const ImVec2 minPos(16.0f, 16.0f);
    const ImVec2 maxPos(minPos.x + width, minPos.y + height);
    const float rounding = height * 0.5f;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 bg = IM_COL32(10, 10, 13, static_cast<int>(0.64f * 255.0f * alpha + 0.5f));
    const ImU32 border = IM_COL32(242, 245, 250, static_cast<int>(kBorder.w * 255.0f * alpha + 0.5f));
    const ImU32 textCol = IM_COL32(242, 245, 250, static_cast<int>(255.0f * alpha + 0.5f));

    dl->AddRectFilled(minPos, maxPos, bg, rounding);
    dl->AddRect(minPos, maxPos, border, rounding, 0, 1.0f);

    const ImVec2 markCenter(minPos.x + padX + markW * 0.5f, minPos.y + height * 0.5f);
    DrawLogo(dl, markCenter, markH, alpha);

    dl->AddText(font, fontSize, ImVec2(minPos.x + padX + markW + gap, minPos.y + padY), textCol, label);
}

// ---------------------------------------------------------------------------
// Custom widgets
// ---------------------------------------------------------------------------

bool ToggleSwitch(const char* id, bool* value, float* animation) {
    const float width = 52.0f;
    const float height = 28.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const bool clicked = ImGui::IsItemClicked();
    if (clicked) {
        *value = !*value;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    const float target = *value ? 1.0f : 0.0f;
    *animation += (target - *animation) * std::min(1.0f, dt * 22.0f);
    const float t = std::clamp(*animation, 0.0f, 1.0f);
    auto mix = [](float a, float b, float k) { return a + (b - a) * k; };

    const ImVec4 offCol = (hovered || held) ? ImVec4(0.24f, 0.24f, 0.29f, 0.82f) : ImVec4(0.18f, 0.18f, 0.22f, 0.74f);
    const ImVec4 onCol = (hovered || held) ? ImVec4(1.00f, 0.34f, 0.34f, 1.00f) : kCrimson;
    const ImVec4 track(mix(offCol.x, onCol.x, t), mix(offCol.y, onCol.y, t), mix(offCol.z, onCol.z, t),
                       mix(offCol.w, onCol.w, t));

    const float radius = height * 0.5f;
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), Col(track), radius);
    dl->AddRect(p, ImVec2(p.x + width, p.y + height), Col(kBorder, (hovered || held) ? 1.8f : 1.0f), radius, 0, 1.0f);

    const float knobRadius = radius - 3.0f;
    const float knobX = mix(p.x + radius, p.x + width - radius, t);
    const float knobY = p.y + radius;
    dl->AddCircleFilled(ImVec2(knobX, knobY + 1.0f), knobRadius, IM_COL32(0, 0, 0, 46), 24);
    dl->AddCircleFilled(ImVec2(knobX, knobY), knobRadius, IM_COL32(242, 245, 250, 255), 24);
    dl->AddCircle(ImVec2(knobX, knobY), knobRadius, IM_COL32(0, 0, 0, 28), 24, 1.0f);
    return clicked;
}

bool TabButton(const char* label, bool active, const ImVec2& size) {
    ImGui::PushID(label);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton("##tab", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    ImU32 fill = 0;
    ImU32 border = 0;
    ImU32 textCol = 0;
    if (active) {
        fill = Col(kCrimson);
        border = Col(ImVec4(1.0f, 0.48f, 0.48f, 0.55f));
        textCol = Col(kSilver);
    } else if (hovered) {
        fill = Col(ImVec4(0.16f, 0.16f, 0.19f, 0.62f));
        border = Col(kBorder, 1.8f);
        textCol = Col(kSilver);
    } else {
        fill = Col(kCard);
        border = Col(kBorder);
        textCol = Col(ImVec4(0.95f, 0.96f, 0.98f, 0.70f));
    }

    dl->AddRectFilled(p, Add(p, size), fill, 9.0f);
    dl->AddRect(p, Add(p, size), border, 9.0f, 0, 1.0f);

    ImFont* font = BodyFont();
    const ImVec2 textSize = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, label);
    const ImVec2 textPos(p.x + (size.x - textSize.x) * 0.5f, p.y + (size.y - textSize.y) * 0.5f - 0.5f);
    dl->AddText(font, font->FontSize, textPos, textCol, label);

    ImGui::PopID();
    return pressed;
}

void DrawRowBackground(ImDrawList* dl, const ImVec2& p, float width, float height) {
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), Col(ImVec4(0.04f, 0.04f, 0.05f, 0.42f)), 10.0f);
    dl->AddRect(p, ImVec2(p.x + width, p.y + height), Col(kBorder, 0.80f), 10.0f, 0, 1.0f);
}

// ---------------------------------------------------------------------------
// Card contents
// ---------------------------------------------------------------------------

void DrawEyebrowAndHeading(const ImVec2& origin, const char* eyebrow, const char* heading, const char* subtitle) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    ImFont* title = TitleFont();

    dl->AddText(body, body->FontSize, origin, Col(ImVec4(0.95f, 0.96f, 0.98f, 0.48f)), eyebrow);
    dl->AddText(title, title->FontSize, ImVec2(origin.x, origin.y + 30.0f), Col(kSilver), heading);
    dl->AddText(body, body->FontSize, ImVec2(origin.x, origin.y + 60.0f), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.56f)), subtitle);
}

void DrawPerformanceTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;

    DrawEyebrowAndHeading(origin, "PERFORMANCE  /  INPUT VALIDATION", "Test Controls",
                          "Toggle the switch and drag the slider to confirm the ClickGUI receives input.");

    // ---- Row 1: interactive toggle -----------------------------------------
    const float row1Y = y + 96.0f;
    const float row1H = 70.0f;
    DrawRowBackground(dl, ImVec2(x, row1Y), width, row1H);
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, row1Y + 12.0f), Col(kSilver), "Test Toggle");
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, row1Y + 37.0f), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.50f)),
                "Flip the switch to confirm clicks register.");

    const float switchW = 52.0f;
    const float switchH = 28.0f;
    const float switchX = x + width - 16.0f - switchW;
    const float switchY = row1Y + (row1H - switchH) * 0.5f;
    const char* stateLabel = g_TestToggle ? "Active" : "Disabled";
    const ImVec2 stateSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, stateLabel);
    dl->AddText(body, body->FontSize, ImVec2(switchX - 12.0f - stateSize.x, row1Y + (row1H - stateSize.y) * 0.5f),
                g_TestToggle ? Col(kCrimson) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.45f)), stateLabel);

    ImGui::SetCursorScreenPos(ImVec2(switchX, switchY));
    ToggleSwitch("##test_toggle", &g_TestToggle, &g_ToggleAnim);

    // ---- Row 2: interactive slider (drives the smoked-glass opacity) --------
    const float row2Y = row1Y + row1H + 12.0f;
    const float row2H = 96.0f;
    DrawRowBackground(dl, ImVec2(x, row2Y), width, row2H);
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, row2Y + 12.0f), Col(kSilver), "Glass Opacity");
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, row2Y + 37.0f), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.50f)),
                "Drag to tune the smoked-glass tint in real time.");

    ImGui::SetCursorScreenPos(ImVec2(x + 16.0f, row2Y + 60.0f));
    ImGui::SetNextItemWidth(width - 32.0f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.04f, 0.04f, 0.05f, 0.62f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.10f, 0.10f, 0.13f, 0.70f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.13f, 0.13f, 0.16f, 0.78f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, kCrimson);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(1.00f, 0.40f, 0.40f, 1.00f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
    ImGui::SliderFloat("##glass_opacity", &g_GlassOpacity, 0.25f, 0.80f, "%.2f");
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);

    // Live percentage readout, right-aligned in the row header (drawn after the
    // slider so it reflects the value from this very frame).
    char percent[16] = {};
    std::snprintf(percent, sizeof(percent), "%d%%", static_cast<int>(g_GlassOpacity * 100.0f + 0.5f));
    const ImVec2 percentSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, percent);
    dl->AddText(body, body->FontSize, ImVec2(x + width - 16.0f - percentSize.x, row2Y + 12.0f),
                Col(ImVec4(0.95f, 0.96f, 0.98f, 0.62f)), percent);
}

void DrawHudTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;

    DrawEyebrowAndHeading(origin, "HUD  /  ON-SCREEN DISPLAY", "HUD Modules",
                          "Toggle widgets that render over the game.");

    // ---- Module row: Keystrokes --------------------------------------------
    const float rowY = y + 96.0f;
    const float rowH = 70.0f;
    DrawRowBackground(dl, ImVec2(x, rowY), width, rowH);
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, rowY + 12.0f), Col(kSilver), "Keystrokes");
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, rowY + 37.0f), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.50f)),
                "Show WASD, Shift and Space presses on screen.");

    const float switchW = 52.0f;
    const float switchH = 28.0f;
    const float switchX = x + width - 16.0f - switchW;
    const float switchY = rowY + (rowH - switchH) * 0.5f;
    const char* stateLabel = g_KeystrokesEnabled ? "Active" : "Disabled";
    const ImVec2 stateSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, stateLabel);
    dl->AddText(body, body->FontSize, ImVec2(switchX - 12.0f - stateSize.x, rowY + (rowH - stateSize.y) * 0.5f),
                g_KeystrokesEnabled ? Col(kCrimson) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.45f)), stateLabel);

    ImGui::SetCursorScreenPos(ImVec2(switchX, switchY));
    ToggleSwitch("##keystrokes_toggle", &g_KeystrokesEnabled, &g_KeystrokesAnim);

    // ---- Info card ----------------------------------------------------------
    const float infoY = rowY + rowH + 12.0f;
    const float infoH = 96.0f;
    DrawRowBackground(dl, ImVec2(x, infoY), width, infoH);
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, infoY + 12.0f), Col(kSilver), "Layout");
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, infoY + 37.0f), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.50f)),
                "W on top, A S D below, Shift + Space on the bottom row.");
    dl->AddText(body, body->FontSize, ImVec2(x + 16.0f, infoY + 64.0f), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.50f)),
                "Open with L and drag the widget anywhere on screen.");
}

void DrawPlaceholderTab(const char* eyebrow, const char* heading, const char* subtitle) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;

    DrawEyebrowAndHeading(origin, eyebrow, heading, subtitle);

    const ImVec2 panelMin(origin.x, origin.y + 98.0f);
    const ImVec2 panelMax(origin.x + width, origin.y + 98.0f + 150.0f);
    dl->AddRectFilled(panelMin, panelMax, Col(ImVec4(0.04f, 0.04f, 0.05f, 0.34f)), 10.0f);
    dl->AddRect(panelMin, panelMax, Col(kBorder, 0.85f), 10.0f, 0, 1.0f);

    const float centerX = (panelMin.x + panelMax.x) * 0.5f;
    DrawLogo(dl, ImVec2(centerX, panelMin.y + 34.0f), 32.0f);

    const char* line1 = "Module slot reserved";
    const char* line2 = "This tab is live - modules will be added here one by one.";
    const ImVec2 size1 = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, line1);
    const ImVec2 size2 = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, line2);
    dl->AddText(body, body->FontSize, ImVec2(centerX - size1.x * 0.5f, panelMin.y + 72.0f), Col(kSilver), line1);
    dl->AddText(body, body->FontSize, ImVec2(centerX - size2.x * 0.5f, panelMin.y + 100.0f),
                Col(ImVec4(0.95f, 0.96f, 0.98f, 0.52f)), line2);
}

// ---------------------------------------------------------------------------
// ClickGUI window
// ---------------------------------------------------------------------------

bool DrawClickGui() {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 winSize(640.0f, 470.0f);

    // Apply header dragging at the start of the frame (before Begin) so the
    // window background, clip rect and contents always agree with its position.
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        g_HeaderDrag = false;
    } else if (g_HeaderDrag) {
        g_WindowPos.x += io.MouseDelta.x;
        g_WindowPos.y += io.MouseDelta.y;
    }

    if (!g_WindowPosInitialized) {
        g_WindowPos = ImVec2((io.DisplaySize.x - winSize.x) * 0.5f, (io.DisplaySize.y - winSize.y) * 0.5f);
        g_WindowPosInitialized = true;
    }
    g_WindowPos.x = std::clamp(g_WindowPos.x, 0.0f, std::max(0.0f, io.DisplaySize.x - winSize.x));
    g_WindowPos.y = std::clamp(g_WindowPos.y, 0.0f, std::max(0.0f, io.DisplaySize.y - winSize.y));

    ImGui::SetNextWindowPos(g_WindowPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(winSize, ImGuiCond_Always);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoNav;

    bool wantClose = false;
    if (ImGui::Begin("##AetheriumClickGui", nullptr, flags)) {
        const ImVec2 wp = ImGui::GetWindowPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImFont* body = BodyFont();
        ImFont* title = TitleFont();

        const float pad = 18.0f;
        const float headerH = 60.0f;
        const float tabGap = 8.0f;
        const float tabH = 36.0f;
        const float tabsY = headerH + 4.0f;
        const float cardY = tabsY + tabH + 12.0f;
        const float cardX = pad;
        const float cardW = winSize.x - pad * 2.0f;
        const float cardH = winSize.y - cardY - 40.0f;

        // ---- Glass body + crisp 1px paper-white border ----------------------
        // NoBackground is set on the window so every pixel here uses the exact
        // Aetherium palette and the opacity slider takes effect immediately.
        const float glassAlpha = std::clamp(g_GlassOpacity, 0.05f, 1.0f);
        const ImVec2 winMax = Add(wp, winSize);
        dl->AddRectFilled(wp, winMax, Col(ImVec4(kObsidian.x, kObsidian.y, kObsidian.z, glassAlpha)), 12.0f);
        dl->AddRectFilled(Add(wp, ImVec2(1.0f, 1.0f)), Sub(winMax, ImVec2(1.0f, 1.0f)), IM_COL32(255, 255, 255, 5), 11.0f);
        dl->AddRect(wp, winMax, Col(kBorder), 12.0f, 0, 1.0f);
        dl->AddLine(Add(wp, ImVec2(18.0f, 1.0f)), Add(wp, ImVec2(winSize.x - 18.0f, 1.0f)), IM_COL32(255, 255, 255, 22), 1.0f);

        // ---- Header ----------------------------------------------------------
        const ImVec2 titleSize = title->CalcTextSizeA(title->FontSize, FLT_MAX, 0.0f, "AETHERIUM");
        const ImVec2 clientSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, "CLIENT");
        const float headerLogoH = 30.0f;
        const float headerLogoW = headerLogoH * g_LogoAspect;
        DrawLogo(dl, ImVec2(wp.x + pad + headerLogoW * 0.5f, wp.y + headerH * 0.5f), headerLogoH);

        const float titleX = wp.x + pad + headerLogoW + 10.0f;
        dl->AddText(title, title->FontSize, ImVec2(titleX, wp.y + (headerH - titleSize.y) * 0.5f - 1.0f), Col(kSilver), "AETHERIUM");
        dl->AddText(body, body->FontSize, ImVec2(titleX + titleSize.x + 9.0f, wp.y + (headerH - clientSize.y) * 0.5f + 1.5f),
                    Col(ImVec4(0.95f, 0.96f, 0.98f, 0.50f)), "CLIENT");

        const char* hintKey = "L";
        const char* hintRest = "  Toggle";
        const ImVec2 keySize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, hintKey);
        const ImVec2 restSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, hintRest);
        const ImVec2 hintSize(keySize.x + restSize.x + 24.0f, 28.0f);
        const float closeSize = 28.0f;
        const float closeX = wp.x + winSize.x - pad - closeSize;
        const float closeY = wp.y + (headerH - closeSize) * 0.5f;
        const float hintX = closeX - 8.0f - hintSize.x;
        const float hintY = wp.y + (headerH - hintSize.y) * 0.5f;

        // Invisible drag handle covering the empty part of the header.
        ImGui::SetCursorScreenPos(ImVec2(wp.x + 6.0f, wp.y + 4.0f));
        ImGui::InvisibleButton("##header_drag", ImVec2(std::max(1.0f, hintX - 8.0f - (wp.x + 6.0f)), headerH - 8.0f));
        if (ImGui::IsItemActivated()) {
            g_HeaderDrag = true;
        }

        // "L  Toggle" hint chip.
        dl->AddRectFilled(ImVec2(hintX, hintY), ImVec2(hintX + hintSize.x, hintY + hintSize.y),
                          Col(ImVec4(kCard.x, kCard.y, kCard.z, 0.60f)), 8.0f);
        dl->AddRect(ImVec2(hintX, hintY), ImVec2(hintX + hintSize.x, hintY + hintSize.y), Col(kBorder), 8.0f, 0, 1.0f);
        const float hintTextY = hintY + (hintSize.y - keySize.y) * 0.5f;
        dl->AddText(body, body->FontSize, ImVec2(hintX + 12.0f, hintTextY), Col(kCrimson), hintKey);
        dl->AddText(body, body->FontSize, ImVec2(hintX + 12.0f + keySize.x, hintTextY),
                    Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f)), hintRest);

        // Close button.
        ImGui::SetCursorScreenPos(ImVec2(closeX, closeY));
        const bool closeClicked = ImGui::InvisibleButton("##close", ImVec2(closeSize, closeSize));
        const bool closeHovered = ImGui::IsItemHovered();
        const bool closeHeld = ImGui::IsItemActive();
        const ImVec2 closeMin(closeX, closeY);
        const ImVec2 closeMax(closeX + closeSize, closeY + closeSize);
        const ImU32 closeFill = (closeHovered || closeHeld) ? Col(kCrimson, closeHeld ? 1.0f : 0.86f)
                                                            : Col(ImVec4(kCard.x, kCard.y, kCard.z, 0.60f));
        dl->AddRectFilled(closeMin, closeMax, closeFill, 8.0f);
        dl->AddRect(closeMin, closeMax, closeHovered ? Col(ImVec4(1.0f, 0.52f, 0.52f, 0.55f)) : Col(kBorder), 8.0f, 0, 1.0f);
        const ImU32 xColor = closeHovered ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f));
        dl->AddLine(Add(closeMin, ImVec2(9.5f, 9.5f)), Sub(closeMax, ImVec2(9.5f, 9.5f)), xColor, 1.6f);
        dl->AddLine(ImVec2(closeMax.x - 9.5f, closeMin.y + 9.5f), ImVec2(closeMin.x + 9.5f, closeMax.y - 9.5f), xColor, 1.6f);
        if (closeClicked) {
            wantClose = true;
        }

        // Thin divider below the header.
        dl->AddLine(ImVec2(wp.x + pad, wp.y + headerH), ImVec2(wp.x + winSize.x - pad, wp.y + headerH), Col(kBorder), 1.0f);

        // ---- Category tabs ---------------------------------------------------
        const float tabsX = wp.x + pad;
        const float tabW = (winSize.x - pad * 2.0f - tabGap * 3.0f) / 4.0f;
        for (int i = 0; i < 4; ++i) {
            ImGui::SetCursorScreenPos(ImVec2(tabsX + static_cast<float>(i) * (tabW + tabGap), wp.y + tabsY));
            if (TabButton(kTabNames[i], g_ActiveTab == i, ImVec2(tabW, tabH))) {
                g_ActiveTab = i;
            }
        }

        // ---- Frosted content card --------------------------------------------
        ImGui::SetCursorScreenPos(ImVec2(wp.x + cardX, wp.y + cardY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 18.0f));
        if (ImGui::BeginChild("##content_card", ImVec2(cardW, cardH), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav)) {
            switch (g_ActiveTab) {
            case 0:
                DrawPerformanceTab();
                break;
            case 1:
                DrawPlaceholderTab("PVP  /  COMBAT MODULES", "PvP", "PvP modules will live here.");
                break;
            case 2:
                DrawPlaceholderTab("QOL  /  QUALITY OF LIFE", "QoL", "Convenience modules will live here.");
                break;
            case 3:
                DrawHudTab();
                break;
            default:
                break;
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        // ---- Footer ----------------------------------------------------------
        const float footerY = wp.y + cardY + cardH + 9.0f;
        const ImVec4 footerCol(0.95f, 0.96f, 0.98f, 0.40f);
        dl->AddText(body, body->FontSize, ImVec2(wp.x + pad, footerY), Col(footerCol),
                    "Aetherium Client  |  Native DirectX 12  |  v0.1.0");
        const char* closeHint = "Press L to close";
        const ImVec2 closeHintSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, closeHint);
        dl->AddText(body, body->FontSize, ImVec2(wp.x + winSize.x - pad - closeHintSize.x, footerY), Col(footerCol), closeHint);
    }
    ImGui::End();
    return wantClose;
}

} // namespace

void LoadFonts() {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;

    ImFont* body = TryLoadFont("C:\\Windows\\Fonts\\segoeui.ttf", 17.0f);
    if (body == nullptr) {
        body = atlas->AddFontDefault();
    }
    ImFont* title = TryLoadFont("C:\\Windows\\Fonts\\seguisb.ttf", 21.0f);
    if (title == nullptr) {
        title = TryLoadFont("C:\\Windows\\Fonts\\segoeui.ttf", 21.0f);
    }
    if (title == nullptr) {
        title = atlas->AddFontDefault();
    }
    g_BodyFont = body;
    g_TitleFont = title != nullptr ? title : body;
}

void SetLogoTexture(std::uint64_t textureId, float aspect) {
    g_LogoTexture = static_cast<ImTextureID>(textureId);
    g_LogoAspect = aspect > 0.0f ? aspect : (4.0f / 3.0f);
}

void ApplyTheme() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowRounding = 12.0f;
    style.ChildRounding = 10.0f;
    style.FrameRounding = 8.0f;
    style.PopupRounding = 10.0f;
    style.ScrollbarRounding = 9.0f;
    style.GrabRounding = 8.0f;
    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.PopupBorderSize = 1.0f;
    style.WindowPadding = ImVec2(18.0f, 18.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(10.0f, 10.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 8.0f);
    style.ScrollbarSize = 10.0f;
    style.GrabMinSize = 12.0f;
    style.AntiAliasedLines = true;
    style.AntiAliasedLinesUseTex = true;
    style.AntiAliasedFill = true;
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = kSilver;
    colors[ImGuiCol_TextDisabled] = ImVec4(0.95f, 0.96f, 0.98f, 0.45f);
    colors[ImGuiCol_WindowBg] = kObsidian;
    colors[ImGuiCol_ChildBg] = kCard;
    colors[ImGuiCol_PopupBg] = ImVec4(0.05f, 0.05f, 0.07f, 0.90f);
    colors[ImGuiCol_Border] = kBorder;
    colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.04f, 0.04f, 0.05f, 0.60f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.12f, 0.12f, 0.15f, 0.66f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.16f, 0.16f, 0.20f, 0.74f);
    colors[ImGuiCol_TitleBg] = kObsidian;
    colors[ImGuiCol_TitleBgActive] = kObsidian;
    colors[ImGuiCol_TitleBgCollapsed] = kObsidian;
    colors[ImGuiCol_MenuBarBg] = kCard;
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.04f, 0.04f, 0.05f, 0.25f);
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.95f, 0.96f, 0.98f, 0.22f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.95f, 0.96f, 0.98f, 0.34f);
    colors[ImGuiCol_ScrollbarGrabActive] = kCrimson;
    colors[ImGuiCol_CheckMark] = kCrimson;
    colors[ImGuiCol_SliderGrab] = kCrimson;
    colors[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, 0.38f, 0.38f, 1.0f);
    colors[ImGuiCol_Button] = ImVec4(kCard.x, kCard.y, kCard.z, 0.62f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.34f);
    colors[ImGuiCol_ButtonActive] = kCrimson;
    colors[ImGuiCol_Header] = ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.30f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.38f);
    colors[ImGuiCol_HeaderActive] = kCrimson;
    colors[ImGuiCol_Separator] = kBorder;
    colors[ImGuiCol_SeparatorHovered] = kCrimson;
    colors[ImGuiCol_SeparatorActive] = kCrimson;
    colors[ImGuiCol_ResizeGrip] = ImVec4(kBorder.x, kBorder.y, kBorder.z, 0.10f);
    colors[ImGuiCol_ResizeGripHovered] = kCrimson;
    colors[ImGuiCol_ResizeGripActive] = kCrimson;
    colors[ImGuiCol_TableHeaderBg] = kCard;
    colors[ImGuiCol_TableBorderStrong] = kBorder;
    colors[ImGuiCol_TableBorderLight] = kBorder;
    colors[ImGuiCol_TextSelectedBg] = ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.35f);
    colors[ImGuiCol_DragDropTarget] = kCrimson;
    colors[ImGuiCol_NavCursor] = kCrimson;
}

bool DrawFrame(bool menuOpen, ULONGLONG injectTickMs, ULONGLONG badgeDurationMs) {
    DrawPillBadge(injectTickMs, badgeDurationMs);
    if (g_KeystrokesEnabled) {
        DrawKeystrokes(menuOpen);
    }
    if (!menuOpen) {
        g_HeaderDrag = false;
        return false;
    }
    return DrawClickGui();
}

} // namespace aetherium::ui
