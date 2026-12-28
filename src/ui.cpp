#include "ui.h"

#include "common.h"
#include "input.h"
#include "mc/module.h"
#include "mc/modules/modules.h"

#include "imgui.h"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>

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

float g_UiScale = 1.0f;

float Px(float value) { return value * g_UiScale; }
ImVec2 Px2(float x, float y) { return ImVec2(x * g_UiScale, y * g_UiScale); }

ImFont* g_BodyFont = nullptr;
ImFont* g_TitleFont = nullptr;
ImFont* g_ValueFont = nullptr;

// Embedded Aetherium logo texture; 0 until overlay.cpp uploads it.
ImTextureID g_LogoTexture = 0;
float g_LogoAspect = 4.0f / 3.0f;

// Render-thread UI state (always touched under g_ImGuiMutex).
int g_ActiveTab = 0;
bool g_TestToggle = true;
float g_ToggleAnim = 1.0f;
bool g_KeystrokesEnabled = true;
float g_KeystrokesAnim = 1.0f;
bool g_CpsEnabled = true;
float g_CpsAnim = 1.0f;
bool g_FpsEnabled = true;
float g_FpsAnim = 1.0f;
bool g_ArmourEnabled = true;
float g_ArmourAnim = 1.0f;
// Normalized HUD widget positions: (0,0) = top-left margin, (1,1) = bottom-right margin.
ImVec2 g_KeystrokesPosNorm(1.0f, 1.0f);
ImVec2 g_CpsPosNorm(1.0f, 0.20f);
ImVec2 g_FpsPosNorm(1.0f, 0.0f);
ImVec2 g_ArmourPosNorm(1.0f, 0.40f);
// Armour HUD slot data (helmet, chestplate, leggings, boots). Filled every
// frame from real Bedrock memory by overlay.cpp via ui::SetArmourHudState().
// Absent slots render as a dim "--" row; there are no fake defaults.
ArmourHudSlot g_ArmourSlots[4];
int g_ArmourOffhandKind = 0;
int g_ArmourPotionCount = 0;
int g_ArmourArrowCount = 0;
bool g_ArmourAtlasReady = false;
std::vector<ArmourSpriteCommand> g_ArmourSprites;
ImVec2 g_CoordsPosNorm(0.0f, 0.0f);
ImVec2 g_PingPosNorm(0.0f, 0.14f);
float g_ZoomAnim = 0.0f;
float g_FreelookAnim = 0.0f;
float g_SprintAnim = 0.0f;
float g_PingCoordsAnim = 0.0f;
// Live HUD metrics sampled once per rendered frame in DrawFrame().
int g_DisplayFps = 0;
int g_CpsLeft = 0;
int g_CpsRight = 0;
int g_CpsTotal = 0;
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
ImFont* ValueFont() { return g_ValueFont != nullptr ? g_ValueFont : TitleFont(); }

ImFont* TryLoadFont(const char* path, float basePixelSize) {
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        return nullptr;
    }
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 1;
    config.PixelSnapH = true;
    config.RasterizerDensity = 1.0f;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path, Px(basePixelSize), &config);
}

ImFont* AddScaledDefaultFont(ImFontAtlas* atlas) {
    ImFontConfig config;
    config.SizePixels = Px(13.0f);
    config.RasterizerDensity = 1.0f;
    return atlas->AddFontDefault(&config);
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
    dl->AddLine(top, bottom, IM_COL32(255, 255, 255, 64), Px(1.0f));      // crease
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
// HUD metrics (FPS + CPS)
// ---------------------------------------------------------------------------

void UpdateHudMetrics(bool menuOpen, bool inWorld) {
    static bool prevLeft = false;
    static bool prevRight = false;
    static std::deque<ULONGLONG> leftClicks;
    static std::deque<ULONGLONG> rightClicks;

    const ULONGLONG now = GetTickCount64();
    const bool rawLeft = input::RawKeyDown(VK_LBUTTON);
    const bool rawRight = input::RawKeyDown(VK_RBUTTON);
    const bool countClicks = inWorld && !menuOpen && input::IsGameForeground();

    if (countClicks && rawLeft && !prevLeft) {
        leftClicks.push_back(now);
    }
    if (countClicks && rawRight && !prevRight) {
        rightClicks.push_back(now);
    }
    prevLeft = rawLeft;
    prevRight = rawRight;

    while (!leftClicks.empty() && now - leftClicks.front() >= 1000) {
        leftClicks.pop_front();
    }
    while (!rightClicks.empty() && now - rightClicks.front() >= 1000) {
        rightClicks.pop_front();
    }
    g_CpsLeft = static_cast<int>(leftClicks.size());
    g_CpsRight = static_cast<int>(rightClicks.size());
    g_CpsTotal = g_CpsLeft + g_CpsRight;

    const float framerate = ImGui::GetIO().Framerate;
    g_DisplayFps = std::clamp(static_cast<int>(framerate + 0.5f), 0, 9999);
}

// ---------------------------------------------------------------------------
// Shared draggable HUD widget support
// ---------------------------------------------------------------------------

struct DragContext {
    ImVec2 pos;
    float margin = 22.0f;
    float rangeX = 0.0f;
    float rangeY = 0.0f;
};

// Computes the widget position from its normalized stored position and, while
// the ClickGUI is open, creates a transparent drag handle over it. The drag
// window is created before the ClickGUI so the ClickGUI stays on top when they
// overlap. The normalized position scales with resolution / fullscreen changes.
DragContext BeginHudWidgetDrag(const char* windowId, const char* buttonId, ImVec2& normPos, const ImVec2& size,
                               bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    DragContext ctx;
    ctx.margin = Px(22.0f);
    ctx.rangeX = std::max(0.0f, io.DisplaySize.x - ctx.margin * 2.0f - size.x);
    ctx.rangeY = std::max(0.0f, io.DisplaySize.y - ctx.margin * 2.0f - size.y);
    ctx.pos = ImVec2(ctx.margin + std::clamp(normPos.x, 0.0f, 1.0f) * ctx.rangeX,
                     ctx.margin + std::clamp(normPos.y, 0.0f, 1.0f) * ctx.rangeY);
    if (ctx.rangeX <= 0.0f) {
        ctx.pos.x = 0.0f;
    }
    if (ctx.rangeY <= 0.0f) {
        ctx.pos.y = 0.0f;
    }

    if (!menuOpen) {
        return ctx;
    }

    ImGui::SetNextWindowPos(ctx.pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const ImGuiWindowFlags dragFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(windowId, nullptr, dragFlags)) {
        ImGui::SetCursorScreenPos(ctx.pos);
        ImGui::InvisibleButton(buttonId, size);
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        if (hovered || active) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float newX = ctx.pos.x + io.MouseDelta.x;
            const float newY = ctx.pos.y + io.MouseDelta.y;
            if (ctx.rangeX > 0.0f) {
                normPos.x = std::clamp((newX - ctx.margin) / ctx.rangeX, 0.0f, 1.0f);
                ctx.pos.x = ctx.margin + normPos.x * ctx.rangeX;
            }
            if (ctx.rangeY > 0.0f) {
                normPos.y = std::clamp((newY - ctx.margin) / ctx.rangeY, 0.0f, 1.0f);
                ctx.pos.y = ctx.margin + normPos.y * ctx.rangeY;
            }
        }
        if (hovered || active) {
            ImDrawList* dragDl = ImGui::GetWindowDrawList();
            dragDl->AddRect(ctx.pos, ImVec2(ctx.pos.x + size.x, ctx.pos.y + size.y), Col(kCrimson, 0.90f), Px(12.0f), 0,
                            Px(1.5f));
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    return ctx;
}

// ---------------------------------------------------------------------------
// Keystrokes HUD widget
// ---------------------------------------------------------------------------

void DrawKeyBox(ImDrawList* dl, ImFont* font, const ImVec2& minPos, const ImVec2& maxPos, const char* label,
                bool pressed) {
    const float rounding = Px(9.0f);
    const ImU32 fill = pressed ? Col(ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.76f))
                               : Col(ImVec4(0.04f, 0.04f, 0.05f, 0.58f));
    const ImU32 border = pressed ? Col(ImVec4(1.0f, 0.56f, 0.56f, 0.85f)) : Col(kBorder, 0.90f);

    dl->AddRectFilled(minPos, maxPos, fill, rounding);
    dl->AddRectFilled(Add(minPos, Px2(1.0f, 1.0f)),
                      ImVec2(maxPos.x - Px(1.0f), minPos.y + (maxPos.y - minPos.y) * 0.45f),
                      pressed ? IM_COL32(255, 255, 255, 24) : IM_COL32(255, 255, 255, 7), rounding,
                      ImDrawFlags_RoundCornersTop);
    dl->AddRect(minPos, maxPos, border, rounding, 0, Px(1.0f));

    const ImVec2 textSize = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, label);
    const ImVec2 textPos(minPos.x + (maxPos.x - minPos.x - textSize.x) * 0.5f,
                         minPos.y + (maxPos.y - minPos.y - textSize.y) * 0.5f - Px(0.5f));
    dl->AddText(font, font->FontSize, textPos,
                pressed ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.82f)), label);
}

void DrawMiniKey(ImDrawList* dl, ImFont* font, const ImVec2& minPos, float size, const char* label, bool pressed) {
    const float rounding = Px(4.0f);
    const ImVec2 maxPos(minPos.x + size, minPos.y + size);
    dl->AddRectFilled(minPos, maxPos,
                      pressed ? Col(ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.84f))
                              : Col(ImVec4(0.14f, 0.14f, 0.17f, 0.72f)),
                      rounding);
    dl->AddRect(minPos, maxPos, pressed ? Col(ImVec4(1.0f, 0.56f, 0.56f, 0.90f)) : Col(kBorder, 0.80f), rounding, 0,
                Px(1.0f));
    const float fontSize = Px(11.0f);
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
    dl->AddText(font, fontSize,
                ImVec2(minPos.x + (size - textSize.x) * 0.5f, minPos.y + (size - textSize.y) * 0.5f - Px(0.5f)),
                pressed ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.80f)), label);
}

// Keystrokes module: W on top, A S D in the middle, Shift + Space on the bottom
// row. Defaults to the bottom-right corner; drag while the ClickGUI is open.
void DrawKeystrokes(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(180.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }

    const float keySize = Px(42.0f);
    const float gap = Px(6.0f);
    const float totalW = keySize * 3.0f + gap * 2.0f; // 138 * scale
    const float totalH = keySize * 3.0f + gap * 2.0f; // 138 * scale

    DragContext ctx = BeginHudWidgetDrag("##KeystrokesDrag", "##keystrokes_drag", g_KeystrokesPosNorm,
                                         ImVec2(totalW, totalH), menuOpen);
    const float x0 = ctx.pos.x;
    const float y0 = ctx.pos.y;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* font = BodyFont();

    const bool wDown = input::RawKeyDown('W');
    const bool aDown = input::RawKeyDown('A');
    const bool sDown = input::RawKeyDown('S');
    const bool dDown = input::RawKeyDown('D');
    const bool shiftDown = input::RawKeyDown(VK_LSHIFT) || input::RawKeyDown(VK_RSHIFT);
    const bool spaceDown = input::RawKeyDown(VK_SPACE);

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
    const float shiftW = Px(58.0f);
    DrawKeyBox(dl, font, ImVec2(x0, row2Y), ImVec2(x0 + shiftW, row2Y + keySize), "Shift", shiftDown);
    DrawKeyBox(dl, font, ImVec2(x0 + shiftW + gap, row2Y), ImVec2(x0 + totalW, row2Y + keySize), "Space", spaceDown);
}

// ---------------------------------------------------------------------------
// CPS and FPS HUD widgets
// ---------------------------------------------------------------------------

void DrawGlassWidgetPanel(ImDrawList* dl, const ImVec2& minPos, const ImVec2& maxPos) {
    dl->AddRectFilled(minPos, maxPos, Col(ImVec4(0.04f, 0.04f, 0.05f, 0.64f)), Px(11.0f));
    dl->AddRectFilled(Add(minPos, Px2(1.0f, 1.0f)), ImVec2(maxPos.x - Px(1.0f), minPos.y + Px(24.0f)),
                      IM_COL32(255, 255, 255, 6), Px(10.0f), ImDrawFlags_RoundCornersTop);
    dl->AddRect(minPos, maxPos, Col(kBorder, 0.86f), Px(11.0f), 0, Px(1.0f));
    // Small crimson accent bar on the left edge.
    dl->AddRectFilled(ImVec2(minPos.x + Px(1.0f), minPos.y + Px(12.0f)),
                      ImVec2(minPos.x + Px(3.5f), maxPos.y - Px(12.0f)), Col(kCrimson, 0.90f), Px(2.0f));
}

void DrawFpsWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(220.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }

    const ImVec2 size = Px2(168.0f, 92.0f);
    DragContext ctx = BeginHudWidgetDrag("##FpsDrag", "##fps_drag", g_FpsPosNorm, size, menuOpen);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    ImFont* valueFont = ValueFont();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);

    DrawGlassWidgetPanel(dl, minPos, maxPos);
    dl->AddText(body, Px(14.5f), Add(minPos, Px2(16.0f, 8.0f)), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.58f)), "FPS");

    char value[16] = {};
    std::snprintf(value, sizeof(value), "%d", g_DisplayFps);
    dl->AddText(valueFont, valueFont->FontSize, Add(minPos, Px2(16.0f, 28.0f)), Col(kSilver), value);
}

void DrawCpsWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(240.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }

    const ImVec2 size = Px2(188.0f, 92.0f);
    DragContext ctx = BeginHudWidgetDrag("##CpsDrag", "##cps_drag", g_CpsPosNorm, size, menuOpen);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    ImFont* valueFont = ValueFont();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);

    DrawGlassWidgetPanel(dl, minPos, maxPos);
    dl->AddText(body, Px(14.5f), Add(minPos, Px2(16.0f, 8.0f)), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.58f)), "CPS");

    char total[16] = {};
    std::snprintf(total, sizeof(total), "%d", g_CpsTotal);
    dl->AddText(valueFont, valueFont->FontSize, Add(minPos, Px2(16.0f, 28.0f)), Col(kSilver), total);

    const float smallFont = Px(14.5f);
    char leftText[24] = {};
    char rightText[24] = {};
    std::snprintf(leftText, sizeof(leftText), "LMB %d", g_CpsLeft);
    std::snprintf(rightText, sizeof(rightText), "RMB %d", g_CpsRight);
    const ImVec2 leftSize = body->CalcTextSizeA(smallFont, FLT_MAX, 0.0f, leftText);
    const ImVec2 rightSize = body->CalcTextSizeA(smallFont, FLT_MAX, 0.0f, rightText);
    const float rightEdge = maxPos.x - Px(14.0f);
    dl->AddText(body, smallFont, ImVec2(rightEdge - leftSize.x, minPos.y + Px(31.0f)),
                g_CpsLeft > 0 ? Col(kCrimson) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.58f)), leftText);
    dl->AddText(body, smallFont, ImVec2(rightEdge - rightSize.x, minPos.y + Px(54.0f)),
                g_CpsRight > 0 ? Col(kCrimson) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.58f)), rightText);
}

// ---------------------------------------------------------------------------
// Armour HUD widget
// ---------------------------------------------------------------------------

// 10x10 enchanted-armour pixel art: helmet, chestplate, leggings, boots.
// Palette: P purple base, D dark purple, L lavender highlight, C cyan glow,
// W bright visor glint.
const char* const kArmourBitmaps[4][10] = {
    { "..PPPPPP..",
      ".PLLLLLLP.",
      "PLLCCCCLLP",
      "PLCWWWWCLP",
      "PLCPPPPCLP",
      "PLCPPPPCLP",
      "PLCPPPPCLP",
      ".PDCCCCDP.",
      "..DPPPPD..",
      "...DDDD..." },
    { ".PP....PP.",
      "PPPPPPPPPP",
      "PLLPPPPLLP",
      "PPDCCCCDPP",
      ".PPLPPLPP.",
      "..PDPPDP..",
      "..PDPPDP..",
      "..PPPPPP..",
      "..PD..DP..",
      "..DD..DD.." },
    { "PPPPPPPPPP",
      "PLLPPPPLLP",
      "PPPPPPPPPP",
      ".PPDPPDPP.",
      ".PPDPPDPP.",
      ".PPPPPPPP.",
      ".PDP..PDP.",
      ".PDP..PDP.",
      ".PD....DP.",
      ".DD....DD." },
    { ".PP....PP.",
      ".PP....PP.",
      ".PDP..PDP.",
      ".PDP..PDP.",
      ".PDP..PDP.",
      ".PDP..PDP.",
      "PPDP..PDPP",
      "PLLP..PLLP",
      "PCCP..PCCP",
      "PPPP..PPPP" },
};

ImU32 ArmourPalette(char c, bool dim, bool enchanted) {
    if (dim) {
        switch (c) {
        case 'P': return Col(ImVec4(0.42f, 0.42f, 0.48f, 0.55f));
        case 'D': return Col(ImVec4(0.30f, 0.30f, 0.36f, 0.55f));
        case 'L': return Col(ImVec4(0.56f, 0.56f, 0.62f, 0.55f));
        case 'C': return Col(ImVec4(0.50f, 0.62f, 0.72f, 0.55f));
        case 'W': return Col(ImVec4(0.70f, 0.74f, 0.80f, 0.60f));
        default: return 0;
        }
    }
    if (!enchanted) {
        switch (c) {
        case 'P': return IM_COL32(154, 162, 176, 255);
        case 'D': return IM_COL32(96, 104, 118, 255);
        case 'L': return IM_COL32(218, 224, 234, 255);
        case 'C': return IM_COL32(178, 188, 202, 255);
        case 'W': return IM_COL32(244, 246, 250, 255);
        default: return 0;
        }
    }
    switch (c) {
    case 'P': return IM_COL32(122, 66, 214, 255);
    case 'D': return IM_COL32(72, 36, 140, 255);
    case 'L': return IM_COL32(176, 138, 255, 255);
    case 'C': return IM_COL32(84, 196, 255, 255);
    case 'W': return IM_COL32(190, 240, 255, 255);
    default: return 0;
    }
}

void DrawArmourIcon(ImDrawList* dl, int kind, const ImVec2& topLeft, float pixel, bool dim, bool enchanted) {
    for (int row = 0; row < 10; ++row) {
        const char* line = kArmourBitmaps[kind][row];
        for (int col = 0; col < 10; ++col) {
            const ImU32 color = ArmourPalette(line[col], dim, enchanted);
            if (color == 0) {
                continue;
            }
            dl->AddRectFilled(ImVec2(topLeft.x + static_cast<float>(col) * pixel,
                                     topLeft.y + static_cast<float>(row) * pixel),
                              ImVec2(topLeft.x + static_cast<float>(col + 1) * pixel,
                                     topLeft.y + static_cast<float>(row + 1) * pixel),
                              color);
        }
    }
}

int ArmourAtlasColumn(int material) {
    if (material >= 1 && material <= 6) {
        return material - 1;
    }
    return 2; // fall back to the iron column
}

// Draws a 16x16 pixel-art armour sprite from the uploaded atlas via the
// overlay's point-sampled custom pipeline. Falls back to the procedural icon
// until the atlas texture is ready.
void DrawArmourSprite(ImDrawList* dl, int piece, int material, bool present, const ImVec2& topLeft, float size,
                      bool dim, bool enchanted) {
    if (g_ArmourAtlasReady) {
        const int column = ArmourAtlasColumn(material);
        const ImVec2 clipMin = dl->GetClipRectMin();
        const ImVec2 clipMax = dl->GetClipRectMax();
        ArmourSpriteCommand cmd;
        cmd.x = topLeft.x;
        cmd.y = topLeft.y;
        cmd.w = size;
        cmd.h = size;
        cmd.column = std::clamp(column, 0, 5);
        cmd.row = std::clamp(piece, 0, 3);
        const int alpha = dim ? 96 : 255;
        cmd.rgba = (static_cast<std::uint32_t>(alpha) << 24) | 0x00FFFFFFu;
        cmd.glint = (enchanted && !dim) ? 1.0f : 0.0f;
        cmd.clipX0 = clipMin.x;
        cmd.clipY0 = clipMin.y;
        cmd.clipX1 = clipMax.x;
        cmd.clipY1 = clipMax.y;
        g_ArmourSprites.push_back(cmd);
        return;
    }
    DrawArmourIcon(dl, piece, topLeft, size / 10.0f, dim, enchanted);
}

ImVec4 LerpColor(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

// Smooth durability color gradient: crimson -> orange -> amber -> pale yellow -> silver.
ImU32 DurabilityColor(float ratio) {
    const ImVec4 silver(0.95f, 0.96f, 0.98f, 1.0f);
    const ImVec4 paleYellow(0.98f, 0.94f, 0.62f, 1.0f);
    const ImVec4 amber(0.98f, 0.78f, 0.30f, 1.0f);
    const ImVec4 orange(0.98f, 0.52f, 0.24f, 1.0f);
    const ImVec4 crimson(0.94f, 0.27f, 0.27f, 1.0f);
    const float r = std::clamp(ratio, 0.0f, 1.0f);
    ImVec4 c;
    if (r < 0.25f) {
        c = LerpColor(crimson, orange, r / 0.25f);
    } else if (r < 0.50f) {
        c = LerpColor(orange, amber, (r - 0.25f) / 0.25f);
    } else if (r < 0.75f) {
        c = LerpColor(amber, paleYellow, (r - 0.50f) / 0.25f);
    } else {
        c = LerpColor(paleYellow, silver, (r - 0.75f) / 0.25f);
    }
    return Col(c);
}

// Armour HUD: vertical list matching the classic layout — "ARMOR HUD" title,
// then helmet / chestplate / leggings / boots rows with the remaining
// durability points on the left and the pixel-art armour sprite on the right.
// Values come from live Bedrock memory; empty slots render a dim "--" row.
void DrawArmourWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(280.0f) || io.DisplaySize.y < Px(260.0f)) {
        return;
    }

    const ImVec2 size = Px2(192.0f, 214.0f);
    DragContext ctx = BeginHudWidgetDrag("##ArmourDrag", "##armour_drag", g_ArmourPosNorm, size, menuOpen);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    ImFont* valueFont = ValueFont();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);

    DrawGlassWidgetPanel(dl, minPos, maxPos);
    dl->AddText(body, Px(14.5f), Add(minPos, Px2(16.0f, 8.0f)), Col(kSilver), "ARMOR HUD");

    const float rowH = Px(32.0f);
    const float rowsStartY = minPos.y + Px(30.0f);
    const float numberFont = valueFont->FontSize * 0.74f;
    const float numberRight = minPos.x + Px(112.0f);
    const float iconSize = Px(30.0f);

    for (int i = 0; i < 4; ++i) {
        const float rowY = rowsStartY + static_cast<float>(i) * rowH;
        const ArmourHudSlot& slot = g_ArmourSlots[i];
        char points[16] = {};
        const bool showValue = slot.present && slot.maxDurability > 0;
        if (showValue) {
            std::snprintf(points, sizeof(points), "%d", slot.remaining);
        } else {
            std::snprintf(points, sizeof(points), "--");
        }
        const ImVec2 pointsSize = valueFont->CalcTextSizeA(numberFont, FLT_MAX, 0.0f, points);
        const float ratio = showValue ? static_cast<float>(slot.remaining) / static_cast<float>(slot.maxDurability)
                                      : 0.0f;
        const ImU32 numberColor = showValue ? DurabilityColor(ratio) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.34f));
        dl->AddText(valueFont, numberFont,
                    ImVec2(numberRight - pointsSize.x, rowY + (rowH - pointsSize.y) * 0.5f - Px(1.0f)), numberColor,
                    points);

        DrawArmourSprite(dl, i, slot.material, slot.present,
                         ImVec2(minPos.x + Px(136.0f), rowY + (rowH - iconSize) * 0.5f), iconSize, !slot.present,
                         slot.enchanted);
    }

    // Footer: offhand item and potion/arrow counts from the player inventory.
    const float footerY = minPos.y + Px(166.0f);
    dl->AddLine(ImVec2(minPos.x + Px(14.0f), footerY), ImVec2(maxPos.x - Px(14.0f), footerY), Col(kBorder, 0.60f),
                Px(1.0f));
    const char* offhandText = "Offhand: --";
    ImVec4 offhandColor(0.95f, 0.96f, 0.98f, 0.48f);
    if (g_ArmourOffhandKind == 1) {
        offhandText = "Offhand: Totem";
        offhandColor = ImVec4(0.98f, 0.86f, 0.42f, 1.0f);
    } else if (g_ArmourOffhandKind == 2) {
        offhandText = "Offhand: Shield";
        offhandColor = ImVec4(0.72f, 0.84f, 0.98f, 1.0f);
    } else if (g_ArmourOffhandKind == 3) {
        offhandText = "Offhand: Item";
    }
    dl->AddText(body, Px(12.5f), Add(minPos, Px2(16.0f, 174.0f)), Col(offhandColor), offhandText);
    char counts[64] = {};
    std::snprintf(counts, sizeof(counts), "Potions %d   Arrows %d", g_ArmourPotionCount, g_ArmourArrowCount);
    dl->AddText(body, Px(12.5f), Add(minPos, Px2(16.0f, 192.0f)),
                Col(ImVec4(0.95f, 0.96f, 0.98f, 0.62f)), counts);
}

void DrawKeystrokesPreview(ImDrawList* dl, const ImVec2& previewMin, const ImVec2& previewMax) {
    const float key = Px(19.0f);
    const float gap = Px(2.5f);
    const float totalW = key * 3.0f + gap * 2.0f;
    const float totalH = key * 2.0f + gap;
    const float x0 = previewMin.x + (previewMax.x - previewMin.x - totalW) * 0.5f;
    const float y0 = previewMin.y + (previewMax.y - previewMin.y - totalH) * 0.5f;
    ImFont* font = BodyFont();
    DrawMiniKey(dl, font, ImVec2(x0 + key + gap, y0), key, "W", input::RawKeyDown('W'));
    DrawMiniKey(dl, font, ImVec2(x0, y0 + key + gap), key, "A", input::RawKeyDown('A'));
    DrawMiniKey(dl, font, ImVec2(x0 + key + gap, y0 + key + gap), key, "S", input::RawKeyDown('S'));
    DrawMiniKey(dl, font, ImVec2(x0 + (key + gap) * 2.0f, y0 + key + gap), key, "D", input::RawKeyDown('D'));
}

void DrawArmourPreview(ImDrawList* dl, const ImVec2& previewMin, const ImVec2& previewMax) {
    const float iconSize = Px(36.0f);
    const float gap = Px(16.0f);
    const float totalW = iconSize * 4.0f + gap * 3.0f;
    const float x0 = previewMin.x + (previewMax.x - previewMin.x - totalW) * 0.5f;
    const float y0 = previewMin.y + (previewMax.y - previewMin.y - iconSize) * 0.5f;
    for (int i = 0; i < 4; ++i) {
        const bool present = g_ArmourSlots[i].present;
        DrawArmourSprite(dl, i, g_ArmourSlots[i].material, present,
                         ImVec2(x0 + static_cast<float>(i) * (iconSize + gap), y0), iconSize, !present,
                         g_ArmourSlots[i].enchanted);
    }
}

void DrawCoordinatesWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(300.0f) || io.DisplaySize.y < Px(200.0f)) {
        return;
    }
    const mc::CoordinatesSample sample = mc::GetCoordinatesSample();
    const ImVec2 size = Px2(268.0f, 86.0f);
    DragContext ctx = BeginHudWidgetDrag("##CoordsDrag", "##coords_drag", g_CoordsPosNorm, size, menuOpen);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    ImFont* valueFont = ValueFont();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);
    DrawGlassWidgetPanel(dl, minPos, maxPos);
    dl->AddText(body, Px(14.5f), Add(minPos, Px2(16.0f, 8.0f)), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.58f)),
                "COORDINATES");
    char text[96] = {};
    if (sample.valid) {
        std::snprintf(text, sizeof(text), "X %.1f  Y %.1f  Z %.1f", sample.x, sample.y, sample.z);
    } else {
        std::snprintf(text, sizeof(text), "X --  Y --  Z --");
    }
    dl->AddText(valueFont, valueFont->FontSize * 0.50f, Add(minPos, Px2(16.0f, 34.0f)),
                sample.valid ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.40f)), text);
}

void DrawPingWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(240.0f) || io.DisplaySize.y < Px(200.0f)) {
        return;
    }
    const mc::CoordinatesSample sample = mc::GetCoordinatesSample();
    const ImVec2 size = Px2(160.0f, 86.0f);
    DragContext ctx = BeginHudWidgetDrag("##PingDrag", "##ping_drag", g_PingPosNorm, size, menuOpen);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    ImFont* valueFont = ValueFont();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);
    DrawGlassWidgetPanel(dl, minPos, maxPos);
    dl->AddText(body, Px(14.5f), Add(minPos, Px2(16.0f, 8.0f)), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.58f)), "PING");
    char text[32] = {};
    if (sample.pingMs >= 0) {
        std::snprintf(text, sizeof(text), "%d ms", sample.pingMs);
    } else {
        std::snprintf(text, sizeof(text), "-- ms");
    }
    const ImU32 color = sample.pingMs < 0 ? Col(ImVec4(0.95f, 0.96f, 0.98f, 0.42f))
                                          : (sample.pingMs < 80 ? Col(kSilver)
                                                                : (sample.pingMs < 160
                                                                       ? Col(ImVec4(0.98f, 0.86f, 0.42f, 1.0f))
                                                                       : Col(kCrimson)));
    dl->AddText(valueFont, valueFont->FontSize * 0.62f, Add(minPos, Px2(16.0f, 30.0f)), color, text);
}

void DrawSprintIndicatorPill() {
    ImGuiIO& io = ImGui::GetIO();
    if (!mc::IsToggleSprintEngaged() || io.DisplaySize.x < Px(200.0f) || io.DisplaySize.y < Px(120.0f)) {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    const char* label = "SPRINTING";
    const float fontSize = Px(12.5f);
    const ImVec2 textSize = body->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
    const float h = Px(26.0f);
    const float w = textSize.x + Px(34.0f);
    const ImVec2 minPos(io.DisplaySize.x * 0.5f - w * 0.5f, Px(52.0f));
    const ImVec2 maxPos(minPos.x + w, minPos.y + h);
    dl->AddRectFilled(minPos, maxPos, Col(ImVec4(0.04f, 0.04f, 0.05f, 0.68f)), h * 0.5f);
    dl->AddRect(minPos, maxPos, Col(kCrimson, 0.72f), h * 0.5f, 0, Px(1.0f));
    const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(ImGui::GetTime()) * 6.0f);
    dl->AddCircleFilled(ImVec2(minPos.x + Px(14.0f), minPos.y + h * 0.5f), Px(3.5f),
                        Col(ImVec4(kCrimson.x, kCrimson.y, kCrimson.z, 0.55f + 0.45f * pulse)), 16);
    dl->AddText(body, fontSize, ImVec2(minPos.x + Px(24.0f), minPos.y + (h - textSize.y) * 0.5f), Col(kSilver),
                label);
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

    const float padX = Px(14.0f);
    const float padY = Px(8.0f);
    const float markH = Px(20.0f);
    const float markW = markH * g_LogoAspect;
    const float gap = Px(8.0f);
    const float width = padX + markW + gap + textSize.x + padX;
    const float height = textSize.y + padY * 2.0f;
    const ImVec2 minPos = Px2(16.0f, 16.0f);
    const ImVec2 maxPos(minPos.x + width, minPos.y + height);
    const float rounding = height * 0.5f;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 bg = IM_COL32(10, 10, 13, static_cast<int>(0.64f * 255.0f * alpha + 0.5f));
    const ImU32 border = IM_COL32(242, 245, 250, static_cast<int>(kBorder.w * 255.0f * alpha + 0.5f));
    const ImU32 textCol = IM_COL32(242, 245, 250, static_cast<int>(255.0f * alpha + 0.5f));

    dl->AddRectFilled(minPos, maxPos, bg, rounding);
    dl->AddRect(minPos, maxPos, border, rounding, 0, Px(1.0f));

    const ImVec2 markCenter(minPos.x + padX + markW * 0.5f, minPos.y + height * 0.5f);
    DrawLogo(dl, markCenter, markH, alpha);

    dl->AddText(font, fontSize, ImVec2(minPos.x + padX + markW + gap, minPos.y + padY), textCol, label);
}

// ---------------------------------------------------------------------------
// Custom widgets
// ---------------------------------------------------------------------------

bool ToggleSwitch(const char* id, bool* value, float* animation) {
    const float width = Px(52.0f);
    const float height = Px(28.0f);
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
    dl->AddRect(p, ImVec2(p.x + width, p.y + height), Col(kBorder, (hovered || held) ? 1.8f : 1.0f), radius, 0,
                Px(1.0f));

    const float knobRadius = radius - Px(3.0f);
    const float knobX = mix(p.x + radius, p.x + width - radius, t);
    const float knobY = p.y + radius;
    dl->AddCircleFilled(ImVec2(knobX, knobY + Px(1.0f)), knobRadius, IM_COL32(0, 0, 0, 46), 24);
    dl->AddCircleFilled(ImVec2(knobX, knobY), knobRadius, IM_COL32(242, 245, 250, 255), 24);
    dl->AddCircle(ImVec2(knobX, knobY), knobRadius, IM_COL32(0, 0, 0, 28), 24, Px(1.0f));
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

    dl->AddRectFilled(p, Add(p, size), fill, Px(9.0f));
    dl->AddRect(p, Add(p, size), border, Px(9.0f), 0, Px(1.0f));

    ImFont* font = BodyFont();
    const ImVec2 textSize = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, label);
    const ImVec2 textPos(p.x + (size.x - textSize.x) * 0.5f,
                         p.y + (size.y - textSize.y) * 0.5f - Px(0.5f));
    dl->AddText(font, font->FontSize, textPos, textCol, label);

    ImGui::PopID();
    return pressed;
}

// ---------------------------------------------------------------------------
// Module cards (box grid)
// ---------------------------------------------------------------------------

struct CardGeometry {
    ImVec2 min;
    ImVec2 max;
    ImVec2 previewMin;
    ImVec2 previewMax;
};

CardGeometry DrawModuleCardShell(ImDrawList* dl, const ImVec2& minPos, const ImVec2& size, const char* title,
                                 const char* subtitle) {
    const ImVec2 maxPos = Add(minPos, size);
    const bool hovered = ImGui::IsMouseHoveringRect(minPos, maxPos);
    const ImU32 bg = hovered ? Col(ImVec4(0.10f, 0.10f, 0.13f, 0.62f)) : Col(ImVec4(0.04f, 0.04f, 0.05f, 0.50f));
    const ImU32 border = hovered ? Col(kCrimson, 0.62f) : Col(kBorder, 0.84f);

    dl->AddRectFilled(minPos, maxPos, bg, Px(12.0f));
    dl->AddRectFilled(Add(minPos, Px2(1.0f, 1.0f)), ImVec2(maxPos.x - Px(1.0f), minPos.y + Px(30.0f)),
                      IM_COL32(255, 255, 255, 6), Px(11.0f), ImDrawFlags_RoundCornersTop);
    dl->AddRect(minPos, maxPos, border, Px(12.0f), 0, Px(1.0f));

    ImFont* body = BodyFont();
    ImFont* titleFont = TitleFont();
    dl->AddText(titleFont, titleFont->FontSize, Add(minPos, Px2(14.0f, 9.0f)), Col(kSilver), title);
    dl->AddText(body, Px(14.0f), Add(minPos, Px2(14.0f, 38.0f)), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.52f)), subtitle);

    CardGeometry geo;
    geo.min = minPos;
    geo.max = maxPos;
    geo.previewMin = Add(minPos, Px2(14.0f, 62.0f));
    geo.previewMax = ImVec2(maxPos.x - Px(14.0f), minPos.y + Px(108.0f));
    dl->AddRectFilled(geo.previewMin, geo.previewMax, Col(ImVec4(0.02f, 0.02f, 0.03f, 0.54f)), Px(8.0f));
    dl->AddRect(geo.previewMin, geo.previewMax, Col(kBorder, 0.55f), Px(8.0f), 0, Px(1.0f));
    return geo;
}

void DrawCardToggleRow(const ImVec2& cardMin, const ImVec2& cardSize, const char* id, bool* value, float* animation,
                       const char* status, const ImVec4& statusColor) {
    const float switchH = Px(28.0f);
    const ImVec2 switchPos(cardMin.x + Px(14.0f), cardMin.y + cardSize.y - Px(14.0f) - switchH);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    const float statusFont = Px(13.0f);
    const ImVec2 statusSize = body->CalcTextSizeA(statusFont, FLT_MAX, 0.0f, status);
    dl->AddText(body, statusFont,
                ImVec2(cardMin.x + cardSize.x - Px(14.0f) - statusSize.x,
                       switchPos.y + (switchH - statusSize.y) * 0.5f),
                Col(statusColor), status);

    ImGui::SetCursorScreenPos(switchPos);
    ToggleSwitch(id, value, animation);
}

void DrawModuleCardToggleRow(const ImVec2& cardMin, const ImVec2& cardSize, const char* id, mc::Module* module,
                             float* animation, const char* status, const ImVec4& statusColor) {
    const float switchH = Px(28.0f);
    const ImVec2 switchPos(cardMin.x + Px(14.0f), cardMin.y + cardSize.y - Px(14.0f) - switchH);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    const float statusFont = Px(13.0f);
    const ImVec2 statusSize = body->CalcTextSizeA(statusFont, FLT_MAX, 0.0f, status);
    dl->AddText(body, statusFont,
                ImVec2(cardMin.x + cardSize.x - Px(14.0f) - statusSize.x,
                       switchPos.y + (switchH - statusSize.y) * 0.5f),
                Col(statusColor), status);
    ImGui::SetCursorScreenPos(switchPos);
    bool enabled = module != nullptr && module->IsEnabled();
    const bool clicked = ToggleSwitch(id, &enabled, animation);
    if (clicked && module != nullptr) {
        module->Toggle();
    }
}

void DrawCenteredText(ImDrawList* dl, ImFont* font, float fontSize, const ImVec2& previewMin,
                      const ImVec2& previewMax, ImU32 color, const char* text) {
    const ImVec2 size = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    dl->AddText(font, fontSize,
                ImVec2(previewMin.x + (previewMax.x - previewMin.x - size.x) * 0.5f,
                       previewMin.y + (previewMax.y - previewMin.y - size.y) * 0.5f - Px(0.5f)),
                color, text);
}

// ---------------------------------------------------------------------------
// Card contents
// ---------------------------------------------------------------------------

void DrawEyebrowAndHeading(const ImVec2& origin, const char* eyebrow, const char* heading, const char* subtitle) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    ImFont* title = TitleFont();

    dl->AddText(body, body->FontSize, origin, Col(ImVec4(0.95f, 0.96f, 0.98f, 0.48f)), eyebrow);
    dl->AddText(title, title->FontSize, ImVec2(origin.x, origin.y + Px(30.0f)), Col(kSilver), heading);
    dl->AddText(body, body->FontSize, ImVec2(origin.x, origin.y + Px(60.0f)),
                Col(ImVec4(0.95f, 0.96f, 0.98f, 0.56f)), subtitle);
}

void DrawPerformanceTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* title = TitleFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;

    DrawEyebrowAndHeading(origin, "PERFORMANCE  /  INPUT VALIDATION", "Test Controls",
                          "Toggle the switch and drag the slider to confirm the ClickGUI receives input.");

    const float gap = Px(12.0f);
    const float cardW = (width - gap) * 0.5f;
    const float cardH = Px(168.0f);
    const float cardsY = y + Px(96.0f);

    // ---- Test Toggle card ---------------------------------------------------
    const ImVec2 toggleMin(x, cardsY);
    const ImVec2 toggleSize(cardW, cardH);
    CardGeometry toggleGeo =
        DrawModuleCardShell(dl, toggleMin, toggleSize, "Test Toggle", "Confirm clicks register.");
    const char* toggleState = g_TestToggle ? "Active" : "Disabled";
    DrawCenteredText(dl, title, title->FontSize, toggleGeo.previewMin, toggleGeo.previewMax,
                     g_TestToggle ? Col(kCrimson) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.42f)), toggleState);
    DrawCardToggleRow(toggleMin, toggleSize, "##test_toggle", &g_TestToggle, &g_ToggleAnim, toggleState,
                      g_TestToggle ? kCrimson : ImVec4(0.95f, 0.96f, 0.98f, 0.42f));

    // ---- Glass Opacity card -------------------------------------------------
    const ImVec2 opacityMin(x + cardW + gap, cardsY);
    const ImVec2 opacitySize(cardW, cardH);
    CardGeometry opacityGeo =
        DrawModuleCardShell(dl, opacityMin, opacitySize, "Glass Opacity", "Smoked-glass tint in real time.");

    char percent[16] = {};
    std::snprintf(percent, sizeof(percent), "%d%%", static_cast<int>(g_GlassOpacity * 100.0f + 0.5f));
    DrawCenteredText(dl, title, title->FontSize, opacityGeo.previewMin, opacityGeo.previewMax, Col(kSilver), percent);

    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.04f, 0.04f, 0.05f, 0.62f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.10f, 0.10f, 0.13f, 0.70f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.13f, 0.13f, 0.16f, 0.78f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, kCrimson);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(1.00f, 0.40f, 0.40f, 1.00f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, Px(8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Px2(10.0f, 6.0f));
    const float sliderH = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(opacityMin.x + Px(14.0f), opacityMin.y + cardH - Px(14.0f) - sliderH));
    ImGui::SetNextItemWidth(cardW - Px(28.0f));
    ImGui::SliderFloat("##glass_opacity", &g_GlassOpacity, 0.25f, 0.80f, "%.2f");
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
}

void DrawHudTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* valueFont = ValueFont();
    const float previewValueFont = valueFont->FontSize * 0.72f;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;
    const bool inWorld = input::IsInWorld();

    DrawEyebrowAndHeading(origin, "HUD  /  ON-SCREEN DISPLAY", "HUD Modules",
                          "Only active in a world or server. Open with L and drag widgets anywhere.");

    const float gap = Px(12.0f);
    const float cardW = (width - gap) * 0.5f;
    const float cardH = Px(168.0f);
    const float rowGap = Px(12.0f);
    const float cardsY = y + Px(96.0f);
    const float secondRowY = cardsY + cardH + rowGap;
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.95f, 0.96f, 0.98f, 0.42f);

    // ---- Row 1, left: Keystrokes box ---------------------------------------
    {
        const ImVec2 cardMin(x, cardsY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Keystrokes", "WASD / Shift / Space");
        DrawKeystrokesPreview(dl, geo.previewMin, geo.previewMax);
        const char* status = !g_KeystrokesEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_KeystrokesEnabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawCardToggleRow(cardMin, cardSize, "##keystrokes_toggle", &g_KeystrokesEnabled, &g_KeystrokesAnim, status,
                          statusColor);
    }

    // ---- Row 1, right: CPS box ---------------------------------------------
    {
        const ImVec2 cardMin(x + cardW + gap, cardsY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "CPS", "Clicks per second");
        char cpsText[48] = {};
        std::snprintf(cpsText, sizeof(cpsText), "L %d   R %d", g_CpsLeft, g_CpsRight);
        DrawCenteredText(dl, valueFont, previewValueFont, geo.previewMin, geo.previewMax,
                         g_CpsTotal > 0 ? Col(kCrimson) : Col(kSilver), cpsText);
        const char* status = !g_CpsEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_CpsEnabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawCardToggleRow(cardMin, cardSize, "##cps_toggle", &g_CpsEnabled, &g_CpsAnim, status, statusColor);
    }

    // ---- Row 2, left: FPS box ----------------------------------------------
    {
        const ImVec2 cardMin(x, secondRowY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "FPS", "Frames per second");
        char fpsText[32] = {};
        std::snprintf(fpsText, sizeof(fpsText), "%d FPS", g_DisplayFps);
        DrawCenteredText(dl, valueFont, previewValueFont, geo.previewMin, geo.previewMax, Col(kSilver), fpsText);
        const char* status = !g_FpsEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_FpsEnabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawCardToggleRow(cardMin, cardSize, "##fps_toggle", &g_FpsEnabled, &g_FpsAnim, status, statusColor);
    }

    // ---- Row 2, right: Armour box ------------------------------------------
    {
        const ImVec2 cardMin(x + cardW + gap, secondRowY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Armour HUD", "Helmet / Chest / Legs / Boots");
        DrawArmourPreview(dl, geo.previewMin, geo.previewMax);
        const char* status = !g_ArmourEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_ArmourEnabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawCardToggleRow(cardMin, cardSize, "##armour_toggle", &g_ArmourEnabled, &g_ArmourAnim, status, statusColor);
    }

    // ---- Row 3, left: Ping & Coordinates ------------------------------------
    {
        const float thirdRowY = secondRowY + cardH + rowGap;
        const ImVec2 cardMin(x, thirdRowY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Ping & Coordinates",
                                               "Draggable XYZ and RakNet ping widgets");
        mc::CoordinatesSample sample = mc::GetCoordinatesSample();
        char coordText[64] = {};
        char pingText[32] = {};
        if (sample.valid) {
            std::snprintf(coordText, sizeof(coordText), "X %.0f  Y %.0f  Z %.0f", sample.x, sample.y, sample.z);
        } else {
            std::snprintf(coordText, sizeof(coordText), "X --  Y --  Z --");
        }
        if (sample.pingMs >= 0) {
            std::snprintf(pingText, sizeof(pingText), "%d ms", sample.pingMs);
        } else {
            std::snprintf(pingText, sizeof(pingText), "-- ms");
        }
        DrawCenteredText(dl, valueFont, previewValueFont * 0.62f, geo.previewMin, geo.previewMax,
                         Col(kSilver), coordText);
        const ImVec2 pingSize = BodyFont()->CalcTextSizeA(Px(12.5f), FLT_MAX, 0.0f, pingText);
        dl->AddText(BodyFont(), Px(12.5f),
                    ImVec2(geo.previewMax.x - Px(10.0f) - pingSize.x, geo.previewMax.y - Px(18.0f)),
                    sample.pingMs >= 0 ? Col(ImVec4(0.75f, 0.90f, 0.98f, 1.0f)) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.38f)),
                    pingText);
        mc::Module* module = mc::ModuleManager::Get().Find("Ping & Coordinates");
        const bool enabled = module != nullptr && module->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##ping_coords_module", module, &g_PingCoordsAnim, status,
                                statusColor);
    }
}

void DrawPvPTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* title = TitleFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;
    const bool inWorld = input::IsInWorld();

    DrawEyebrowAndHeading(origin, "PVP  /  COMBAT MODULES", "PvP Modules",
                          "Combat movement and input helpers for Bedrock PvP.");

    const float gap = Px(12.0f);
    const float cardW = (width - gap) * 0.5f;
    const float cardH = Px(168.0f);
    const float cardsY = y + Px(96.0f);
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.95f, 0.96f, 0.98f, 0.42f);

    mc::Module* sprint = mc::ModuleManager::Get().Find("Toggle Sprint");
    {
        const ImVec2 cardMin(x, cardsY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Toggle Sprint", "Auto sprint while moving forward");
        const char* previewText = (sprint != nullptr && sprint->IsEnabled() && inWorld)
                                      ? (mc::IsToggleSprintEngaged() ? "Sprinting" : "Ready")
                                      : "Toggle Sprint";
        DrawCenteredText(dl, title, title->FontSize * 0.66f, geo.previewMin, geo.previewMax,
                         (mc::IsToggleSprintEngaged() && inWorld) ? Col(kCrimson) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.55f)),
                         previewText);
        const bool enabled = sprint != nullptr && sprint->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##toggle_sprint_module", sprint, &g_SprintAnim, status,
                                statusColor);
    }
}

void DrawQolTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* title = TitleFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;
    const bool inWorld = input::IsInWorld();

    DrawEyebrowAndHeading(origin, "QOL  /  QUALITY OF LIFE", "QoL Modules",
                          "Camera and input conveniences designed for Bedrock.");

    const float gap = Px(12.0f);
    const float cardW = (width - gap) * 0.5f;
    const float cardH = Px(168.0f);
    const float cardsY = y + Px(96.0f);
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.95f, 0.96f, 0.98f, 0.42f);

    mc::Module* zoom = mc::ModuleManager::Get().Find("Java Zoom");
    {
        const ImVec2 cardMin(x, cardsY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Java Zoom", "Hold C  /  Wheel 1.5x-12x");
        const char* previewText = (zoom != nullptr && zoom->IsEnabled()) ? "Hold C to zoom smoothly" : "Java Zoom";
        DrawCenteredText(dl, title, title->FontSize * 0.62f, geo.previewMin, geo.previewMax,
                         Col(ImVec4(0.95f, 0.96f, 0.98f, 0.62f)), previewText);
        const bool enabled = zoom != nullptr && zoom->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##java_zoom_module", zoom, &g_ZoomAnim, status, statusColor);
    }
    {
        const ImVec2 cardMin(x + cardW + gap, cardsY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Freelook", "Hold V or Left Alt  /  360 orbit");
        mc::Module* freeModule = mc::ModuleManager::Get().Find("Freelook");
        const char* previewText = (freeModule != nullptr && freeModule->IsEnabled()) ? "Camera orbit active" : "Freelook";
        DrawCenteredText(dl, title, title->FontSize * 0.62f, geo.previewMin, geo.previewMax,
                         Col(ImVec4(0.95f, 0.96f, 0.98f, 0.62f)), previewText);
        const bool enabled = freeModule != nullptr && freeModule->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##freelook_module", freeModule, &g_FreelookAnim, status,
                                statusColor);
    }
}

void DrawPlaceholderTab(const char* eyebrow, const char* heading, const char* subtitle) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;

    DrawEyebrowAndHeading(origin, eyebrow, heading, subtitle);

    const ImVec2 panelMin(origin.x, origin.y + Px(98.0f));
    const ImVec2 panelMax(origin.x + width, origin.y + Px(98.0f) + Px(150.0f));
    dl->AddRectFilled(panelMin, panelMax, Col(ImVec4(0.04f, 0.04f, 0.05f, 0.34f)), Px(10.0f));
    dl->AddRect(panelMin, panelMax, Col(kBorder, 0.85f), Px(10.0f), 0, Px(1.0f));

    const float centerX = (panelMin.x + panelMax.x) * 0.5f;
    DrawLogo(dl, ImVec2(centerX, panelMin.y + Px(34.0f)), Px(32.0f));

    const char* line1 = "Module slot reserved";
    const char* line2 = "This tab is live - modules will be added here one by one.";
    const ImVec2 size1 = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, line1);
    const ImVec2 size2 = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, line2);
    dl->AddText(body, body->FontSize, ImVec2(centerX - size1.x * 0.5f, panelMin.y + Px(72.0f)), Col(kSilver), line1);
    dl->AddText(body, body->FontSize, ImVec2(centerX - size2.x * 0.5f, panelMin.y + Px(100.0f)),
                Col(ImVec4(0.95f, 0.96f, 0.98f, 0.52f)), line2);
}

// ---------------------------------------------------------------------------
// ClickGUI window
// ---------------------------------------------------------------------------

bool DrawClickGui() {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 winSize = Px2(640.0f, 648.0f);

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

        const float pad = Px(18.0f);
        const float headerH = Px(60.0f);
        const float tabGap = Px(8.0f);
        const float tabH = Px(36.0f);
        const float tabsY = headerH + Px(4.0f);
        const float cardY = tabsY + tabH + Px(12.0f);
        const float cardX = pad;
        const float cardW = winSize.x - pad * 2.0f;
        const float cardH = winSize.y - cardY - Px(40.0f);

        // ---- Glass body + crisp 1px paper-white border ----------------------
        // NoBackground is set on the window so every pixel here uses the exact
        // Aetherium palette and the opacity slider takes effect immediately.
        const float glassAlpha = std::clamp(g_GlassOpacity, 0.05f, 1.0f);
        const ImVec2 winMax = Add(wp, winSize);
        dl->AddRectFilled(wp, winMax, Col(ImVec4(kObsidian.x, kObsidian.y, kObsidian.z, glassAlpha)), Px(12.0f));
        dl->AddRectFilled(Add(wp, Px2(1.0f, 1.0f)), Sub(winMax, Px2(1.0f, 1.0f)), IM_COL32(255, 255, 255, 5),
                          Px(11.0f));
        dl->AddRect(wp, winMax, Col(kBorder), Px(12.0f), 0, Px(1.0f));
        dl->AddLine(Add(wp, Px2(18.0f, 1.0f)), Add(wp, ImVec2(winSize.x - Px(18.0f), Px(1.0f))),
                    IM_COL32(255, 255, 255, 22), Px(1.0f));

        // ---- Header ----------------------------------------------------------
        const ImVec2 titleSize = title->CalcTextSizeA(title->FontSize, FLT_MAX, 0.0f, "AETHERIUM");
        const ImVec2 clientSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, "CLIENT");
        const float headerLogoH = Px(30.0f);
        const float headerLogoW = headerLogoH * g_LogoAspect;
        DrawLogo(dl, ImVec2(wp.x + pad + headerLogoW * 0.5f, wp.y + headerH * 0.5f), headerLogoH);

        const float titleX = wp.x + pad + headerLogoW + Px(10.0f);
        dl->AddText(title, title->FontSize, ImVec2(titleX, wp.y + (headerH - titleSize.y) * 0.5f - Px(1.0f)),
                    Col(kSilver), "AETHERIUM");
        dl->AddText(body, body->FontSize,
                    ImVec2(titleX + titleSize.x + Px(9.0f), wp.y + (headerH - clientSize.y) * 0.5f + Px(1.5f)),
                    Col(ImVec4(0.95f, 0.96f, 0.98f, 0.50f)), "CLIENT");

        const char* hintKey = "L";
        const char* hintRest = "  Toggle";
        const ImVec2 keySize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, hintKey);
        const ImVec2 restSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, hintRest);
        const ImVec2 hintSize(keySize.x + restSize.x + Px(24.0f), Px(28.0f));
        const float closeSize = Px(28.0f);
        const float closeX = wp.x + winSize.x - pad - closeSize;
        const float closeY = wp.y + (headerH - closeSize) * 0.5f;
        const float hintX = closeX - Px(8.0f) - hintSize.x;
        const float hintY = wp.y + (headerH - hintSize.y) * 0.5f;

        // Invisible drag handle covering the empty part of the header.
        ImGui::SetCursorScreenPos(Add(wp, Px2(6.0f, 4.0f)));
        ImGui::InvisibleButton("##header_drag",
                               ImVec2(std::max(Px(1.0f), hintX - Px(8.0f) - (wp.x + Px(6.0f))), headerH - Px(8.0f)));
        if (ImGui::IsItemActivated()) {
            g_HeaderDrag = true;
        }

        // "L  Toggle" hint chip.
        dl->AddRectFilled(ImVec2(hintX, hintY), ImVec2(hintX + hintSize.x, hintY + hintSize.y),
                          Col(ImVec4(kCard.x, kCard.y, kCard.z, 0.60f)), Px(8.0f));
        dl->AddRect(ImVec2(hintX, hintY), ImVec2(hintX + hintSize.x, hintY + hintSize.y), Col(kBorder), Px(8.0f), 0,
                    Px(1.0f));
        const float hintTextY = hintY + (hintSize.y - keySize.y) * 0.5f;
        dl->AddText(body, body->FontSize, ImVec2(hintX + Px(12.0f), hintTextY), Col(kCrimson), hintKey);
        dl->AddText(body, body->FontSize, ImVec2(hintX + Px(12.0f) + keySize.x, hintTextY),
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
        dl->AddRectFilled(closeMin, closeMax, closeFill, Px(8.0f));
        dl->AddRect(closeMin, closeMax, closeHovered ? Col(ImVec4(1.0f, 0.52f, 0.52f, 0.55f)) : Col(kBorder),
                    Px(8.0f), 0, Px(1.0f));
        const ImU32 xColor = closeHovered ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f));
        dl->AddLine(Add(closeMin, Px2(9.5f, 9.5f)), Sub(closeMax, Px2(9.5f, 9.5f)), xColor, Px(1.6f));
        dl->AddLine(ImVec2(closeMax.x - Px(9.5f), closeMin.y + Px(9.5f)),
                    ImVec2(closeMin.x + Px(9.5f), closeMax.y - Px(9.5f)), xColor, Px(1.6f));
        if (closeClicked) {
            wantClose = true;
        }

        // Thin divider below the header.
        dl->AddLine(ImVec2(wp.x + pad, wp.y + headerH), ImVec2(wp.x + winSize.x - pad, wp.y + headerH),
                    Col(kBorder), Px(1.0f));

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
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Px2(18.0f, 18.0f));
        if (ImGui::BeginChild("##content_card", ImVec2(cardW, cardH), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav)) {
            switch (g_ActiveTab) {
            case 0:
                DrawPerformanceTab();
                break;
            case 1:
                DrawPvPTab();
                break;
            case 2:
                DrawQolTab();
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
        const float footerY = wp.y + cardY + cardH + Px(9.0f);
        const ImVec4 footerCol(0.95f, 0.96f, 0.98f, 0.40f);
        dl->AddText(body, body->FontSize, ImVec2(wp.x + pad, footerY), Col(footerCol),
                    "Aetherium Client  |  Native DirectX 12  |  v0.1.0");
        const char* closeHint = "Press L to close";
        const ImVec2 closeHintSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, closeHint);
        dl->AddText(body, body->FontSize, ImVec2(wp.x + winSize.x - pad - closeHintSize.x, footerY), Col(footerCol),
                    closeHint);
    }
    ImGui::End();
    return wantClose;
}

} // namespace

void SetUiScale(float scale) {
    scale = std::clamp(scale, 0.75f, 3.0f);
    if (std::fabs(scale - g_UiScale) > 0.001f && g_WindowPosInitialized) {
        const ImVec2 oldSize = Px2(640.0f, 648.0f);
        const ImVec2 oldCenter(g_WindowPos.x + oldSize.x * 0.5f, g_WindowPos.y + oldSize.y * 0.5f);
        g_UiScale = scale;
        const ImVec2 newSize = Px2(640.0f, 648.0f);
        g_WindowPos = ImVec2(oldCenter.x - newSize.x * 0.5f, oldCenter.y - newSize.y * 0.5f);
    } else {
        g_UiScale = scale;
    }
}

float GetUiScale() { return g_UiScale; }

void LoadFonts() {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;

    ImFont* body = TryLoadFont("C:\\Windows\\Fonts\\segoeui.ttf", 17.0f);
    if (body == nullptr) {
        body = AddScaledDefaultFont(atlas);
    }
    ImFont* title = TryLoadFont("C:\\Windows\\Fonts\\seguisb.ttf", 21.0f);
    if (title == nullptr) {
        title = TryLoadFont("C:\\Windows\\Fonts\\segoeui.ttf", 21.0f);
    }
    if (title == nullptr) {
        title = AddScaledDefaultFont(atlas);
    }
    ImFont* value = TryLoadFont("C:\\Windows\\Fonts\\seguisb.ttf", 38.0f);
    if (value == nullptr) {
        value = TryLoadFont("C:\\Windows\\Fonts\\segoeui.ttf", 38.0f);
    }
    if (value == nullptr) {
        value = title;
    }
    g_BodyFont = body;
    g_TitleFont = title != nullptr ? title : body;
    g_ValueFont = value != nullptr ? value : g_TitleFont;
}

void ReloadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.Fonts == nullptr) {
        return;
    }
    io.Fonts->Clear();
    LoadFonts();
    io.Fonts->SetTexID(0);
}

void SetLogoTexture(std::uint64_t textureId, float aspect) {
    g_LogoTexture = static_cast<ImTextureID>(textureId);
    g_LogoAspect = aspect > 0.0f ? aspect : (4.0f / 3.0f);
}

void SetArmourHudState(const ArmourHudSlot slots[4]) {
    for (int i = 0; i < 4; ++i) {
        if (slots == nullptr) {
            g_ArmourSlots[i] = ArmourHudSlot{};
            continue;
        }
        ArmourHudSlot slot = slots[i];
        slot.remaining = std::max(0, slot.remaining);
        slot.maxDurability = std::max(0, slot.maxDurability);
        if (slot.present && slot.maxDurability > 0) {
            slot.remaining = std::min(slot.remaining, slot.maxDurability);
        } else if (!slot.present) {
            slot = ArmourHudSlot{};
        } else {
            slot.remaining = 0;
            slot.maxDurability = 0;
        }
        g_ArmourSlots[i] = slot;
    }
}

void SetArmourHudInventory(int offhandKind, int potions, int arrows) {
    g_ArmourOffhandKind = std::clamp(offhandKind, 0, 3);
    g_ArmourPotionCount = std::max(0, potions);
    g_ArmourArrowCount = std::max(0, arrows);
}

void SetArmourAtlasTexture(std::uint64_t textureId) {
    g_ArmourAtlasReady = textureId != 0;
}

const std::vector<ArmourSpriteCommand>& GetArmourSprites() {
    return g_ArmourSprites;
}

void ApplyTheme() {
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();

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
    style.ScaleAllSizes(g_UiScale);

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
    g_ArmourSprites.clear();
    const bool inWorld = input::IsInWorld();
    UpdateHudMetrics(menuOpen, inWorld);

    DrawPillBadge(injectTickMs, badgeDurationMs);

    // HUD modules only render while the game is in an active world/server.
    // Their positions stay frozen while the ClickGUI is open so they can still
    // be dragged when the player is in a world.
    if (inWorld) {
        if (g_KeystrokesEnabled) {
            DrawKeystrokes(menuOpen);
        }
        if (g_CpsEnabled) {
            DrawCpsWidget(menuOpen);
        }
        if (g_FpsEnabled) {
            DrawFpsWidget(menuOpen);
        }
        if (g_ArmourEnabled) {
            DrawArmourWidget(menuOpen);
        }
        mc::Module* pingCoords = mc::ModuleManager::Get().Find("Ping & Coordinates");
        if (pingCoords != nullptr && pingCoords->IsEnabled()) {
            DrawCoordinatesWidget(menuOpen);
            DrawPingWidget(menuOpen);
        }
        mc::Module* sprint = mc::ModuleManager::Get().Find("Toggle Sprint");
        if (sprint != nullptr && sprint->IsEnabled()) {
            DrawSprintIndicatorPill();
        }
    }

    if (!menuOpen) {
        g_HeaderDrag = false;
        return false;
    }
    return DrawClickGui();
}

} // namespace aetherium::ui
