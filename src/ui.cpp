#include "ui.h"

#include "common.h"
#include "armorhud_assets.h"
#include "armour_icons.h"
#include "input.h"
#include "mc/module.h"
#include "mc/modules/modules.h"

#include "imgui.h"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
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
ImFont* g_SmallFont = nullptr;
ImFont* g_LabelFont = nullptr;
ImFont* g_CoordFont = nullptr;
ImFont* g_PingFont = nullptr;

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
ImVec2 g_ArmourPosNorm(0.0f, 0.0f);
bool g_ArmourPositionUserMoved = false;
// Armour HUD slot data (helmet, chestplate, leggings, boots). Filled every
// frame from real Bedrock memory by overlay.cpp via ui::SetArmourHudState().
// Absent slots render as a dim "--" row; there are no fake defaults.
ArmourHudSlot g_ArmourSlots[4];
int g_ArmourOffhandKind = 0;
int g_ArmourPotionCount = 0;
int g_ArmourArrowCount = 0;
bool g_ArmourAtlasReady = false;
std::vector<ArmourSpriteCommand> g_ArmourSprites;

enum ArmourLayoutMode { ArmourLayoutVertBg = 0, ArmourLayoutVert = 1, ArmourLayoutHorizBg = 2, ArmourLayoutHoriz = 3 };
enum ArmourPositionMode { ArmourPositionHotbar = 0, ArmourPositionHotbarSides = 1, ArmourPositionSides = 2, ArmourPositionCustom = 3 };
enum ArmourDurabilityMode { ArmourDurPercent = 0, ArmourDurBar = 1, ArmourDurLeft = 2, ArmourDurRight = 3, ArmourDurOff = 4 };
enum ArmourWarningMode { ArmourWarnIcon = 0, ArmourWarnCard = 1, ArmourWarnBoth = 2, ArmourWarnOff = 3 };
struct ArmourHudOptions {
    int layout = ArmourLayoutHoriz;
    int position = ArmourPositionHotbar;
    int durability = ArmourDurPercent;
    bool numberColored = true;
    bool showEmpty = true;
    bool showOffhand = true;
    int warning = ArmourWarnIcon;
    bool animations = true;
    int scalePct = 100;
    int offsetX = 0;
    int offsetY = 0;
};
ArmourHudOptions g_ArmourOptions;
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
ImFont* SmallFont() { return g_SmallFont != nullptr ? g_SmallFont : BodyFont(); }
ImFont* LabelFont() { return g_LabelFont != nullptr ? g_LabelFont : SmallFont(); }
ImFont* CoordFont() { return g_CoordFont != nullptr ? g_CoordFont : ValueFont(); }
ImFont* PingFont() { return g_PingFont != nullptr ? g_PingFont : ValueFont(); }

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
                               bool menuOpen, const ImVec2& pixelOffset = ImVec2(0.0f, 0.0f),
                               bool* userMoved = nullptr) {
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
    ctx.pos.x += pixelOffset.x;
    ctx.pos.y += pixelOffset.y;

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
            if (userMoved != nullptr) *userMoved = true;
            const float newX = ctx.pos.x - pixelOffset.x + io.MouseDelta.x;
            const float newY = ctx.pos.y - pixelOffset.y + io.MouseDelta.y;
            if (ctx.rangeX > 0.0f) {
                normPos.x = std::clamp((newX - ctx.margin) / ctx.rangeX, 0.0f, 1.0f);
                ctx.pos.x = ctx.margin + normPos.x * ctx.rangeX + pixelOffset.x;
            }
            if (ctx.rangeY > 0.0f) {
                normPos.y = std::clamp((newY - ctx.margin) / ctx.rangeY, 0.0f, 1.0f);
                ctx.pos.y = ctx.margin + normPos.y * ctx.rangeY + pixelOffset.y;
            }
        }
        if (hovered || active) {
            ImDrawList* dragDl = ImGui::GetWindowDrawList();
            dragDl->AddRect(ctx.pos, ImVec2(ctx.pos.x + size.x, ctx.pos.y + size.y), Col(kBorder, 0.72f), Px(12.0f), 0,
                            Px(1.0f));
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
    ImFont* valueFont = CoordFont();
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
    ImFont* valueFont = PingFont();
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
    if (material >= 1 && material <= 7) {
        return material - 1;
    }
    return 2; // fall back to the iron column
}

// Draws a 16x16 pixel-art armour sprite from the uploaded atlas via the
// overlay's point-sampled custom pipeline. Falls back to the procedural icon
// until the atlas texture is ready.
void DrawArmourSprite(ImDrawList* dl, int piece, int material, bool present, const ImVec2& topLeft, float size,
                      bool dim, bool enchanted, int alphaOverride = -1) {
    if (g_ArmourAtlasReady) {
        const int column = ArmourAtlasColumn(material);
        const ImVec2 clipMin = dl->GetClipRectMin();
        const ImVec2 clipMax = dl->GetClipRectMax();
        ArmourSpriteCommand cmd;
        cmd.x = topLeft.x;
        cmd.y = topLeft.y;
        cmd.w = size;
        cmd.h = size;
        cmd.column = std::clamp(column, 0, armour_icons::kMaterialCount - 1);
        cmd.row = std::clamp(piece, 0, 3);
        const int alpha = alphaOverride >= 0 ? std::clamp(alphaOverride, 0, 255) : (dim ? 96 : 255);
        cmd.rgba = (static_cast<std::uint32_t>(alpha) << 24) | 0x00FFFFFFu;
        cmd.glint = (enchanted && !dim) ? 1.0f : 0.0f;
        const armorhud_assets::AtlasRect uv = armorhud_assets::MinecraftArmourItem(material, piece);
        cmd.hasUv = true;
        cmd.u0 = uv.u0;
        cmd.v0 = uv.v0;
        cmd.u1 = uv.u1;
        cmd.v1 = uv.v1;
        cmd.clipX0 = clipMin.x;
        cmd.clipY0 = clipMin.y;
        cmd.clipX1 = clipMax.x;
        cmd.clipY1 = clipMax.y;
        g_ArmourSprites.push_back(cmd);
        return;
    }
    DrawArmourIcon(dl, piece, topLeft, size / 10.0f, dim, enchanted);
}

void QueueArmourAtlasSprite(ImDrawList* dl, const armorhud_assets::AtlasRect& uv, const ImVec2& topLeft,
                            const ImVec2& size, int alpha = 255, float glint = 0.0f, bool underUi = false) {
    if (!g_ArmourAtlasReady || dl == nullptr || size.x <= 0.0f || size.y <= 0.0f) {
        return;
    }
    const ImVec2 clipMin = dl->GetClipRectMin();
    const ImVec2 clipMax = dl->GetClipRectMax();
    ArmourSpriteCommand cmd;
    cmd.x = topLeft.x;
    cmd.y = topLeft.y;
    cmd.w = size.x;
    cmd.h = size.y;
    cmd.rgba = (static_cast<std::uint32_t>(std::clamp(alpha, 0, 255)) << 24) | 0x00FFFFFFu;
    cmd.glint = glint;
    cmd.underUi = underUi;
    cmd.hasUv = true;
    cmd.u0 = uv.u0;
    cmd.v0 = uv.v0;
    cmd.u1 = uv.u1;
    cmd.v1 = uv.v1;
    cmd.clipX0 = clipMin.x;
    cmd.clipY0 = clipMin.y;
    cmd.clipX1 = clipMax.x;
    cmd.clipY1 = clipMax.y;
    g_ArmourSprites.push_back(cmd);
}

ImVec4 LerpColor(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

// Classic durability gradient: healthy green -> warning yellow -> low red.
ImU32 DurabilityColor(float ratio) {
    const ImVec4 red(0.96f, 0.22f, 0.20f, 1.0f);
    const ImVec4 yellow(1.0f, 0.82f, 0.18f, 1.0f);
    const ImVec4 green(0.28f, 0.90f, 0.24f, 1.0f);
    const float r = std::clamp(ratio, 0.0f, 1.0f);
    const ImVec4 c = r < 0.5f ? LerpColor(red, yellow, r * 2.0f)
                              : LerpColor(yellow, green, (r - 0.5f) * 2.0f);
    return Col(c);
}

// Armour HUD layout uses the vanilla hotbar slot frame as its cell artwork;
// only the metrics, warnings and low-durability highlight are Aetherium UI.
float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

std::uint32_t ArmourRgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(std::clamp(r, 0, 255)) |
           (static_cast<std::uint32_t>(std::clamp(g, 0, 255)) << 8) |
           (static_cast<std::uint32_t>(std::clamp(b, 0, 255)) << 16) |
           (static_cast<std::uint32_t>(std::clamp(a, 0, 255)) << 24);
}

void DrawOffhandPixelIcon(ImDrawList* dl, int kind, const ImVec2& pos, float size, int alpha) {
    if (kind == 2) {
        QueueArmourAtlasSprite(dl, armorhud_assets::GetImage(armorhud_assets::Image::Shield), pos,
                               ImVec2(size, size), alpha);
        return;
    }
    // Original Aetherium 12x12 totem art (0 = empty, 1..5 = palette entries).
    static const char* const totem[12] = {
        "...111111...", "..12222221..", ".1221111121.", ".1213333121.",
        ".1213333121.", ".1221111121.", "..12222221..", "...122221...",
        "..12222221..", ".1221111121.", ".121....121.", "..11....11..",
    };
    static const char* const shield[12] = {
        ".1111111111.", "122222222221", "145555555541", "145555555541",
        "145555555541", "144455555441", "..144444441..", "..144444441..",
        "...1444441...", "...1444441...", "....1441....", ".....11.....",
    };
    const char* const* art = kind == 1 ? totem : shield;
    const float px = size / 12.0f;
    const ImU32 palette[6] = {
        0,
        ArmourRgba(109, 72, 26, alpha),
        ArmourRgba(243, 193, 72, alpha),
        ArmourRgba(62, 199, 100, alpha),
        ArmourRgba(77, 89, 106, alpha),
        ArmourRgba(184, 197, 213, alpha),
    };
    for (int y = 0; y < 12; ++y) {
        for (int x = 0; x < 12; ++x) {
            const char ch = art[y][x];
            if (ch >= '1' && ch <= '5') {
                const ImU32 color = palette[ch - '0'];
                dl->AddRectFilled(ImVec2(pos.x + x * px, pos.y + y * px),
                                  ImVec2(pos.x + (x + 1) * px, pos.y + (y + 1) * px), color);
            }
        }
    }
}

struct ArmourHudCell {
    int piece = 0;
    int material = 0;
    int remaining = 0;
    int maxDurability = 0;
    bool present = false;
    bool enchanted = false;
    bool offhand = false;
};

void DrawArmourWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(240.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }

    ArmourHudOptions& opts = g_ArmourOptions;
    const float scale = static_cast<float>(std::clamp(opts.scalePct, 40, 200)) / 100.0f;
    // The vanilla hotbar slot texture is 20x22 with a 16x16 item interior at
    // (+2,+3). Render it at 3x (60x66) so the 16x16 icon stays large while the
    // durability bar and metric still fit inside the slot.
    const float cellW = Px(60.0f) * scale;
    const float cellH = Px(66.0f) * scale;
    const float slotTexel = Px(3.0f) * scale;
    const bool horizontal = opts.layout == ArmourLayoutHorizBg || opts.layout == ArmourLayoutHoriz;
    const bool sideMode = opts.position == ArmourPositionHotbarSides || opts.position == ArmourPositionSides;
    const bool background = !sideMode && (opts.layout == ArmourLayoutHorizBg || opts.layout == ArmourLayoutVertBg);
    const float gap = 0.0f;
    const float pad = background ? Px(6.0f) * scale : 0.0f;
    const float textSize = Px(10.0f) * scale;

    static bool initialized = false;
    static int oldDurability[4] = { -1, -1, -1, -1 };
    static float shown[5] = {};
    static float hitFlash[4] = {};
    const float dt = std::clamp(io.DeltaTime, 0.0f, 0.1f);
    bool currentPresent[5] = {};
    int currentDurability[4] = { -1, -1, -1, -1 };
    for (int i = 0; i < 4; ++i) {
        currentPresent[i] = g_ArmourSlots[i].present;
        currentDurability[i] = g_ArmourSlots[i].present ? g_ArmourSlots[i].remaining : -1;
    }
    currentPresent[4] = opts.showOffhand && (g_ArmourOffhandKind == 1 || g_ArmourOffhandKind == 2);
    for (int i = 0; i < 5; ++i) {
        if (!opts.animations) {
            shown[i] = currentPresent[i] ? 1.0f : 0.0f;
        } else {
            if (!initialized && currentPresent[i]) shown[i] = 1.0f;
            const float target = currentPresent[i] ? 1.0f : 0.0f;
            const float rate = currentPresent[i] ? 14.0f : 8.0f;
            shown[i] += (target - shown[i]) * std::min(1.0f, dt * rate);
        }
    }
    if (opts.animations && initialized) {
        for (int i = 0; i < 4; ++i) {
            if (currentPresent[i] && oldDurability[i] >= 0 && currentDurability[i] >= 0 &&
                currentDurability[i] < oldDurability[i]) {
                hitFlash[i] = 1.0f;
            }
        }
    }
    for (int i = 0; i < 4; ++i) {
        oldDurability[i] = currentDurability[i];
        hitFlash[i] = std::max(0.0f, hitFlash[i] - dt * 3.8f);
    }
    initialized = true;

    ArmourHudCell cells[5] = {};
    int count = 0;
    for (int i = 0; i < 4; ++i) {
        const ArmourHudSlot& slot = g_ArmourSlots[i];
        const bool fadingOut = opts.animations && !slot.present && shown[i] > 0.03f;
        if (!slot.present && !opts.showEmpty && !fadingOut) continue;
        ArmourHudCell& c = cells[count++];
        c.piece = i;
        c.present = slot.present;
        c.material = slot.material;
        c.remaining = slot.remaining;
        c.maxDurability = slot.maxDurability;
        c.enchanted = slot.enchanted && opts.animations;
    }
    if (currentPresent[4]) {
        ArmourHudCell& c = cells[count++];
        c.offhand = true;
        c.present = true;
        c.piece = 4;
        c.material = g_ArmourOffhandKind;
    }
    if (count == 0) return;

    float itemW[5] = {};
    float itemH[5] = {};
    for (int i = 0; i < count; ++i) {
        itemW[i] = cellW;
        itemH[i] = cellH;
    }
    float contentW = 0.0f;
    float contentH = 0.0f;
    if (horizontal) {
        for (int i = 0; i < count; ++i) {
            contentW += itemW[i] + (i ? gap : 0.0f);
            contentH = std::max(contentH, itemH[i]);
        }
    } else {
        for (int i = 0; i < count; ++i) {
            contentH += itemH[i] + (i ? gap : 0.0f);
            contentW = std::max(contentW, itemW[i]);
        }
    }
    const ImVec2 widgetSize(contentW + pad * 2.0f, contentH + pad * 2.0f);
    const bool customPosition = opts.position == ArmourPositionCustom;
    const ImVec2 offset(Px(static_cast<float>(opts.offsetX)), Px(static_cast<float>(opts.offsetY)));
    DragContext ctx{};
    ImVec2 minPos{};
    if (!sideMode) {
        if (!g_ArmourPositionUserMoved) {
            const float margin = Px(22.0f);
            const float rangeX = std::max(0.0f, io.DisplaySize.x - margin * 2.0f - widgetSize.x);
            const float rangeY = std::max(0.0f, io.DisplaySize.y - margin * 2.0f - widgetSize.y);
            float desiredX = io.DisplaySize.x * 0.5f - widgetSize.x * 0.5f;
            float desiredY = io.DisplaySize.y - Px(112.0f) - widgetSize.y * 0.5f;
            if (!customPosition) {
                // Anchor like the vanilla Minecraft hotbar: bottom-center of the screen.
                desiredX = io.DisplaySize.x * 0.5f - widgetSize.x * 0.5f;
                desiredY = io.DisplaySize.y - Px(12.0f) - widgetSize.y;
            }
            g_ArmourPosNorm.x = rangeX > 0.0f ? std::clamp((desiredX - margin) / rangeX, 0.0f, 1.0f) : 0.5f;
            g_ArmourPosNorm.y = rangeY > 0.0f ? std::clamp((desiredY - margin) / rangeY, 0.0f, 1.0f) : 1.0f;
        }
        ctx = BeginHudWidgetDrag("##ArmourDrag", "##armour_drag", g_ArmourPosNorm, widgetSize,
                                 menuOpen, offset, &g_ArmourPositionUserMoved);
        minPos = ctx.pos;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 maxPos = Add(minPos, widgetSize);
    if (!sideMode && background) {
        dl->AddRectFilled(Add(minPos, ImVec2(0.0f, Px(2.0f) * scale)), Add(maxPos, ImVec2(0.0f, Px(2.0f) * scale)),
                          IM_COL32(0, 0, 0, 44), Px(9.0f) * scale);
        dl->AddRectFilled(minPos, maxPos, Col(ImVec4(0.04f, 0.04f, 0.05f, 0.68f)), Px(9.0f) * scale);
        dl->AddRect(minPos, maxPos, Col(kBorder, 0.82f), Px(9.0f) * scale, 0, Px(1.0f) * scale);
    }

    const float hotbarCenterX = io.DisplaySize.x * 0.5f;
    const float hotbarCenterY = io.DisplaySize.y - Px(52.0f);
    const float hotbarHalfWidth = Px(180.0f);
    const float sideGap = Px(8.0f);
    const float leftSideX = hotbarCenterX - hotbarHalfWidth - sideGap - cellW + offset.x;
    const float rightSideX = hotbarCenterX + hotbarHalfWidth + sideGap + offset.x;
    const float pairStartY =
        std::min(hotbarCenterY - cellH, io.DisplaySize.y - Px(12.0f) - cellH * 2.0f) + offset.y;
    const float upperSideY = pairStartY;
    const float lowerSideY = pairStartY + cellH;
    float cursorX = minPos.x + pad;
    float cursorY = minPos.y + pad;
    int lowCount = 0;
    int lowPieces[4] = {};
    for (int i = 0; i < count; ++i) {
        const ArmourHudCell& c = cells[i];
        float blockX = horizontal ? cursorX : minPos.x + pad;
        float blockY = horizontal ? minPos.y + pad : cursorY;
        if (sideMode) {
            if (c.offhand) {
                blockX = rightSideX + cellW + sideGap;
                blockY = std::clamp(hotbarCenterY - cellH * 0.5f, Px(22.0f),
                                    io.DisplaySize.y - Px(12.0f) - cellH) + offset.y;
            } else if (c.piece == 0 || c.piece == 1) {
                blockX = leftSideX;
                blockY = c.piece == 0 ? upperSideY : lowerSideY;
            } else {
                blockX = rightSideX;
                blockY = c.piece == 2 ? upperSideY : lowerSideY;
            }
        }
        const ImVec2 boxMin(blockX, blockY);
        const ImVec2 boxMax(blockX + cellW, blockY + cellH);
        // Interior of the 20x22 hotbar slot texture: 16x16 starting at +2,+3.
        const ImVec2 innerMin(boxMin.x + 2.0f * slotTexel, boxMin.y + 3.0f * slotTexel);
        const ImVec2 innerMax(innerMin.x + 16.0f * slotTexel, innerMin.y + 16.0f * slotTexel);
        const bool dim = !c.present;
        const float presence = c.offhand ? 1.0f : std::clamp(shown[c.piece], 0.0f, 1.0f);
        const float pop = opts.animations && c.present ? (0.82f + 0.18f * EaseOutCubic(presence)) : 1.0f;
        const bool hasDura = c.present && c.maxDurability > 0 && !c.offhand;
        const float ratio = hasDura ? std::clamp(static_cast<float>(c.remaining) / c.maxDurability, 0.0f, 1.0f) : 0.0f;
        const bool low = hasDura && ratio <= 0.20f;
        const bool drawCell = opts.position != ArmourPositionSides;

        const float iconSize = Px(32.0f) * scale * pop;
        const float barH = Px(3.0f) * scale;
        const bool showMetric = !c.offhand &&
                                (opts.durability == ArmourDurPercent || opts.durability == ArmourDurLeft ||
                                 opts.durability == ArmourDurRight);
        const bool showBar = hasDura && opts.durability != ArmourDurOff;

        if (drawCell) {
            if (g_ArmourAtlasReady) {
                QueueArmourAtlasSprite(dl, armorhud_assets::HotbarSlot(0), boxMin, ImVec2(cellW, cellH), 255, 0.0f,
                                       true);
            } else {
                const ImU32 slotFill = c.present ? ArmourRgba(20, 22, 27, 238) : ArmourRgba(15, 16, 20, 210);
                const ImU32 slotBorder = low ? Col(kCrimson, 0.95f) : Col(kBorder, c.present ? 0.92f : 0.42f);
                dl->AddRectFilled(boxMin, boxMax, slotFill, Px(4.0f) * scale);
                dl->AddRect(boxMin, boxMax, slotBorder, Px(4.0f) * scale, 0,
                            (low ? Px(1.5f) : Px(1.0f)) * scale);
            }
            if (low && g_ArmourAtlasReady) {
                dl->AddRect(ImVec2(boxMin.x - Px(1.0f) * scale, boxMin.y - Px(1.0f) * scale),
                            ImVec2(boxMax.x + Px(1.0f) * scale, boxMax.y + Px(1.0f) * scale),
                            Col(kCrimson, 0.95f), 0.0f, 0, Px(1.5f) * scale);
            }
            if (!c.offhand && c.piece < 4 && hitFlash[c.piece] > 0.01f) {
                const int a = static_cast<int>(hitFlash[c.piece] * 96.0f);
                dl->AddRectFilled(innerMin, innerMax, ArmourRgba(255, 75, 66, a));
            }
        }

        // Icons sit in the upper part of the interior when a footer (metric /
        // bar) is shown, otherwise centred in the interior.
        const float iconCenterY = boxMin.y + (showMetric || showBar ? Px(26.0f) : Px(33.0f)) * scale;
        const ImVec2 iconPos(boxMin.x + (cellW - iconSize) * 0.5f, iconCenterY - iconSize * 0.5f);
        const float fade = opts.animations ? (c.present ? 0.50f + 0.50f * presence : presence) : 1.0f;
        const int alpha = c.present ? static_cast<int>(255.0f * std::clamp(fade, 0.0f, 1.0f))
                                    : (opts.showEmpty ? 88 : static_cast<int>(255.0f * std::clamp(presence, 0.0f, 1.0f)));
        if (c.offhand) {
            DrawOffhandPixelIcon(dl, c.material, iconPos, iconSize, alpha);
        } else if (c.present || (!opts.showEmpty && presence > 0.03f)) {
            DrawArmourSprite(dl, c.piece, c.material, c.present, iconPos, iconSize, dim, c.enchanted, alpha);
        }

        const ImU32 numberColor = hasDura ? (opts.numberColored ? DurabilityColor(ratio) : Col(kSilver))
                                          : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.42f));
        if (showMetric) {
            const float metricCenterY = boxMin.y + Px(46.5f) * scale;
            if (opts.durability == ArmourDurPercent && hasDura) {
                const int percent = std::clamp(static_cast<int>(std::lround(ratio * 100.0f)), 0, 100);
                if (percent > 0) {
                    // Tile is 88x56 with the glyph occupying rows 19..39; render
                    // it at 24px tall so the visible digits match the HUD font.
                    const float numberH = Px(24.0f) * scale;
                    const float numberW = numberH * (88.0f / 56.0f);
                    QueueArmourAtlasSprite(dl, armorhud_assets::PercentNumber(percent, !opts.numberColored),
                                           ImVec2(boxMin.x + (cellW - numberW) * 0.5f, metricCenterY - numberH * 0.5f),
                                           ImVec2(numberW, numberH));
                } else {
                    const char* zero = "0%";
                    const ImVec2 ts = SmallFont()->CalcTextSizeA(textSize, FLT_MAX, 0.0f, zero);
                    dl->AddText(SmallFont(), textSize,
                                ImVec2(boxMin.x + (cellW - ts.x) * 0.5f, metricCenterY - ts.y * 0.5f), numberColor,
                                zero);
                }
            } else if (opts.durability == ArmourDurLeft || opts.durability == ArmourDurRight) {
                char points[16] = {};
                if (hasDura) std::snprintf(points, sizeof(points), "%d", c.remaining);
                else std::snprintf(points, sizeof(points), "--");
                const ImVec2 ts = SmallFont()->CalcTextSizeA(textSize, FLT_MAX, 0.0f, points);
                const float textX = opts.durability == ArmourDurLeft
                                        ? innerMin.x + 1.0f * slotTexel
                                        : innerMax.x - 1.0f * slotTexel - ts.x;
                dl->AddText(SmallFont(), textSize, ImVec2(textX, metricCenterY - ts.y * 0.5f), numberColor, points);
            }
        }
        if (showBar) {
            const float barX = innerMin.x + 1.0f * slotTexel;
            const float barW = 14.0f * slotTexel;
            const float barY = innerMin.y + (14.0f * slotTexel + 0.5f * slotTexel);
            dl->AddRectFilled(ImVec2(barX - Px(1.0f) * scale, barY - Px(1.0f) * scale),
                              ImVec2(barX + barW + Px(1.0f) * scale, barY + barH + Px(1.0f) * scale),
                              IM_COL32(0, 0, 0, 190));
            QueueArmourAtlasSprite(dl, armorhud_assets::GetImage(armorhud_assets::Image::DarkBar),
                                   ImVec2(barX, barY), ImVec2(barW, barH));
            if (ratio > 0.0f) {
                const int percent = std::clamp(static_cast<int>(std::lround(ratio * 100.0f)), 1, 100);
                QueueArmourAtlasSprite(dl, armorhud_assets::BarColor(percent), ImVec2(barX, barY),
                                       ImVec2(barW * ratio, barH));
            }
        }
        if (low) {
            lowPieces[lowCount++] = c.piece;
            if (opts.warning == ArmourWarnIcon || opts.warning == ArmourWarnBoth) {
                const float pulse = opts.animations
                                        ? 0.75f + 0.25f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 7.0f))
                                        : 1.0f;
                const float side = Px(15.0f) * scale;
                QueueArmourAtlasSprite(dl, armorhud_assets::GetImage(armorhud_assets::Image::Exclaim),
                                       ImVec2(boxMax.x - side - Px(1.0f) * scale, boxMin.y + Px(1.0f) * scale),
                                       ImVec2(side, side), static_cast<int>(255.0f * pulse));
            }
        }

        if (!sideMode) {
            if (horizontal) cursorX += itemW[i] + gap;
            else cursorY += itemH[i] + gap;
        }
    }

    const bool cardVisible = lowCount > 0 && (opts.warning == ArmourWarnCard || opts.warning == ArmourWarnBoth);
    static float cardAlpha = 0.0f;
    const float targetAlpha = cardVisible ? 1.0f : 0.0f;
    cardAlpha += (targetAlpha - cardAlpha) * std::min(1.0f, dt * 8.0f);
    if (cardAlpha > 0.02f && lowCount > 0) {
        const int cardsToDraw = std::min(lowCount, 4);
        const float cardW = Px(160.0f) * scale;
        const float cardH = Px(24.0f) * scale;
        const float cardGap = Px(4.0f) * scale;
        const float totalH = cardsToDraw * cardH + (cardsToDraw - 1) * cardGap;
        const float startY = Px(68.0f) - totalH * 0.5f;
        for (int i = 0; i < cardsToDraw; ++i) {
            const float y = startY + i * (cardH + cardGap);
            QueueArmourAtlasSprite(dl, armorhud_assets::WarningCard(lowPieces[i]),
                                   ImVec2(io.DisplaySize.x * 0.5f - cardW * 0.5f, y), ImVec2(cardW, cardH),
                                   static_cast<int>(255.0f * std::clamp(cardAlpha, 0.0f, 1.0f)));
        }
    }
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
    const float slotH = Px(42.0f);
    const float slotW = slotH * (20.0f / 22.0f);
    const float totalW = slotW * 4.0f;
    const float x0 = previewMin.x + (previewMax.x - previewMin.x - totalW) * 0.5f;
    const float y0 = previewMin.y + (previewMax.y - previewMin.y - slotH) * 0.5f;
    for (int i = 0; i < 4; ++i) {
        const ImVec2 cellMin(x0 + static_cast<float>(i) * slotW, y0);
        const bool present = g_ArmourSlots[i].present;
        if (g_ArmourAtlasReady) {
            // Queued before the icon so the preview renders frame then icon.
            QueueArmourAtlasSprite(dl, armorhud_assets::HotbarSlot(0), cellMin, ImVec2(slotW, slotH));
        } else {
            dl->AddRectFilled(cellMin, ImVec2(cellMin.x + slotW, cellMin.y + slotH),
                              ArmourRgba(18, 19, 23, 205), Px(4.0f));
            dl->AddRect(cellMin, ImVec2(cellMin.x + slotW, cellMin.y + slotH), Col(kBorder, 0.62f), Px(4.0f));
        }
        if (present) {
            // 16x16 interior of the 20x22 hotbar slot at +2,+3.
            const float iconSize = slotW * (16.0f / 20.0f);
            const ImVec2 iconPos(cellMin.x + slotW * (2.0f / 20.0f), cellMin.y + slotH * (3.0f / 22.0f));
            DrawArmourSprite(dl, i, g_ArmourSlots[i].material, true, iconPos, iconSize, false,
                             g_ArmourSlots[i].enchanted);
        }
    }
}

void DrawCoordinatesWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(300.0f) || io.DisplaySize.y < Px(200.0f)) {
        return;
    }
    const mc::CoordinatesSample sample = mc::GetCoordinatesSample();
    const ImVec2 size = Px2(372.0f, 116.0f);
    DragContext ctx = BeginHudWidgetDrag("##CoordsDrag", "##coords_drag", g_CoordsPosNorm, size, menuOpen);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    ImFont* valueFont = CoordFont();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);
    DrawGlassWidgetPanel(dl, minPos, maxPos);
    dl->AddText(body, body->FontSize, Add(minPos, Px2(16.0f, 10.0f)), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.68f)),
                "COORDINATES");
    char text[96] = {};
    if (sample.valid) {
        std::snprintf(text, sizeof(text), "X %.1f  Y %.1f  Z %.1f", sample.x, sample.y, sample.z);
    } else {
        std::snprintf(text, sizeof(text), "X --  Y --  Z --");
    }
    dl->AddText(valueFont, valueFont->FontSize, Add(minPos, Px2(16.0f, 46.0f)),
                sample.valid ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.40f)), text);
}

void DrawPingWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(240.0f) || io.DisplaySize.y < Px(200.0f)) {
        return;
    }
    const mc::CoordinatesSample sample = mc::GetCoordinatesSample();
    const ImVec2 size = Px2(204.0f, 116.0f);
    DragContext ctx = BeginHudWidgetDrag("##PingDrag", "##ping_drag", g_PingPosNorm, size, menuOpen);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* body = BodyFont();
    ImFont* valueFont = PingFont();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);
    DrawGlassWidgetPanel(dl, minPos, maxPos);
    dl->AddText(body, body->FontSize, Add(minPos, Px2(16.0f, 10.0f)), Col(ImVec4(0.95f, 0.96f, 0.98f, 0.68f)), "PING");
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
    dl->AddText(valueFont, valueFont->FontSize, Add(minPos, Px2(16.0f, 52.0f)), color, text);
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

bool OptionChip(const char* id, const char* label, bool selected, const ImVec2& size) {
    ImGui::PushID(id);
    ImGui::PushID(label);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##option_chip", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 bg = selected ? Col(kCrimson) : (hovered ? Col(ImVec4(0.17f, 0.17f, 0.20f, 0.78f))
                                                       : Col(ImVec4(kCard.x, kCard.y, kCard.z, 0.72f)));
    const ImU32 border = selected ? Col(ImVec4(1.0f, 0.48f, 0.48f, 0.58f)) : Col(kBorder, hovered ? 1.7f : 1.0f);
    const ImU32 text = selected || hovered ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.72f));
    dl->AddRectFilled(p, Add(p, size), bg, Px(7.0f));
    dl->AddRect(p, Add(p, size), border, Px(7.0f), 0, Px(1.0f));
    ImFont* font = LabelFont();
    const float fs = Px(12.5f);
    const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
    dl->AddText(font, fs, ImVec2(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f), text, label);
    ImGui::PopID();
    ImGui::PopID();
    return clicked;
}

void ToggleOptionChip(const char* id, const char* label, bool* value, const ImVec2& size) {
    char text[64] = {};
    std::snprintf(text, sizeof(text), "%s %s", label, *value ? "ON" : "OFF");
    if (OptionChip(id, text, *value, size)) {
        *value = !*value;
    }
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
    const ImU32 border = hovered ? Col(ImVec4(0.95f, 0.96f, 0.98f, 0.58f)) : Col(kBorder, 0.84f);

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
                          "Only active in a world or server. Scroll for Armour HUD style settings.");

    const float gap = Px(12.0f);
    const float cardW = (width - gap) * 0.5f;
    const float cardH = Px(168.0f);
    const float rowGap = Px(12.0f);
    const float cardsY = y + Px(96.0f);
    const float secondRowY = cardsY + cardH + rowGap;
    const float thirdRowY = secondRowY + cardH + rowGap;
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.95f, 0.96f, 0.98f, 0.42f);

    {
        const ImVec2 cardMin(x, cardsY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Keystrokes", "WASD / Shift / Space");
        DrawKeystrokesPreview(dl, geo.previewMin, geo.previewMax);
        const char* status = !g_KeystrokesEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_KeystrokesEnabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawCardToggleRow(cardMin, cardSize, "##keystrokes_toggle", &g_KeystrokesEnabled, &g_KeystrokesAnim,
                          status, statusColor);
    }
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
    {
        const ImVec2 cardMin(x + cardW + gap, secondRowY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Armour HUD", "Live durability / enchant state");
        DrawArmourPreview(dl, geo.previewMin, geo.previewMax);
        const char* status = !g_ArmourEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_ArmourEnabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawCardToggleRow(cardMin, cardSize, "##armour_toggle", &g_ArmourEnabled, &g_ArmourAnim, status, statusColor);
    }
    {
        const ImVec2 cardMin(x, thirdRowY);
        const ImVec2 cardSize(cardW, cardH);
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, "Ping & Coordinates",
                                               "Draggable XYZ and RakNet ping widgets");
        mc::CoordinatesSample sample = mc::GetCoordinatesSample();
        char coordText[64] = {};
        char pingText[32] = {};
        if (sample.valid) std::snprintf(coordText, sizeof(coordText), "X %.0f  Y %.0f  Z %.0f", sample.x, sample.y, sample.z);
        else std::snprintf(coordText, sizeof(coordText), "X --  Y --  Z --");
        if (sample.pingMs >= 0) std::snprintf(pingText, sizeof(pingText), "%d ms", sample.pingMs);
        else std::snprintf(pingText, sizeof(pingText), "-- ms");
        DrawCenteredText(dl, CoordFont(), CoordFont()->FontSize, geo.previewMin, geo.previewMax, Col(kSilver), coordText);
        const ImVec2 pingSize = LabelFont()->CalcTextSizeA(LabelFont()->FontSize, FLT_MAX, 0.0f, pingText);
        dl->AddText(LabelFont(), LabelFont()->FontSize,
                    ImVec2(geo.previewMax.x - Px(10.0f) - pingSize.x, geo.previewMax.y - Px(18.0f)),
                    sample.pingMs >= 0 ? Col(ImVec4(0.75f, 0.90f, 0.98f, 1.0f))
                                       : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.38f)), pingText);
        mc::Module* module = mc::ModuleManager::Get().Find("Ping & Coordinates");
        const bool enabled = module != nullptr && module->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? kCrimson : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##ping_coords_module", module, &g_PingCoordsAnim, status,
                                statusColor);
    }
    {
        ArmourHudOptions& o = g_ArmourOptions;
        const float panelY = thirdRowY + cardH + rowGap;
        const float panelH = Px(340.0f);
        const ImVec2 p(x, panelY);
        const ImVec2 q(x + width, panelY + panelH);
        dl->AddRectFilled(p, q, Col(ImVec4(0.04f, 0.04f, 0.05f, 0.52f)), Px(11.0f));
        dl->AddRect(p, q, Col(kBorder, 0.84f), Px(11.0f), 0, Px(1.0f));
        dl->AddText(TitleFont(), TitleFont()->FontSize, Add(p, Px2(14.0f, 10.0f)), Col(kSilver),
                    "Armour HUD Style");
        dl->AddText(SmallFont(), SmallFont()->FontSize, Add(p, Px2(14.0f, 38.0f)),
                    Col(ImVec4(0.95f, 0.96f, 0.98f, 0.55f)),
                    "Choose layout, durability readout, warnings, animation, scale and position.");

        const float labelX = p.x + Px(14.0f);
        const float controlsX = p.x + Px(112.0f);
        const float positionRow = panelY + Px(66.0f);
        const float rowGapY = Px(36.0f);
        const float row0 = positionRow + rowGapY;
        const float chipH = Px(28.0f);
        const float chipGap = Px(4.0f);
        ImFont* lab = LabelFont();
        const ImU32 labCol = Col(ImVec4(0.95f, 0.96f, 0.98f, 0.72f));
        auto drawLabel = [&](const char* text, float yrow) {
            dl->AddText(lab, lab->FontSize, ImVec2(labelX, yrow + Px(6.0f)), labCol, text);
        };

        drawLabel("Position", positionRow);
        const char* positions[4] = { "Hotbar", "Hotbar+Sides", "Sides", "Custom" };
        const float positionW = Px(104.0f);
        for (int i = 0; i < 4; ++i) {
            ImGui::SetCursorScreenPos(ImVec2(controlsX + i * (positionW + chipGap), positionRow));
            if (OptionChip("##armor_position", positions[i], o.position == i, ImVec2(positionW, chipH))) {
                o.position = i;
                g_ArmourPositionUserMoved = false;
            }
        }

        drawLabel("Layout", row0);
        const char* layouts[4] = { "Vert BG", "Vert", "Horiz BG", "Horiz" };
        const float layoutW = Px(98.0f);
        for (int i = 0; i < 4; ++i) {
            ImGui::SetCursorScreenPos(ImVec2(controlsX + i * (layoutW + chipGap), row0));
            if (OptionChip("##armor_layout", layouts[i], o.layout == i, ImVec2(layoutW, chipH))) o.layout = i;
        }

        const float row1 = row0 + rowGapY;
        drawLabel("Durability", row1);
        const char* durModes[5] = { "Percent", "Bar", "Left", "Right", "Off" };
        const float durW = Px(72.0f);
        for (int i = 0; i < 5; ++i) {
            ImGui::SetCursorScreenPos(ImVec2(controlsX + i * (durW + chipGap), row1));
            if (OptionChip("##armor_durability", durModes[i], o.durability == i, ImVec2(durW, chipH))) o.durability = i;
        }

        const float row2 = row1 + rowGapY;
        drawLabel("Numbers", row2);
        ImGui::SetCursorScreenPos(ImVec2(controlsX, row2));
        if (OptionChip("##number_colored", "Colored", o.numberColored, ImVec2(Px(82.0f), chipH))) o.numberColored = true;
        ImGui::SetCursorScreenPos(ImVec2(controlsX + Px(86.0f), row2));
        if (OptionChip("##number_white", "White", !o.numberColored, ImVec2(Px(82.0f), chipH))) o.numberColored = false;
        const float warnX = p.x + Px(362.0f);
        dl->AddText(lab, lab->FontSize, ImVec2(warnX - Px(76.0f), row2 + Px(6.0f)), labCol, "Warning");
        const char* warns[4] = { "Icon", "Card", "Both", "Off" };
        for (int i = 0; i < 4; ++i) {
            ImGui::SetCursorScreenPos(ImVec2(warnX + i * Px(52.0f), row2));
            if (OptionChip("##armor_warning", warns[i], o.warning == i, ImVec2(Px(49.0f), chipH))) o.warning = i;
        }

        const float row3 = row2 + rowGapY;
        drawLabel("Display", row3);
        const float toggleW = Px(132.0f);
        ImGui::SetCursorScreenPos(ImVec2(controlsX, row3));
        ToggleOptionChip("##show_empty", "Empty", &o.showEmpty, ImVec2(toggleW, chipH));
        ImGui::SetCursorScreenPos(ImVec2(controlsX + toggleW + chipGap, row3));
        ToggleOptionChip("##show_offhand", "Offhand", &o.showOffhand, ImVec2(toggleW, chipH));
        ImGui::SetCursorScreenPos(ImVec2(controlsX + (toggleW + chipGap) * 2.0f, row3));
        ToggleOptionChip("##armor_animations", "Animations", &o.animations, ImVec2(toggleW, chipH));

        const float sliderLabelY = row3 + Px(39.0f);
        const float sliderY = sliderLabelY + Px(20.0f);
        const float sliderGap = Px(10.0f);
        const float sliderW = (width - (controlsX - x) - Px(14.0f) - sliderGap * 2.0f) / 3.0f;
        const char* sliderLabels[3] = { "Scale (40-200%)", "Position X", "Position Y" };
        for (int i = 0; i < 3; ++i) {
            const float sx = controlsX + i * (sliderW + sliderGap);
            dl->AddText(SmallFont(), SmallFont()->FontSize, ImVec2(sx, sliderLabelY),
                        Col(ImVec4(0.95f, 0.96f, 0.98f, 0.62f)), sliderLabels[i]);
        }
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.04f, 0.04f, 0.05f, 0.68f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.12f, 0.12f, 0.15f, 0.76f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.16f, 0.16f, 0.20f, 0.82f));
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, kCrimson);
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
        ImGui::SetCursorScreenPos(ImVec2(controlsX, sliderY));
        ImGui::SetNextItemWidth(sliderW);
        ImGui::SliderInt("##armor_scale", &o.scalePct, 40, 200, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        o.scalePct = std::clamp(((o.scalePct + 2) / 5) * 5, 40, 200);
        ImGui::SetCursorScreenPos(ImVec2(controlsX + sliderW + sliderGap, sliderY));
        ImGui::SetNextItemWidth(sliderW);
        ImGui::SliderInt("##armor_offset_x", &o.offsetX, -400, 400, "%d px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetCursorScreenPos(ImVec2(controlsX + 2.0f * (sliderW + sliderGap), sliderY));
        ImGui::SetNextItemWidth(sliderW);
        ImGui::SliderInt("##armor_offset_y", &o.offsetY, -150, 150, "%d px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopStyleColor(5);

        ImGui::SetCursorScreenPos(ImVec2(x, panelY + panelH + Px(10.0f)));
        ImGui::Dummy(ImVec2(width, Px(2.0f)));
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

    ImFont* body = TryLoadFont("C:/Windows/Fonts/segoeui.ttf", 17.0f);
    if (body == nullptr) {
        body = AddScaledDefaultFont(atlas);
    }
    ImFont* title = TryLoadFont("C:/Windows/Fonts/seguisb.ttf", 21.0f);
    if (title == nullptr) {
        title = TryLoadFont("C:/Windows/Fonts/segoeui.ttf", 21.0f);
    }
    if (title == nullptr) {
        title = AddScaledDefaultFont(atlas);
    }
    ImFont* value = TryLoadFont("C:/Windows/Fonts/seguisb.ttf", 38.0f);
    if (value == nullptr) {
        value = TryLoadFont("C:/Windows/Fonts/segoeui.ttf", 38.0f);
    }
    if (value == nullptr) {
        value = title;
    }

    g_BodyFont = body;
    g_TitleFont = title != nullptr ? title : body;
    g_ValueFont = value != nullptr ? value : g_TitleFont;
    g_SmallFont = body;
    g_LabelFont = body;
    g_CoordFont = value;
    g_PingFont = value;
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
    }

    if (!menuOpen) {
        g_HeaderDrag = false;
        return false;
    }
    return DrawClickGui();
}

} // namespace aetherium::ui
