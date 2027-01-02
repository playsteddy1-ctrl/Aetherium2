#include "ui.h"

#include "common.h"
#include "ui_font_data.h"
#include "armorhud_assets.h"
#include "armour_icons.h"
#include "input.h"
#include "mc/module.h"
#include "mc/modules/better_hunger.h"
#include "mc/modules/modules.h"
#include "render/motion_blur.h"
#include "sdk/block_outlines.h"
#include "sdk/combo_counter.h"
#include "sdk/crosshair.h"
#include "sdk/fullbright.h"
#include "sdk/java_chat.h"
#include "sdk/java_chat/core.h"
#include "sdk/tnt_timer.h"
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
using namespace aetherium::java_chat;

namespace {

// ---------------------------------------------------------------------------
// Aetherium soft "Glacier & Graphite" translucent glass palette
// ---------------------------------------------------------------------------
const ImVec4 kObsidian(0.025f, 0.030f, 0.040f, 0.80f); // Deep graphite glass
const ImVec4 kCard(0.055f, 0.065f, 0.080f, 0.82f);     // Soft module card
const ImVec4 kCardInner(0.036f, 0.043f, 0.055f, 0.76f); // Inset settings panel
const ImVec4 kBorder(0.86f, 0.91f, 0.98f, 0.12f);      // Cool paper-white border
const ImVec4 kSilver(0.96f, 0.97f, 0.99f, 1.00f);      // Soft white text
const ImVec4 kMuted(0.84f, 0.88f, 0.94f, 0.58f);       // Secondary text
const ImVec4 kDanger(0.94f, 0.27f, 0.27f, 1.00f);      // Warning red (semantic only)

// The client accent is driven live by one hue slider in the ClickGUI header.
float g_AccentHue = 202.0f;

ImVec4 Accent() {
    float r = 0.0f, g = 0.0f, b = 0.0f;
    ImGui::ColorConvertHSVtoRGB(std::fmod(std::max(0.0f, g_AccentHue), 360.0f) / 360.0f, 0.33f, 0.96f, r, g, b);
    return ImVec4(r, g, b, 1.0f);
}
ImVec4 AccentHover() {
    float r = 0.0f, g = 0.0f, b = 0.0f;
    ImGui::ColorConvertHSVtoRGB(std::fmod(std::max(0.0f, g_AccentHue), 360.0f) / 360.0f, 0.24f, 1.0f, r, g, b);
    return ImVec4(r, g, b, 1.0f);
}
ImVec4 AccentSoftColor(float alpha) {
    ImVec4 c = Accent();
    c.w = std::clamp(alpha, 0.0f, 1.0f);
    return c;
}
ImVec4 OnAccent() {
    const ImVec4 c = Accent();
    const float lum = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    return lum > 0.55f ? ImVec4(0.035f, 0.050f, 0.075f, 1.0f) : ImVec4(0.97f, 0.98f, 1.0f, 1.0f);
}
ImVec4 MixCol(const ImVec4& a, const ImVec4& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                  a.w + (b.w - a.w) * t);
}

const char* const kTabNames[4] = { "Performance", "PvP", "QoL", "HUD" };

float g_UiScale = 1.0f;

float Px(float value) { return value * g_UiScale; }
ImVec2 Px2(float x, float y) { return ImVec2(x * g_UiScale, y * g_UiScale); }

ImFont* g_BodyFont = nullptr;
ImFont* g_TitleFont = nullptr;
ImFont* g_ValueFont = nullptr;
ImFont* g_ValueMidFont = nullptr;
ImFont* g_SmallFont = nullptr;
ImFont* g_LabelFont = nullptr;
ImFont* g_PreviewTitleFont = nullptr;
ImFont* g_TinyFont = nullptr;
ImFont* g_CoordFont = nullptr;
ImFont* g_PingFont = nullptr;
ImFont* g_HudValueFont = nullptr;
ImFont* g_HudKeyFont = nullptr;

// Embedded Aetherium logo texture; 0 until overlay.cpp uploads it.
ImTextureID g_LogoTexture = 0;
float g_LogoAspect = 81.0f / 60.0f;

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
float g_BetterHungerAnim = 1.0f;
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

// Per-widget HUD scales (resizable by dragging each widget's bottom-right
// corner while the ClickGUI is open, or from its module card's settings).
float g_KeystrokesScale = 1.0f;
float g_CpsScale = 1.0f;
float g_FpsScale = 1.0f;
float g_CoordsScale = 1.0f;
float g_PingScale = 1.0f;
// Per-widget background opacity (0 = fully transparent, 1 = solid).
float g_KeystrokesBgOpacity = 0.55f;
float g_CpsBgOpacity = 0.55f;
float g_FpsBgOpacity = 0.55f;
float g_CoordsBgOpacity = 0.55f;
float g_PingBgOpacity = 0.55f;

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
    float scale = 1.0f;
    float backgroundOpacity = 0.60f;
    int offsetX = 0;
    int offsetY = 0;
};
ArmourHudOptions g_ArmourOptions;
ImVec2 g_CoordsPosNorm(0.0f, 0.0f);
ImVec2 g_PingPosNorm(0.0f, 0.14f);
float g_ZoomAnim = 0.0f;
float g_FreelookAnim = 0.0f;
float g_SprintAnim = 0.0f;
float g_CoordinatesAnim = 0.0f;
float g_PingAnim = 0.0f;
// Motion Blur card toggle animations (master + only-while-in-world setting).
float g_MotionBlurAnim = 0.0f;
float g_MotionBlurWorldAnim = 1.0f;
// Block Outlines card toggle animations (master + Box Fill / Chroma settings).
float g_BlockOutlinesAnim = 0.0f;
float g_BlockOutlinesFillAnim = 1.0f;
float g_BlockOutlinesChromaAnim = 0.0f;
// Fullbright card toggle animation and click-to-bind hotkey state.
float g_FullbrightAnim = 0.0f;
bool g_FullbrightBinding = false;
bool g_FullbrightKeyWasDown[256] = {};
// Custom Crosshair card animations plus the dedicated pixel-editor state.
float g_CrosshairAnim = 0.0f;
float g_CrosshairHideVanillaAnim = 1.0f;
float g_CrosshairThirdPersonAnim = 0.0f;
float g_CrosshairAttackScaleAnim = 0.0f;
// TNT Timer card toggle animations (master + fuse bar / distance scaling rows).
float g_TntTimerAnim = 0.0f;
float g_TntTimerBarAnim = 1.0f;
float g_TntTimerScaleAnim = 1.0f;
// Combo Counter widget state.
float g_ComboAnim = 0.0f;
float g_ComboPlayersOnlyAnim = 1.0f;
float g_ComboSessionBestAnim = 1.0f;
float g_ComboHideZeroAnim = 1.0f;
float g_ComboScale = 1.0f;
float g_ComboBgOpacity = 0.55f;
ImVec2 g_ComboPosNorm(1.0f, 0.30f);
// Java Chat widget state.
float g_JavaChatAnim = 0.0f;
bool g_JavaChatInputOpen = false;
std::string g_JavaChatInputText;
int g_JavaChatInputCaret = 0;
double g_JavaChatInputOpenMs = 0.0;
std::string g_JavaChatSearchQuery;
bool g_JavaChatSearchFocused = false;
float g_JavaChatScroll = 0.0f;
bool g_CrosshairEditorOpen = false;
struct CrosshairEditorState {
    float brushColor[4] = { 239.0f / 255.0f, 68.0f / 255.0f, 68.0f / 255.0f, 1.0f };
    bool mirrorX = false;
    bool mirrorY = false;
    bool radialFour = false;
    bool eyedropper = false;
    bool strokeActive = false;
    bool strokeErase = false;
    int strokeLastX = -1;
    int strokeLastY = -1;
};
CrosshairEditorState g_CrosshairEditor;
// Live HUD metrics sampled once per rendered frame in DrawFrame().
int g_DisplayFps = 0;
int g_CpsLeft = 0;
int g_CpsRight = 0;
int g_CpsTotal = 0;
float g_GlassOpacity = 0.50f;
ImVec2 g_WindowPos(0.0f, 0.0f);
bool g_WindowPosInitialized = false;
bool g_HeaderDrag = false;
// Which module card currently shows its inline settings drawer.
char g_OpenSettingsCard[48] = {};

// Shared card layout constants (logical pixels, scaled by Px()).
constexpr float kCardHeight = 180.0f;
constexpr float kCardPreviewTop = 58.0f;
constexpr float kCardPreviewBottom = 126.0f;
constexpr float kCardSettingsTop = 132.0f;
constexpr float kCardSettingsBottomGap = 10.0f;
constexpr float kCardSwitchHeight = 28.0f;
constexpr float kCardBottomPad = 14.0f;
constexpr float kInfoPanelH = 70.0f;
constexpr float kScalePanelH = 154.0f;
constexpr float kGlassPanelH = 70.0f;
constexpr float kMotionBlurPanelH = 156.0f;
constexpr float kBlockOutlinesPanelH = 534.0f;
constexpr float kFullbrightPanelH = 224.0f;
constexpr float kCrosshairPanelH = 224.0f;
constexpr float kTntTimerPanelH = 228.0f;
constexpr float kComboCounterPanelH = 224.0f;
constexpr float kArmourPanelH = 613.0f;

bool IsSettingsOpen(const char* key) {
    return key != nullptr && g_OpenSettingsCard[0] != '\0' && std::strcmp(g_OpenSettingsCard, key) == 0;
}

float CardHeightForSettings(const char* key, float panelH) {
    if (!IsSettingsOpen(key)) {
        return Px(kCardHeight);
    }
    return Px(kCardSettingsTop + panelH + kCardSettingsBottomGap + kCardSwitchHeight + kCardBottomPad);
}

void ToggleSettingsCard(const char* key) {
    if (key == nullptr) {
        return;
    }
    g_FullbrightBinding = false;
    if (IsSettingsOpen(key)) {
        g_OpenSettingsCard[0] = '\0';
        return;
    }
    std::snprintf(g_OpenSettingsCard, sizeof(g_OpenSettingsCard), "%s", key);
}

ImU32 Col(const ImVec4& c, float alphaMultiplier = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, std::clamp(c.w * alphaMultiplier, 0.0f, 1.0f)));
}

ImVec2 Add(const ImVec2& a, const ImVec2& b) { return ImVec2(a.x + b.x, a.y + b.y); }
ImVec2 Sub(const ImVec2& a, const ImVec2& b) { return ImVec2(a.x - b.x, a.y - b.y); }

ImFont* BodyFont() { return g_BodyFont != nullptr ? g_BodyFont : ImGui::GetFont(); }
ImFont* TitleFont() { return g_TitleFont != nullptr ? g_TitleFont : BodyFont(); }
ImFont* ValueFont() { return g_ValueFont != nullptr ? g_ValueFont : TitleFont(); }
ImFont* ValueMidFont() { return g_ValueMidFont != nullptr ? g_ValueMidFont : ValueFont(); }
ImFont* SmallFont() { return g_SmallFont != nullptr ? g_SmallFont : BodyFont(); }
ImFont* LabelFont() { return g_LabelFont != nullptr ? g_LabelFont : SmallFont(); }
ImFont* PreviewTitleFont() { return g_PreviewTitleFont != nullptr ? g_PreviewTitleFont : LabelFont(); }
ImFont* TinyFont() { return g_TinyFont != nullptr ? g_TinyFont : SmallFont(); }
ImFont* CoordFont() { return g_CoordFont != nullptr ? g_CoordFont : ValueMidFont(); }
ImFont* PingFont() { return g_PingFont != nullptr ? g_PingFont : ValueFont(); }
ImFont* HudValueFont() { return g_HudValueFont != nullptr ? g_HudValueFont : CoordFont(); }
ImFont* HudKeyFont() { return g_HudKeyFont != nullptr ? g_HudKeyFont : LabelFont(); }

// Rasterizes a font at an exact (rounded) pixel height for its display scale so
// every glyph is sampled 1:1 instead of rescaled from a differently sized atlas.
ImFont* LoadEmbeddedFont(const unsigned char* data, int dataSize, float basePixelSize, float density = 1.0f) {
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 1;
    config.PixelSnapH = true;
    config.RasterizerDensity = std::max(1.0f, density);
    config.FontDataOwnedByAtlas = false; // static embedded font data
    const float pixelSize = std::max(8.0f, std::round(Px(basePixelSize)));
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), dataSize, pixelSize,
                                                      &config);
}

ImFont* AddScaledDefaultFont(ImFontAtlas* atlas) {
    ImFontConfig config;
    config.SizePixels = std::max(8.0f, std::round(Px(13.0f)));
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
    DrawOrigamiMark(dl, center, height * 0.38f, Col(Accent(), alpha));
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
// the ClickGUI is open, creates transparent drag and bottom-right resize
// handles over it. The drag window is created before the ClickGUI so the
// ClickGUI stays on top when they overlap. The normalized position scales with
// resolution / fullscreen changes. When `scale` is non-null, the bottom-right
// corner resizes the widget between `minScale` and `maxScale`.
DragContext BeginHudWidgetDrag(const char* windowId, const char* buttonId, ImVec2& normPos, const ImVec2& size,
                               bool menuOpen, const ImVec2& pixelOffset = ImVec2(0.0f, 0.0f),
                               bool* userMoved = nullptr, float* scale = nullptr, float minScale = 0.5f,
                               float maxScale = 2.0f, bool sharpEdges = false) {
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

    const float handleSize = Px(18.0f);
    const float dragWidth = std::max(1.0f, size.x - handleSize);
    const ImVec2 handleMin(ctx.pos.x + size.x - handleSize, ctx.pos.y + size.y - handleSize);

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
        ImGui::InvisibleButton(buttonId, ImVec2(dragWidth, size.y));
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

        bool resizeHovered = false;
        bool resizeActive = false;
        if (scale != nullptr) {
            ImGui::SetCursorScreenPos(handleMin);
            ImGui::InvisibleButton("##resize_handle", ImVec2(handleSize, handleSize));
            resizeHovered = ImGui::IsItemHovered();
            resizeActive = ImGui::IsItemActive();
            if (resizeHovered || resizeActive) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
            }
            struct ResizeDragState {
                const char* owner = nullptr;
                float startScale = 1.0f;
                ImVec2 startSize{1.0f, 1.0f};
                ImVec2 startMouse{};
            };
            static ResizeDragState resizeState;
            if (ImGui::IsItemActivated()) {
                resizeState.owner = windowId;
                resizeState.startScale = *scale;
                resizeState.startSize = ImVec2(std::max(1.0f, size.x), std::max(1.0f, size.y));
                resizeState.startMouse = io.MousePos;
            }
            if (resizeActive && resizeState.owner == windowId && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const ImVec2 delta(io.MousePos.x - resizeState.startMouse.x,
                                   io.MousePos.y - resizeState.startMouse.y);
                const float fx = 1.0f + delta.x / resizeState.startSize.x;
                const float fy = 1.0f + delta.y / resizeState.startSize.y;
                const float factor = std::clamp(0.5f * (fx + fy), 0.05f, 10.0f);
                *scale = std::clamp(resizeState.startScale * factor, minScale, maxScale);
            }
            if (!resizeActive && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                resizeState.owner = nullptr;
            }
        }

        if (hovered || active || resizeHovered || resizeActive) {
            ImDrawList* dragDl = ImGui::GetWindowDrawList();
            dragDl->AddRect(ctx.pos, ImVec2(ctx.pos.x + size.x, ctx.pos.y + size.y), Col(kBorder, 0.72f),
                            sharpEdges ? 0.0f : Px(12.0f), 0, Px(1.0f));
        }
        if (scale != nullptr) {
            ImDrawList* dragDl = ImGui::GetWindowDrawList();
            const float x1 = ctx.pos.x + size.x - Px(5.0f);
            const float y1 = ctx.pos.y + size.y - Px(5.0f);
            const ImU32 gripCol = (resizeHovered || resizeActive) ? Col(Accent(), 0.98f) : Col(kBorder, 0.86f);
            const float thickness = Px(1.6f);
            dragDl->AddLine(ImVec2(x1 - Px(10.0f), y1), ImVec2(x1, y1 - Px(10.0f)), gripCol, thickness);
            dragDl->AddLine(ImVec2(x1 - Px(5.0f), y1), ImVec2(x1, y1 - Px(5.0f)), gripCol, thickness);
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
                bool pressed, float scale = 1.0f, float bgOpacity = 0.55f) {
    const float rounding = 0.0f;
    const ImVec4 accent = Accent();
    const float alpha = std::clamp(bgOpacity, 0.0f, 1.0f);
    if (alpha > 0.001f) {
        const ImU32 fill = pressed ? Col(accent, alpha) : Col(ImVec4(0.045f, 0.052f, 0.064f, alpha));
        const ImU32 border = pressed ? Col(AccentHover(), std::min(1.0f, alpha + 0.20f))
                                     : Col(kBorder, alpha * 0.72f);
        dl->AddRectFilled(minPos, maxPos, fill, rounding);
        dl->AddRect(minPos, maxPos, border, rounding, 0, Px(1.0f));
    }

    const float fontSize = font->FontSize * scale;
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
    const ImVec2 textPos(minPos.x + (maxPos.x - minPos.x - textSize.x) * 0.5f,
                         minPos.y + (maxPos.y - minPos.y - textSize.y) * 0.5f - Px(0.5f));
    const ImU32 textCol = pressed ? (alpha > 0.45f ? Col(OnAccent()) : Col(AccentHover()))
                                  : Col(ImVec4(0.96f, 0.97f, 0.99f, 0.92f));
    dl->AddText(font, fontSize, textPos, textCol, label);
}

void DrawMiniKey(ImDrawList* dl, ImFont* font, const ImVec2& minPos, float size, const char* label, bool pressed) {
    const float rounding = 0.0f;
    const ImVec2 maxPos(minPos.x + size, minPos.y + size);
    const ImVec4 accent = Accent();
    dl->AddRectFilled(minPos, maxPos,
                      pressed ? Col(accent, 0.90f) : Col(ImVec4(0.10f, 0.12f, 0.15f, 0.82f)), rounding);
    dl->AddRect(minPos, maxPos, pressed ? Col(AccentHover(), 0.90f) : Col(kBorder, 0.78f), rounding, 0, Px(1.0f));
    const float fontSize = font->FontSize;
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
    dl->AddText(font, fontSize,
                ImVec2(minPos.x + (size - textSize.x) * 0.5f, minPos.y + (size - textSize.y) * 0.5f - Px(0.5f)),
                pressed ? Col(OnAccent()) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.80f)), label);
}

// Keystrokes module: W on top, A S D in the middle, Shift + Space on the bottom
// row. Defaults to the bottom-right corner; drag while the ClickGUI is open.
void DrawKeystrokes(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(180.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }

    const float widgetScale = std::clamp(g_KeystrokesScale, 0.5f, 2.0f);
    const float keySize = Px(42.0f) * widgetScale;
    const float gap = Px(6.0f) * widgetScale;
    const float totalW = keySize * 3.0f + gap * 2.0f;
    const float totalH = keySize * 3.0f + gap * 2.0f;

    DragContext ctx = BeginHudWidgetDrag("##KeystrokesDrag", "##keystrokes_drag", g_KeystrokesPosNorm,
                                         ImVec2(totalW, totalH), menuOpen, ImVec2(0.0f, 0.0f), nullptr,
                                         &g_KeystrokesScale, 0.5f, 2.0f, true);
    const float x0 = ctx.pos.x;
    const float y0 = ctx.pos.y;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* font = HudKeyFont();
    const float bgOpacity = g_KeystrokesBgOpacity;

    const bool wDown = input::RawKeyDown('W');
    const bool aDown = input::RawKeyDown('A');
    const bool sDown = input::RawKeyDown('S');
    const bool dDown = input::RawKeyDown('D');
    const bool shiftDown = input::RawKeyDown(VK_LSHIFT) || input::RawKeyDown(VK_RSHIFT);
    const bool spaceDown = input::RawKeyDown(VK_SPACE);

    // Row 1: W centered above S.
    const float wX = x0 + keySize + gap;
    DrawKeyBox(dl, font, ImVec2(wX, y0), ImVec2(wX + keySize, y0 + keySize), "W", wDown, widgetScale, bgOpacity);

    // Row 2: A S D.
    const float row1Y = y0 + keySize + gap;
    DrawKeyBox(dl, font, ImVec2(x0, row1Y), ImVec2(x0 + keySize, row1Y + keySize), "A", aDown, widgetScale,
               bgOpacity);
    DrawKeyBox(dl, font, ImVec2(x0 + keySize + gap, row1Y), ImVec2(x0 + keySize * 2.0f + gap, row1Y + keySize), "S",
               sDown, widgetScale, bgOpacity);
    DrawKeyBox(dl, font, ImVec2(x0 + (keySize + gap) * 2.0f, row1Y),
               ImVec2(x0 + (keySize + gap) * 2.0f + keySize, row1Y + keySize), "D", dDown, widgetScale, bgOpacity);

    // Row 3: Shift + Space.
    const float row2Y = row1Y + keySize + gap;
    const float shiftW = Px(60.0f) * widgetScale;
    DrawKeyBox(dl, font, ImVec2(x0, row2Y), ImVec2(x0 + shiftW, row2Y + keySize), "Shift", shiftDown, widgetScale,
               bgOpacity);
    DrawKeyBox(dl, font, ImVec2(x0 + shiftW + gap, row2Y), ImVec2(x0 + totalW, row2Y + keySize), "Space", spaceDown,
               widgetScale, bgOpacity);
}

// ---------------------------------------------------------------------------
// CPS and FPS HUD widgets
// ---------------------------------------------------------------------------

// Clean flat HUD panel: no sheen, border or drop-shadow texture behind the
// values, with a per-widget background opacity (0 hides the panel entirely).
void DrawHudWidgetPanel(ImDrawList* dl, const ImVec2& minPos, const ImVec2& maxPos, float opacity) {
    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    if (alpha <= 0.001f || maxPos.x <= minPos.x || maxPos.y <= minPos.y) {
        return;
    }
    dl->AddRectFilled(minPos, maxPos, Col(ImVec4(0.045f, 0.050f, 0.058f, alpha)), 0.0f);
}

ImVec2 HudSingleLinePanelSize(ImFont* font, float fontSize, const char* templateText, float padX, float padY) {
    const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, templateText);
    return ImVec2(std::ceil(ts.x + padX * 2.0f), std::ceil(ts.y + padY * 2.0f));
}

void DrawHudInlineValue(ImDrawList* dl, ImFont* font, float fontSize, const ImVec2& pos, const char* label,
                        const char* value, ImU32 labelColor, ImU32 valueColor) {
    dl->AddText(font, fontSize, pos, labelColor, label);
    const ImVec2 labelSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
    dl->AddText(font, fontSize, ImVec2(pos.x + labelSize.x, pos.y), valueColor, value);
}

void DrawFpsWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(220.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }

    const float widgetScale = std::clamp(g_FpsScale, 0.5f, 2.0f);
    ImFont* valueFont = HudValueFont();
    const float fontSize = valueFont->FontSize * widgetScale;
    const float padX = Px(12.0f) * widgetScale;
    const float padY = Px(9.0f) * widgetScale;
    const ImVec2 size = HudSingleLinePanelSize(valueFont, fontSize, "FPS: 9999", padX, padY);
    DragContext ctx = BeginHudWidgetDrag("##FpsDrag", "##fps_drag", g_FpsPosNorm, size, menuOpen, ImVec2(0.0f, 0.0f),
                                         nullptr, &g_FpsScale, 0.5f, 2.0f, true);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);

    DrawHudWidgetPanel(dl, minPos, maxPos, g_FpsBgOpacity);
    char value[16] = {};
    std::snprintf(value, sizeof(value), "%d", g_DisplayFps);
    const ImVec2 fullSize = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "FPS: 9999");
    const ImVec2 textPos(minPos.x + padX, minPos.y + (size.y - fullSize.y) * 0.5f);
    DrawHudInlineValue(dl, valueFont, fontSize, textPos, "FPS: ", value,
                       Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f)), Col(kSilver));
}

void DrawCpsWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(240.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }

    const float widgetScale = std::clamp(g_CpsScale, 0.5f, 2.0f);
    ImFont* valueFont = HudValueFont();
    const float fontSize = valueFont->FontSize * widgetScale;
    const float padX = Px(12.0f) * widgetScale;
    const float padY = Px(9.0f) * widgetScale;
    const float lineGap = Px(3.0f) * widgetScale;
    const float lineHeight = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "CPS: 999").y;
    const float topW = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "CPS: 999").x;
    const float bottomW = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "LMB 99  RMB 99").x;
    const ImVec2 size(std::ceil(std::max(topW, bottomW) + padX * 2.0f),
                      std::ceil(lineHeight * 2.0f + lineGap + padY * 2.0f));
    DragContext ctx = BeginHudWidgetDrag("##CpsDrag", "##cps_drag", g_CpsPosNorm, size, menuOpen, ImVec2(0.0f, 0.0f),
                                         nullptr, &g_CpsScale, 0.5f, 2.0f, true);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);

    DrawHudWidgetPanel(dl, minPos, maxPos, g_CpsBgOpacity);
    const float textX = minPos.x + padX;
    const float textY = minPos.y + padY;
    const ImVec4 valueTint = g_CpsTotal > 0 ? Accent() : kSilver;

    char total[16] = {};
    std::snprintf(total, sizeof(total), "%d", g_CpsTotal);
    DrawHudInlineValue(dl, valueFont, fontSize, ImVec2(textX, textY), "CPS: ", total,
                       Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f)), Col(valueTint));

    char leftText[24] = {};
    char rightText[24] = {};
    std::snprintf(leftText, sizeof(leftText), "LMB %d", g_CpsLeft);
    std::snprintf(rightText, sizeof(rightText), "RMB %d", g_CpsRight);
    const float secondLineY = textY + lineHeight + lineGap;
    dl->AddText(valueFont, fontSize, ImVec2(textX, secondLineY),
                g_CpsLeft > 0 ? Col(Accent()) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f)), leftText);
    const ImVec2 leftSize = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, leftText);
    dl->AddText(valueFont, fontSize, ImVec2(textX + leftSize.x + Px(12.0f) * widgetScale, secondLineY),
                g_CpsRight > 0 ? Col(Accent()) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f)), rightText);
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

// Draws a 16x16 vanilla armour sprite from the uploaded atlas via the
// overlay's point-sampled sprite pipeline. Falls back to the procedural icon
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

void DrawOffhandItemIcon(ImDrawList* dl, int kind, const ImVec2& pos, float size, int alpha) {
    // Real vanilla textures: totem.png (kind 1) and the vanilla shield front
    // face (kind 2), both embedded in the atlas and drawn with point sampling.
    if (!g_ArmourAtlasReady) {
        return;
    }
    QueueArmourAtlasSprite(dl, armorhud_assets::OffhandItem(kind), pos, ImVec2(size, size), alpha);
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
    const float scale = std::clamp(opts.scale, 0.4f, 2.0f);
    // The vanilla hotbar slot texture is 20x22 with a 16x16 item interior at
    // (+2,+3). Render it at 4x (80x88) so the vanilla 16x16 icon reads clearly
    // while the durability bar and metric still fit inside the slot.
    const float cellW = Px(80.0f) * scale;
    const float cellH = Px(88.0f) * scale;
    const float slotTexel = Px(4.0f) * scale;
    const bool horizontal = opts.layout == ArmourLayoutHorizBg || opts.layout == ArmourLayoutHoriz;
    const bool sideMode = opts.position == ArmourPositionHotbarSides || opts.position == ArmourPositionSides;
    const bool background = !sideMode && (opts.layout == ArmourLayoutHorizBg || opts.layout == ArmourLayoutVertBg);
    const float gap = 0.0f;
    const float pad = background ? Px(6.0f) * scale : 0.0f;
    const float textSize = TinyFont()->FontSize * scale;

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
                                 menuOpen, offset, &g_ArmourPositionUserMoved, &opts.scale, 0.4f, 2.0f);
        minPos = ctx.pos;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 maxPos = Add(minPos, widgetSize);
    if (!sideMode && background) {
        const float bgAlpha = std::clamp(opts.backgroundOpacity, 0.0f, 1.0f);
        if (bgAlpha > 0.001f) {
            dl->AddRectFilled(minPos, maxPos, Col(ImVec4(0.04f, 0.05f, 0.065f, bgAlpha)), Px(14.0f) * scale);
        }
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
        const bool showMetric = !c.offhand &&
                                (opts.durability == ArmourDurPercent || opts.durability == ArmourDurLeft ||
                                 opts.durability == ArmourDurRight);
        const bool showBar = hasDura && opts.durability != ArmourDurOff;
        const bool showFooter = showMetric || showBar;
        const float iconSize = (showFooter ? Px(48.0f) : Px(64.0f)) * scale * pop;
        const float barH = Px(4.0f) * scale;

        if (drawCell) {
            if (g_ArmourAtlasReady) {
                QueueArmourAtlasSprite(dl, armorhud_assets::HotbarSlot(0), boxMin, ImVec2(cellW, cellH), 255, 0.0f,
                                       true);
            } else {
                const ImU32 slotFill = c.present ? ArmourRgba(20, 22, 27, 238) : ArmourRgba(15, 16, 20, 210);
                const ImU32 slotBorder = low ? Col(kDanger, 0.95f) : Col(kBorder, c.present ? 0.92f : 0.42f);
                dl->AddRectFilled(boxMin, boxMax, slotFill, Px(4.0f) * scale);
                dl->AddRect(boxMin, boxMax, slotBorder, Px(4.0f) * scale, 0,
                            (low ? Px(1.5f) : Px(1.0f)) * scale);
            }
            if (low && g_ArmourAtlasReady) {
                dl->AddRect(ImVec2(boxMin.x - Px(1.0f) * scale, boxMin.y - Px(1.0f) * scale),
                            ImVec2(boxMax.x + Px(1.0f) * scale, boxMax.y + Px(1.0f) * scale),
                            Col(kDanger, 0.95f), 0.0f, 0, Px(1.5f) * scale);
            }
            if (!c.offhand && c.piece < 4 && hitFlash[c.piece] > 0.01f) {
                const int a = static_cast<int>(hitFlash[c.piece] * 96.0f);
                dl->AddRectFilled(innerMin, innerMax, ArmourRgba(255, 75, 66, a));
            }
        }

        // Icons sit in the upper part of the interior when a footer (metric /
        // bar) is shown, otherwise centred in the interior.
        const float iconCenterY = boxMin.y + (showFooter ? Px(36.0f) : Px(44.0f)) * scale;
        const ImVec2 iconPos(boxMin.x + (cellW - iconSize) * 0.5f, iconCenterY - iconSize * 0.5f);
        const float fade = opts.animations ? (c.present ? 0.50f + 0.50f * presence : presence) : 1.0f;
        const int alpha = c.present ? static_cast<int>(255.0f * std::clamp(fade, 0.0f, 1.0f))
                                    : (opts.showEmpty ? 88 : static_cast<int>(255.0f * std::clamp(presence, 0.0f, 1.0f)));
        if (c.offhand) {
            DrawOffhandItemIcon(dl, c.material, iconPos, iconSize, alpha);
        } else if (c.present || (!opts.showEmpty && presence > 0.03f)) {
            DrawArmourSprite(dl, c.piece, c.material, c.present, iconPos, iconSize, dim, c.enchanted, alpha);
        }

        const ImU32 numberColor = hasDura ? (opts.numberColored ? DurabilityColor(ratio) : Col(kSilver))
                                          : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.42f));
        if (showMetric) {
            const float metricCenterY = boxMin.y + Px(63.5f) * scale;
            if (opts.durability == ArmourDurPercent) {
                char percentText[16] = {};
                if (hasDura) {
                    const int percent = std::clamp(static_cast<int>(std::lround(ratio * 100.0f)), 0, 100);
                    std::snprintf(percentText, sizeof(percentText), "%d%%", percent);
                } else {
                    std::snprintf(percentText, sizeof(percentText), "--");
                }
                const ImVec2 ts = TinyFont()->CalcTextSizeA(textSize, FLT_MAX, 0.0f, percentText);
                dl->AddText(TinyFont(), textSize,
                            ImVec2(boxMin.x + (cellW - ts.x) * 0.5f, metricCenterY - ts.y * 0.5f), numberColor,
                            percentText);
            } else if (opts.durability == ArmourDurLeft || opts.durability == ArmourDurRight) {
                char points[16] = {};
                if (hasDura) std::snprintf(points, sizeof(points), "%d", c.remaining);
                else std::snprintf(points, sizeof(points), "--");
                const ImVec2 ts = TinyFont()->CalcTextSizeA(textSize, FLT_MAX, 0.0f, points);
                const float textX = opts.durability == ArmourDurLeft
                                        ? innerMin.x + 1.0f * slotTexel
                                        : innerMax.x - 1.0f * slotTexel - ts.x;
                dl->AddText(TinyFont(), textSize, ImVec2(textX, metricCenterY - ts.y * 0.5f), numberColor, points);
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
    ImFont* font = LabelFont();
    DrawMiniKey(dl, font, ImVec2(x0 + key + gap, y0), key, "W", input::RawKeyDown('W'));
    DrawMiniKey(dl, font, ImVec2(x0, y0 + key + gap), key, "A", input::RawKeyDown('A'));
    DrawMiniKey(dl, font, ImVec2(x0 + key + gap, y0 + key + gap), key, "S", input::RawKeyDown('S'));
    DrawMiniKey(dl, font, ImVec2(x0 + (key + gap) * 2.0f, y0 + key + gap), key, "D", input::RawKeyDown('D'));
}

void DrawArmourPreview(ImDrawList* dl, const ImVec2& previewMin, const ImVec2& previewMax) {
    // 3x integer scale of the 20x22 slot texture keeps the preview crisp.
    const float slotH = Px(66.0f);
    const float slotW = Px(60.0f);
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
    const float widgetScale = std::clamp(g_CoordsScale, 0.5f, 2.0f);
    ImFont* valueFont = HudValueFont();
    const float fontSize = valueFont->FontSize * widgetScale;
    const float padX = Px(12.0f) * widgetScale;
    const float padY = Px(9.0f) * widgetScale;
    const ImVec2 size =
        HudSingleLinePanelSize(valueFont, fontSize, "X -9999.0  Y 999.0  Z -9999.0", padX, padY);
    DragContext ctx = BeginHudWidgetDrag("##CoordsDrag", "##coords_drag", g_CoordsPosNorm, size, menuOpen,
                                         ImVec2(0.0f, 0.0f), nullptr, &g_CoordsScale, 0.5f, 2.0f, true);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);
    DrawHudWidgetPanel(dl, minPos, maxPos, g_CoordsBgOpacity);
    char text[96] = {};
    if (sample.valid) {
        std::snprintf(text, sizeof(text), "X %.1f  Y %.1f  Z %.1f", sample.x, sample.y, sample.z);
    } else {
        std::snprintf(text, sizeof(text), "X --  Y --  Z --");
    }
    const ImVec2 textSize = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    dl->AddText(valueFont, fontSize,
                ImVec2(minPos.x + padX, minPos.y + (size.y - textSize.y) * 0.5f),
                sample.valid ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.40f)), text);
}

void DrawPingWidget(bool menuOpen) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(240.0f) || io.DisplaySize.y < Px(200.0f)) {
        return;
    }
    const mc::CoordinatesSample sample = mc::GetCoordinatesSample();
    const float widgetScale = std::clamp(g_PingScale, 0.5f, 2.0f);
    ImFont* valueFont = HudValueFont();
    const float fontSize = valueFont->FontSize * widgetScale;
    const float padX = Px(12.0f) * widgetScale;
    const float padY = Px(9.0f) * widgetScale;
    const ImVec2 size = HudSingleLinePanelSize(valueFont, fontSize, "Ping: 9999 ms", padX, padY);
    DragContext ctx = BeginHudWidgetDrag("##PingDrag", "##ping_drag", g_PingPosNorm, size, menuOpen,
                                         ImVec2(0.0f, 0.0f), nullptr, &g_PingScale, 0.5f, 2.0f, true);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);
    DrawHudWidgetPanel(dl, minPos, maxPos, g_PingBgOpacity);
    char value[32] = {};
    if (sample.pingMs >= 0) {
        std::snprintf(value, sizeof(value), "%d ms", sample.pingMs);
    } else {
        std::snprintf(value, sizeof(value), "-- ms");
    }
    const ImU32 valueColor = sample.pingMs < 0 ? Col(ImVec4(0.95f, 0.96f, 0.98f, 0.42f))
                                               : (sample.pingMs < 80 ? Col(kSilver)
                                                                     : (sample.pingMs < 160
                                                                            ? Col(ImVec4(0.98f, 0.86f, 0.42f, 1.0f))
                                                                            : Col(kDanger)));
    const ImVec2 fullSize = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "Ping: 9999 ms");
    const ImVec2 textPos(minPos.x + padX, minPos.y + (size.y - fullSize.y) * 0.5f);
    DrawHudInlineValue(dl, valueFont, fontSize, textPos, "Ping: ", value,
                       Col(ImVec4(0.95f, 0.96f, 0.98f, 0.74f)), valueColor);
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
    const float width = Px(64.0f);
    const float height = Px(28.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::PushID(id);
    ImGui::InvisibleButton("##toggle", ImVec2(width, height));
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

    const ImVec4 accent = Accent();
    const ImVec4 accentHover = AccentHover();
    const ImVec4 offCol = (hovered || held) ? ImVec4(0.20f, 0.23f, 0.28f, 0.90f) : ImVec4(0.12f, 0.14f, 0.18f, 0.84f);
    const ImVec4 onCol = (hovered || held) ? accentHover : accent;
    const ImVec4 track(mix(offCol.x, onCol.x, t), mix(offCol.y, onCol.y, t), mix(offCol.z, onCol.z, t),
                       mix(offCol.w, onCol.w, t));

    const float radius = height * 0.5f;
    if (t > 0.01f) {
        dl->AddRectFilled(ImVec2(p.x - Px(3.0f), p.y - Px(3.0f)),
                          ImVec2(p.x + width + Px(3.0f), p.y + height + Px(3.0f)), Col(accent, 0.14f * t),
                          radius + Px(3.0f));
    }
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), Col(track), radius);
    dl->AddRect(p, ImVec2(p.x + width, p.y + height),
                t > 0.5f ? Col(AccentHover(), 0.72f) : Col(kBorder, (hovered || held) ? 1.5f : 1.0f), radius, 0,
                Px(1.0f));

    // On/Off label on the side opposite the knob.
    ImFont* font = LabelFont();
    const float labelSize = font->FontSize;
    const char* label = t >= 0.5f ? "On" : "Off";
    const ImVec2 labelTs = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, label);
    const float labelCenterX = mix(p.x + width - Px(18.0f), p.x + Px(18.0f), t);
    const float labelAlpha = std::fabs(t - 0.5f) * 2.0f;
    dl->AddText(font, labelSize,
                ImVec2(labelCenterX - labelTs.x * 0.5f, p.y + (height - labelTs.y) * 0.5f - Px(0.5f)),
                Col(t >= 0.5f ? OnAccent() : ImVec4(0.84f, 0.88f, 0.94f, 0.72f), 0.55f + 0.45f * labelAlpha),
                label);

    const float knobRadius = radius - Px(3.0f);
    const float knobX = mix(p.x + radius, p.x + width - radius, t);
    const float knobY = p.y + radius;
    dl->AddCircleFilled(ImVec2(knobX, knobY + Px(1.5f)), knobRadius + Px(0.5f), IM_COL32(0, 0, 0, 52), 24);
    dl->AddCircleFilled(ImVec2(knobX, knobY), knobRadius, IM_COL32(247, 250, 253, 255), 24);
    dl->AddCircle(ImVec2(knobX, knobY), knobRadius, IM_COL32(255, 255, 255, 180), 24, Px(1.0f));
    ImGui::PopID();
    return clicked;
}

bool TabButton(const char* label, bool active, const ImVec2& size) {
    ImGui::PushID(label);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton("##tab", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const float rounding = size.y * 0.5f;
    ImU32 fill = 0;
    ImU32 border = 0;
    ImU32 textCol = 0;
    if (active) {
        const ImVec4 accent = Accent();
        dl->AddRectFilled(ImVec2(p.x - Px(2.0f), p.y - Px(1.0f)), Add(p, ImVec2(size.x + Px(2.0f), size.y + Px(3.0f))),
                          Col(accent, 0.16f), rounding + Px(2.0f));
        fill = Col(hovered ? AccentHover() : accent);
        border = Col(AccentHover(), 0.72f);
        textCol = Col(OnAccent());
    } else if (hovered) {
        fill = Col(ImVec4(0.13f, 0.16f, 0.20f, 0.86f));
        border = Col(Accent(), 0.35f);
        textCol = Col(kSilver);
    } else {
        fill = Col(ImVec4(0.050f, 0.060f, 0.075f, 0.72f));
        border = Col(kBorder, 0.88f);
        textCol = Col(ImVec4(0.90f, 0.93f, 0.97f, 0.72f));
    }

    dl->AddRectFilled(p, Add(p, size), fill, rounding);
    dl->AddRect(p, Add(p, size), border, rounding, 0, Px(1.0f));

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
    const float rounding = size.y * 0.5f;
    const ImVec4 accent = Accent();
    const ImU32 bg = selected ? Col(hovered ? AccentHover() : accent)
                              : (hovered ? Col(ImVec4(0.14f, 0.17f, 0.22f, 0.92f))
                                         : Col(ImVec4(0.070f, 0.085f, 0.105f, 0.82f)));
    const ImU32 border = selected ? Col(AccentHover(), 0.72f) : Col(kBorder, hovered ? 1.5f : 0.90f);
    const ImU32 text = selected ? Col(OnAccent())
                                : (hovered ? Col(kSilver) : Col(ImVec4(0.90f, 0.93f, 0.97f, 0.76f)));
    if (selected) {
        dl->AddRectFilled(ImVec2(p.x - Px(2.0f), p.y - Px(1.0f)),
                          ImVec2(p.x + size.x + Px(2.0f), p.y + size.y + Px(2.0f)), Col(accent, 0.13f),
                          rounding + Px(2.0f));
    }
    dl->AddRectFilled(p, Add(p, size), bg, rounding);
    dl->AddRect(p, Add(p, size), border, rounding, 0, Px(1.0f));
    ImFont* font = LabelFont();
    const float fs = font->FontSize;
    const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
    dl->AddText(font, fs, ImVec2(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f - Px(0.5f)), text,
                label);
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

bool PillSliderInt(const char* id, const ImVec2& pos, float width, int* value, int minValue, int maxValue, int step) {
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##pill_slider", ImVec2(width, Px(24.0f)));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered && !active) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    bool changed = false;
    const float inset = Px(7.0f);
    if (active) {
        const float mx = ImGui::GetIO().MousePos.x;
        const float t = std::clamp((mx - (pos.x + inset)) / std::max(1.0f, width - inset * 2.0f), 0.0f, 1.0f);
        int next = minValue + static_cast<int>(std::lround(t * static_cast<float>(maxValue - minValue)));
        if (step > 1) {
            next = minValue + static_cast<int>(std::lround(static_cast<float>(next - minValue) / static_cast<float>(step))) * step;
            next = std::clamp(next, minValue, maxValue);
        }
        if (next != *value) {
            *value = next;
            changed = true;
        }
    }
    const float t = maxValue > minValue ? std::clamp(static_cast<float>(*value - minValue) /
                                                        static_cast<float>(maxValue - minValue), 0.0f, 1.0f)
                                        : 0.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cy = pos.y + Px(12.0f);
    const float trackH = Px(8.0f);
    const ImVec2 trackMin(pos.x, cy - trackH * 0.5f);
    const ImVec2 trackMax(pos.x + width, cy + trackH * 0.5f);
    const ImVec4 accent = Accent();
    const float knobX = pos.x + inset + t * (width - inset * 2.0f);
    if (hovered || active) {
        dl->AddRectFilled(ImVec2(trackMin.x - Px(2.0f), trackMin.y - Px(2.0f)),
                          ImVec2(trackMax.x + Px(2.0f), trackMax.y + Px(2.0f)), Col(accent, 0.10f), Px(6.0f));
    }
    dl->AddRectFilled(trackMin, trackMax, Col(ImVec4(0.035f, 0.043f, 0.055f, 0.90f)), Px(4.0f));
    if (knobX > trackMin.x + Px(1.0f)) {
        dl->AddRectFilled(trackMin, ImVec2(std::max(trackMin.x + Px(4.0f), knobX), trackMax.y), Col(accent, 0.92f),
                          Px(4.0f));
    }
    dl->AddRect(trackMin, trackMax, Col(kBorder, 0.75f), Px(4.0f), 0, Px(1.0f));
    const float knobR = Px(6.0f);
    dl->AddCircleFilled(ImVec2(knobX, cy + Px(1.0f)), knobR + Px(1.0f), IM_COL32(0, 0, 0, 54), 20);
    dl->AddCircleFilled(ImVec2(knobX, cy), knobR, IM_COL32(247, 250, 253, 255), 20);
    dl->AddCircle(ImVec2(knobX, cy), knobR, Col(accent, 0.95f), 20, Px(1.6f));
    ImGui::PopID();
    return changed;
}

bool PillSliderFloat(const char* id, const ImVec2& pos, float width, float* value, float minValue, float maxValue) {
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##pill_slider_f", ImVec2(width, Px(24.0f)));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered && !active) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    bool changed = false;
    const float inset = Px(7.0f);
    if (active) {
        const float mx = ImGui::GetIO().MousePos.x;
        const float t = std::clamp((mx - (pos.x + inset)) / std::max(1.0f, width - inset * 2.0f), 0.0f, 1.0f);
        const float next = minValue + t * (maxValue - minValue);
        if (std::fabs(next - *value) > 0.0005f) {
            *value = next;
            changed = true;
        }
    }
    const float t = maxValue > minValue ? std::clamp((*value - minValue) / (maxValue - minValue), 0.0f, 1.0f) : 0.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cy = pos.y + Px(12.0f);
    const float trackH = Px(8.0f);
    const ImVec2 trackMin(pos.x, cy - trackH * 0.5f);
    const ImVec2 trackMax(pos.x + width, cy + trackH * 0.5f);
    const ImVec4 accent = Accent();
    const float knobX = pos.x + inset + t * (width - inset * 2.0f);
    if (hovered || active) {
        dl->AddRectFilled(ImVec2(trackMin.x - Px(2.0f), trackMin.y - Px(2.0f)),
                          ImVec2(trackMax.x + Px(2.0f), trackMax.y + Px(2.0f)), Col(accent, 0.10f), Px(6.0f));
    }
    dl->AddRectFilled(trackMin, trackMax, Col(ImVec4(0.035f, 0.043f, 0.055f, 0.90f)), Px(4.0f));
    if (knobX > trackMin.x + Px(1.0f)) {
        dl->AddRectFilled(trackMin, ImVec2(std::max(trackMin.x + Px(4.0f), knobX), trackMax.y), Col(accent, 0.92f),
                          Px(4.0f));
    }
    dl->AddRect(trackMin, trackMax, Col(kBorder, 0.75f), Px(4.0f), 0, Px(1.0f));
    const float knobR = Px(6.0f);
    dl->AddCircleFilled(ImVec2(knobX, cy + Px(1.0f)), knobR + Px(1.0f), IM_COL32(0, 0, 0, 54), 20);
    dl->AddCircleFilled(ImVec2(knobX, cy), knobR, IM_COL32(247, 250, 253, 255), 20);
    dl->AddCircle(ImVec2(knobX, cy), knobR, Col(accent, 0.95f), 20, Px(1.6f));
    ImGui::PopID();
    return changed;
}

void DrawGearIcon(ImDrawList* dl, const ImVec2& center, float radius, ImU32 color) {
    const float pi = 3.14159265358979323846f;
    const float ring = std::max(Px(1.2f), radius * 0.26f);
    dl->AddCircle(center, radius * 0.62f, color, 20, ring);
    for (int i = 0; i < 8; ++i) {
        const float angle = static_cast<float>(i) * (pi * 0.25f);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        const ImVec2 a(center.x + c * radius * 0.74f, center.y + s * radius * 0.74f);
        const ImVec2 b(center.x + c * radius * 1.12f, center.y + s * radius * 1.12f);
        dl->AddLine(a, b, color, ring);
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
    ImVec2 settingsMin;
    ImVec2 settingsMax;
    bool settingsOpen = false;
};

CardGeometry DrawModuleCardShell(ImDrawList* dl, const ImVec2& minPos, const ImVec2& size, const char* key,
                                 const char* title, const char* subtitle, float settingsPanelH = 0.0f) {
    const ImVec2 maxPos = Add(minPos, size);
    const bool open = IsSettingsOpen(key);

    // Gear button interaction runs first so the card state updates cleanly on
    // the next frame with the newly computed inline height.
    const float gearHit = Px(30.0f);
    const ImVec2 gearCenter(maxPos.x - Px(27.0f), minPos.y + Px(25.0f));
    ImGui::PushID(title);
    ImGui::SetCursorScreenPos(ImVec2(gearCenter.x - gearHit * 0.5f, gearCenter.y - gearHit * 0.5f));
    const bool gearClicked = ImGui::InvisibleButton("##settings_gear", ImVec2(gearHit, gearHit));
    const bool gearHovered = ImGui::IsItemHovered();
    const bool gearHeld = ImGui::IsItemActive();
    ImGui::PopID();
    if (gearHovered) {
        ImGui::SetTooltip("Module settings");
    }
    if (gearClicked) {
        ToggleSettingsCard(key);
    }

    const bool hovered = ImGui::IsMouseHoveringRect(minPos, maxPos);
    const ImVec4 accent = Accent();
    if (open) {
        dl->AddRect(ImVec2(minPos.x - Px(3.0f), minPos.y - Px(3.0f)),
                    ImVec2(maxPos.x + Px(3.0f), maxPos.y + Px(3.0f)), Col(accent, 0.13f), Px(21.0f), 0, Px(4.0f));
    }
    dl->AddRectFilled(Add(minPos, Px2(0.0f, 4.0f)), Add(maxPos, Px2(0.0f, 5.5f)), IM_COL32(0, 0, 0, 42), Px(18.0f));
    const ImVec4 bg = open ? MixCol(kCard, accent, 0.055f)
                           : (hovered ? ImVec4(0.085f, 0.100f, 0.122f, 0.88f) : kCard);
    dl->AddRectFilled(minPos, maxPos, Col(bg), Px(18.0f));
    dl->AddRectFilled(Add(minPos, Px2(1.0f, 1.0f)), ImVec2(maxPos.x - Px(1.0f), minPos.y + Px(34.0f)),
                      IM_COL32(255, 255, 255, 7), Px(17.0f), ImDrawFlags_RoundCornersTop);
    const ImU32 border = open ? Col(accent, 0.70f)
                              : (hovered ? Col(accent, 0.36f) : Col(kBorder, 0.88f));
    dl->AddRect(minPos, maxPos, border, Px(18.0f), 0, Px(open ? 1.5f : 1.0f));

    ImFont* titleFont = TitleFont();
    dl->AddText(titleFont, titleFont->FontSize, Add(minPos, Px2(16.0f, 10.0f)), Col(kSilver), title);
    dl->AddText(SmallFont(), SmallFont()->FontSize, Add(minPos, Px2(16.0f, 38.0f)), Col(kMuted), subtitle);

    CardGeometry geo;
    geo.min = minPos;
    geo.max = maxPos;
    geo.settingsOpen = open;
    geo.previewMin = Add(minPos, Px2(14.0f, kCardPreviewTop));
    geo.previewMax = ImVec2(maxPos.x - Px(14.0f), minPos.y + Px(kCardPreviewBottom));
    dl->AddRectFilled(geo.previewMin, geo.previewMax, Col(kCardInner, 0.92f), Px(12.0f));
    dl->AddRect(geo.previewMin, geo.previewMax, Col(kBorder, 0.62f), Px(12.0f), 0, Px(1.0f));

    if (open && settingsPanelH > 0.0f) {
        geo.settingsMin = Add(minPos, Px2(14.0f, kCardSettingsTop));
        geo.settingsMax = ImVec2(maxPos.x - Px(14.0f), geo.settingsMin.y + Px(settingsPanelH));
        dl->AddRectFilled(geo.settingsMin, geo.settingsMax, Col(kCardInner, 0.88f), Px(14.0f));
        dl->AddRect(geo.settingsMin, geo.settingsMax, Col(accent, 0.22f), Px(14.0f), 0, Px(1.0f));
    }

    // Circular settings gear in the card's top-right corner.
    const float gearR = Px(12.0f);
    if (open) {
        dl->AddCircleFilled(gearCenter, gearR + Px(3.0f), Col(accent, 0.14f), 28);
    }
    const ImVec4 gearBg = open ? accent
                               : ((gearHovered || gearHeld) ? ImVec4(0.15f, 0.18f, 0.23f, 0.96f)
                                                            : ImVec4(0.035f, 0.043f, 0.056f, 0.86f));
    dl->AddCircleFilled(gearCenter, gearR, Col(gearBg), 28);
    dl->AddCircle(gearCenter, gearR,
                  open ? Col(AccentHover(), 0.86f)
                       : ((gearHovered || gearHeld) ? Col(accent, 0.76f) : Col(kBorder, 0.90f)),
                  28, Px(1.0f));
    DrawGearIcon(dl, gearCenter, Px(6.2f),
                 open ? Col(OnAccent())
                      : Col((gearHovered || gearHeld) ? kSilver : ImVec4(0.86f, 0.90f, 0.96f, 0.80f)));
    return geo;
}

void DrawSettingLabel(ImDrawList* dl, const ImVec2& pos, float width, const char* label, const char* value = nullptr);

void DrawInfoSettingsContent(const CardGeometry& geo, const char* body) {
    if (!geo.settingsOpen || body == nullptr) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* label = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    float y = geo.settingsMin.y + Px(10.0f);
    dl->AddText(label, label->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(18.0f);
    const float wrapWidth = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted), body, nullptr, wrapWidth);
}

void DrawHudScaleSettings(const CardGeometry& geo, const char* body, float* scale, float* bgOpacity,
                          const char* sliderId, const char* opacityId) {
    if (!geo.settingsOpen || scale == nullptr) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);
    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted), body, nullptr, width);
    y += Px(22.0f);
    char value[16] = {};
    std::snprintf(value, sizeof(value), "%d%%",
                  static_cast<int>(std::lround(std::clamp(*scale, 0.5f, 2.0f) * 100.0f)));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Scale", value);
    y += Px(17.0f);
    PillSliderFloat(sliderId, ImVec2(x, y), width, scale, 0.5f, 2.0f);
    y += Px(24.0f) + Px(8.0f);
    if (bgOpacity != nullptr && opacityId != nullptr) {
        const float alpha = std::clamp(*bgOpacity, 0.0f, 1.0f);
        std::snprintf(value, sizeof(value), "%d%%", static_cast<int>(std::lround(alpha * 100.0f)));
        DrawSettingLabel(dl, ImVec2(x, y), width, "Background opacity", value);
        y += Px(17.0f);
        PillSliderFloat(opacityId, ImVec2(x, y), width, bgOpacity, 0.0f, 1.0f);
    }
}

void DrawCardToggleRow(const ImVec2& cardMin, const ImVec2& cardSize, const char* id, bool* value, float* animation,
                       const char* status, const ImVec4& statusColor) {
    const float switchH = Px(kCardSwitchHeight);
    const ImVec2 switchPos(cardMin.x + Px(14.0f), cardMin.y + cardSize.y - Px(kCardBottomPad) - switchH);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = SmallFont();
    const float statusFont = body->FontSize;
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
    const float switchH = Px(kCardSwitchHeight);
    const ImVec2 switchPos(cardMin.x + Px(14.0f), cardMin.y + cardSize.y - Px(kCardBottomPad) - switchH);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = SmallFont();
    const float statusFont = body->FontSize;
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

// Toggle row for cards backed by a getter/setter API instead of an mc::Module
// (Motion Blur lives in the render layer): reads through the getter, writes
// through the setter on click.
void DrawApiCardToggleRow(const ImVec2& cardMin, const ImVec2& cardSize, const char* id, bool (*getter)(),
                          void (*setter)(bool), float* animation, const char* status, const ImVec4& statusColor) {
    const float switchH = Px(kCardSwitchHeight);
    const ImVec2 switchPos(cardMin.x + Px(14.0f), cardMin.y + cardSize.y - Px(kCardBottomPad) - switchH);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = SmallFont();
    const float statusFont = body->FontSize;
    const ImVec2 statusSize = body->CalcTextSizeA(statusFont, FLT_MAX, 0.0f, status);
    dl->AddText(body, statusFont,
                ImVec2(cardMin.x + cardSize.x - Px(14.0f) - statusSize.x,
                       switchPos.y + (switchH - statusSize.y) * 0.5f),
                Col(statusColor), status);
    ImGui::SetCursorScreenPos(switchPos);
    bool enabled = getter != nullptr && getter();
    const bool clicked = ToggleSwitch(id, &enabled, animation);
    if (clicked && setter != nullptr) {
        setter(enabled);
    }
}

// Motion Blur gear panel: strength slider (0-90%) plus the Only While In-World
// toggle. All state lives in the render layer (motion_blur.h), persisted to
// Aetherium's JSON config; this only reads/writes through its API.
void DrawMotionBlurSettings(const CardGeometry& geo) {
    if (!geo.settingsOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);
    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Blends moving pixels with the previous frame. Menus and Aetherium's UI stay sharp.",
                nullptr, width);
    y += Px(38.0f);
    char value[16] = {};
    std::snprintf(value, sizeof(value), "%d%%", render::GetMotionBlurStrength());
    DrawSettingLabel(dl, ImVec2(x, y), width, "Strength", value);
    y += Px(17.0f);
    int strength = render::GetMotionBlurStrength();
    if (PillSliderInt("##motion_blur_strength", ImVec2(x, y), width, &strength, 0, 90, 1)) {
        render::SetMotionBlurStrength(strength);
    }
    y += Px(34.0f);
    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y + Px(5.0f)), Col(kMuted), "Only while in-world");
    bool onlyWhilePlaying = render::IsMotionBlurOnlyWhilePlaying();
    ImGui::SetCursorScreenPos(ImVec2(geo.settingsMax.x - Px(12.0f) - Px(64.0f), y));
    if (ToggleSwitch("##motion_blur_world", &onlyWhilePlaying, &g_MotionBlurWorldAnim)) {
        render::SetMotionBlurOnlyWhilePlaying(onlyWhilePlaying);
    }
}

// Block Outlines gear panel: outline ColorEdit4 + synced opacity, Box Fill
// toggle + fill ColorEdit4 + fill opacity, chroma cycle + speed and the five
// colour presets. All state lives in the 26.71 SDK module
// (block_outlines.h) and persists to JSON.
void DrawBlockOutlinesSettings(const CardGeometry& geo) {
    if (!geo.settingsOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Recolours the vanilla selection outline; adds an optional translucent fill.", nullptr, width);
    y += Px(34.0f);

    // ---- Outline color ----
    float rgba[4] = {};
    sdk::GetBlockOutlinesOutlineColor(rgba);
    char hex[16] = {};
    std::snprintf(hex, sizeof(hex), "#%02X%02X%02X",
                  static_cast<int>(std::lround(std::clamp(rgba[0], 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(rgba[1], 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(rgba[2], 0.0f, 1.0f) * 255.0f)));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Outline color", hex);
    y += Px(17.0f);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::SetNextItemWidth(width);
    if (ImGui::ColorEdit4("##block_outlines_outline_picker", rgba,
                          ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
        sdk::SetBlockOutlinesOutlineColor(rgba[0], rgba[1], rgba[2], rgba[3]);
    }
    y += Px(34.0f);

    const float opacity = sdk::GetBlockOutlinesOutlineOpacity();
    char opacityText[16] = {};
    std::snprintf(opacityText, sizeof(opacityText), "%d%%",
                  static_cast<int>(std::lround(opacity * 100.0f)));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Outline opacity", opacityText);
    y += Px(17.0f);
    float nextOpacity = opacity;
    if (PillSliderFloat("##block_outlines_outline_opacity", ImVec2(x, y), width, &nextOpacity,
                        sdk::kBlockOutlinesMinOpacity, sdk::kBlockOutlinesMaxOpacity)) {
        sdk::SetBlockOutlinesOutlineOpacity(nextOpacity);
    }
    y += Px(34.0f);

    // ---- Box fill toggle ----
    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y + Px(5.0f)), Col(kMuted), "Box fill");
    bool fillEnabled = sdk::IsBlockOutlinesFillEnabled();
    ImGui::SetCursorScreenPos(ImVec2(geo.settingsMax.x - Px(12.0f) - Px(64.0f), y));
    if (ToggleSwitch("##block_outlines_fill", &fillEnabled, &g_BlockOutlinesFillAnim)) {
        sdk::SetBlockOutlinesFillEnabled(fillEnabled);
    }
    y += Px(38.0f);

    // ---- Fill color ----
    float fillRgba[4] = {};
    sdk::GetBlockOutlinesFillColor(fillRgba);
    char fillHex[16] = {};
    std::snprintf(fillHex, sizeof(fillHex), "#%02X%02X%02X",
                  static_cast<int>(std::lround(std::clamp(fillRgba[0], 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(fillRgba[1], 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(fillRgba[2], 0.0f, 1.0f) * 255.0f)));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Fill color", fillHex);
    y += Px(17.0f);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::SetNextItemWidth(width);
    if (ImGui::ColorEdit4("##block_outlines_fill_picker", fillRgba,
                          ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
        sdk::SetBlockOutlinesFillColor(fillRgba[0], fillRgba[1], fillRgba[2], fillRgba[3]);
    }
    y += Px(34.0f);

    const float fillOpacity = sdk::GetBlockOutlinesFillOpacity();
    char fillOpacityText[16] = {};
    std::snprintf(fillOpacityText, sizeof(fillOpacityText), "%d%%",
                  static_cast<int>(std::lround(fillOpacity * 100.0f)));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Fill opacity", fillOpacityText);
    y += Px(17.0f);
    float nextFillOpacity = fillOpacity;
    if (PillSliderFloat("##block_outlines_fill_opacity", ImVec2(x, y), width, &nextFillOpacity,
                        sdk::kBlockOutlinesMinFillOpacity, sdk::kBlockOutlinesMaxOpacity)) {
        sdk::SetBlockOutlinesFillOpacity(nextFillOpacity);
    }
    y += Px(34.0f);

    // ---- Chroma ----
    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y + Px(5.0f)), Col(kMuted), "Chroma rainbow");
    bool chroma = sdk::IsBlockOutlinesChroma();
    ImGui::SetCursorScreenPos(ImVec2(geo.settingsMax.x - Px(12.0f) - Px(64.0f), y));
    if (ToggleSwitch("##block_outlines_chroma", &chroma, &g_BlockOutlinesChromaAnim)) {
        sdk::SetBlockOutlinesChroma(chroma);
    }
    y += Px(38.0f);

    const float chromaSpeed = sdk::GetBlockOutlinesChromaSpeed();
    char speedText[16] = {};
    std::snprintf(speedText, sizeof(speedText), "%.1fx", static_cast<double>(chromaSpeed));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Chroma speed", speedText);
    y += Px(17.0f);
    float nextSpeed = chromaSpeed;
    if (PillSliderFloat("##block_outlines_chroma_speed", ImVec2(x, y), width, &nextSpeed,
                        sdk::kBlockOutlinesMinChromaSpeed, sdk::kBlockOutlinesMaxChromaSpeed)) {
        sdk::SetBlockOutlinesChromaSpeed(nextSpeed);
    }
    y += Px(34.0f);

    // ---- Presets ----
    struct BlockOutlinesPreset {
        const char* name;
        float r;
        float g;
        float b;
    };
    static constexpr BlockOutlinesPreset kPresets[] = {
        { "Aetherium Crimson", 239.0f / 255.0f, 68.0f / 255.0f, 68.0f / 255.0f },
        { "Electric Cyan", 34.0f / 255.0f, 211.0f / 255.0f, 238.0f / 255.0f },
        { "Emerald Mint", 52.0f / 255.0f, 211.0f / 255.0f, 153.0f / 255.0f },
        { "Royal Violet", 139.0f / 255.0f, 92.0f / 255.0f, 246.0f / 255.0f },
        { "Pure White", 1.0f, 1.0f, 1.0f },
    };
    DrawSettingLabel(dl, ImVec2(x, y), width, "Presets", nullptr);
    y += Px(17.0f);
    const float presetGap = Px(4.0f);
    const float presetH = Px(26.0f);
    const float presetW = (width - presetGap) * 0.5f;
    constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
    for (int i = 0; i < kPresetCount; ++i) {
        const int row = i / 2;
        const int col = i % 2;
        const bool selected = std::fabs(rgba[0] - kPresets[i].r) < 0.004f &&
                              std::fabs(rgba[1] - kPresets[i].g) < 0.004f &&
                              std::fabs(rgba[2] - kPresets[i].b) < 0.004f;
        ImGui::SetCursorScreenPos(
            ImVec2(x + static_cast<float>(col) * (presetW + presetGap),
                   y + static_cast<float>(row) * (presetH + presetGap)));
        if (OptionChip("##block_outlines_preset", kPresets[i].name, selected, ImVec2(presetW, presetH))) {
            // Presets recolour both the outline and the fill while keeping
            // each configured alpha.
            sdk::SetBlockOutlinesOutlineColor(kPresets[i].r, kPresets[i].g, kPresets[i].b, opacity);
            sdk::SetBlockOutlinesFillColor(kPresets[i].r, kPresets[i].g, kPresets[i].b, fillOpacity);
        }
    }
    y += Px(3.0f * 26.0f + 2.0f * 4.0f + 10.0f);

    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Requires the vanilla 'Outline Selection' video setting.", nullptr, width);
}

void FormatVirtualKeyName(int vk, char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }
    if (vk <= 0 || vk > 255) {
        std::snprintf(out, outSize, "None");
        return;
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        std::snprintf(out, outSize, "%c", static_cast<char>(vk));
        return;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        std::snprintf(out, outSize, "F%d", vk - VK_F1 + 1);
        return;
    }
    const char* name = nullptr;
    switch (vk) {
    case VK_SPACE: name = "Space"; break;
    case VK_TAB: name = "Tab"; break;
    case VK_RETURN: name = "Enter"; break;
    case VK_BACK: name = "Backspace"; break;
    case VK_INSERT: name = "Insert"; break;
    case VK_DELETE: name = "Delete"; break;
    case VK_HOME: name = "Home"; break;
    case VK_END: name = "End"; break;
    case VK_PRIOR: name = "Page Up"; break;
    case VK_NEXT: name = "Page Down"; break;
    case VK_LEFT: name = "Left"; break;
    case VK_RIGHT: name = "Right"; break;
    case VK_UP: name = "Up"; break;
    case VK_DOWN: name = "Down"; break;
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT: name = "Shift"; break;
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL: name = "Ctrl"; break;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU: name = "Alt"; break;
    case VK_CAPITAL: name = "Caps Lock"; break;
    case VK_OEM_1: name = ";"; break;
    case VK_OEM_2: name = "/"; break;
    case VK_OEM_3: name = "`"; break;
    case VK_OEM_4: name = "["; break;
    case VK_OEM_5: name = "\\"; break;
    case VK_OEM_6: name = "]"; break;
    case VK_OEM_7: name = "'"; break;
    case VK_OEM_PLUS: name = "="; break;
    case VK_OEM_COMMA: name = ","; break;
    case VK_OEM_MINUS: name = "-"; break;
    case VK_OEM_PERIOD: name = "."; break;
    default: break;
    }
    if (name != nullptr) {
        std::snprintf(out, outSize, "%s", name);
    } else {
        std::snprintf(out, outSize, "VK %02X", vk);
    }
}

bool IsBindableVirtualKey(int vk) {
    return vk > 0 && vk < 256 && !(vk >= VK_LBUTTON && vk <= VK_XBUTTON2);
}

// Fullbright gear panel: brightness slider (25%-100%) and click-to-bind
// toggle hotkey. State lives in the 26.71 SDK gamma module and saves to JSON.
void DrawFullbrightSettings(const CardGeometry& geo) {
    if (!geo.settingsOpen) {
        return;
    }

    // Capture the next keyboard press while binding. Keys are sampled raw so
    // the binding works even though the ClickGUI swallows game keyboard input.
    if (g_FullbrightBinding) {
        for (int vk = 1; vk < 256; ++vk) {
            const bool down = input::RawKeyDown(vk);
            const bool pressed = down && !g_FullbrightKeyWasDown[vk];
            g_FullbrightKeyWasDown[vk] = down;
            if (!pressed) {
                continue;
            }
            if (vk == VK_ESCAPE) {
                g_FullbrightBinding = false;
                break;
            }
            if (!IsBindableVirtualKey(vk)) {
                continue;
            }
            sdk::SetFullbrightHotkey(vk);
            g_FullbrightBinding = false;
            break;
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Raises the game's gamma floor so caves, night skies and underwater stay fully lit.", nullptr,
                width);
    y += Px(38.0f);

    char value[16] = {};
    int brightness = sdk::GetFullbrightBrightness();
    std::snprintf(value, sizeof(value), "%d%%", brightness);
    DrawSettingLabel(dl, ImVec2(x, y), width, "Brightness", value);
    y += Px(17.0f);
    if (PillSliderInt("##fullbright_brightness", ImVec2(x, y), width, &brightness,
                      sdk::kFullbrightMinBrightness, sdk::kFullbrightMaxBrightness, 1)) {
        sdk::SetFullbrightBrightness(brightness);
    }
    y += Px(34.0f);

    const int hotkey = sdk::GetFullbrightHotkey();
    char keyName[24] = {};
    FormatVirtualKeyName(hotkey, keyName, sizeof(keyName));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Quick hotkey", keyName);
    y += Px(17.0f);

    const float chipGap = Px(6.0f);
    const float chipH = Px(28.0f);
    const float bindW = (width - chipGap) * 0.66f;
    const float clearW = width - bindW - chipGap;
    const char* bindLabel = g_FullbrightBinding ? "Press a key..." : (hotkey != 0 ? "Rebind key" : "Bind key");
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (OptionChip("##fullbright_bind", bindLabel, g_FullbrightBinding, ImVec2(bindW, chipH))) {
        if (g_FullbrightBinding) {
            g_FullbrightBinding = false;
        } else {
            g_FullbrightBinding = true;
            for (int vk = 0; vk < 256; ++vk) {
                g_FullbrightKeyWasDown[vk] = input::RawKeyDown(vk);
            }
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(x + bindW + chipGap, y));
    if (OptionChip("##fullbright_clear", "None", hotkey == 0, ImVec2(clearW, chipH))) {
        g_FullbrightBinding = false;
        sdk::SetFullbrightHotkey(0);
    }
    y += Px(38.0f);

    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "The hotkey only toggles during gameplay - never while typing in chat.", nullptr, width);
}

void DrawCardBottomNote(const ImVec2& cardMin, const ImVec2& cardSize, const char* left, const char* right) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = SmallFont();
    const float fontSize = body->FontSize;
    const float rowH = Px(kCardSwitchHeight);
    const float y = cardMin.y + cardSize.y - Px(kCardBottomPad) - rowH;
    const ImVec2 leftSize = body->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, left);
    const ImVec2 rightSize = body->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, right);
    dl->AddText(body, fontSize, ImVec2(cardMin.x + Px(14.0f), y + (rowH - leftSize.y) * 0.5f), Col(kMuted), left);
    dl->AddText(body, fontSize,
                ImVec2(cardMin.x + cardSize.x - Px(14.0f) - rightSize.x, y + (rowH - rightSize.y) * 0.5f),
                Col(Accent(), 0.95f), right);
}

void DrawCenteredText(ImDrawList* dl, ImFont* font, float fontSize, const ImVec2& previewMin,
                      const ImVec2& previewMax, ImU32 color, const char* text) {
    const ImVec2 size = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    dl->AddText(font, fontSize,
                ImVec2(previewMin.x + (previewMax.x - previewMin.x - size.x) * 0.5f,
                       previewMin.y + (previewMax.y - previewMin.y - size.y) * 0.5f - Px(0.5f)),
                color, text);
}

// Block Outlines preview: an isometric cube whose faces use the live (chroma
// aware) fill color and whose edges use the outline color, with a centered
// #HEX readout.
void DrawBlockOutlinesPreview(ImDrawList* dl, const CardGeometry& geo, bool inWorld) {
    const bool enabled = sdk::IsBlockOutlinesEnabled();
    float outline[4] = {};
    float fill[4] = {};
    sdk::GetBlockOutlinesResolvedOutlineColor(outline);
    sdk::GetBlockOutlinesResolvedFillColor(fill);

    const float cx = (geo.previewMin.x + geo.previewMax.x) * 0.5f;
    const float cy = (geo.previewMin.y + geo.previewMax.y) * 0.5f + Px(2.0f);
    const float w = (geo.previewMax.x - geo.previewMin.x) * 0.24f;
    const float h = (geo.previewMax.y - geo.previewMin.y) * 0.24f;
    const ImVec2 a(cx - w, cy - h * 0.5f);
    const ImVec2 b(cx, cy - h);
    const ImVec2 c(cx + w, cy - h * 0.5f);
    const ImVec2 d(cx, cy);
    const ImVec2 e(cx - w, cy + h * 0.5f);
    const ImVec2 f(cx, cy + h);
    const ImVec2 g(cx + w, cy + h * 0.5f);

    auto faceColor = [&](float mul) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(std::clamp(fill[0] * mul, 0.0f, 1.0f),
                                                     std::clamp(fill[1] * mul, 0.0f, 1.0f),
                                                     std::clamp(fill[2] * mul, 0.0f, 1.0f), fill[3]));
    };
    dl->AddQuadFilled(a, d, f, e, faceColor(0.60f)); // left face
    dl->AddQuadFilled(d, c, g, f, faceColor(0.84f)); // right face
    dl->AddQuadFilled(a, b, c, d, faceColor(1.16f)); // top face

    const ImU32 edge =
        ImGui::ColorConvertFloat4ToU32(ImVec4(outline[0], outline[1], outline[2], outline[3]));
    const float edgeW = Px(1.5f);
    const ImVec2 topPts[4] = { a, b, c, d };
    dl->AddPolyline(topPts, 4, edge, ImDrawFlags_Closed, edgeW);
    const ImVec2 bottomPts[3] = { e, f, g };
    dl->AddPolyline(bottomPts, 3, edge, ImDrawFlags_Closed, edgeW);
    dl->AddLine(a, e, edge, edgeW);
    dl->AddLine(d, f, edge, edgeW);
    dl->AddLine(c, g, edge, edgeW);

    const int r255 = static_cast<int>(std::lround(std::clamp(outline[0], 0.0f, 1.0f) * 255.0f));
    const int g255 = static_cast<int>(std::lround(std::clamp(outline[1], 0.0f, 1.0f) * 255.0f));
    const int b255 = static_cast<int>(std::lround(std::clamp(outline[2], 0.0f, 1.0f) * 255.0f));
    char previewText[48] = {};
    if (!enabled) {
        std::snprintf(previewText, sizeof(previewText), "Block Outlines");
    } else if (!inWorld) {
        std::snprintf(previewText, sizeof(previewText), "World only");
    } else if (!sdk::IsBlockOutlinesTargetingBlock()) {
        std::snprintf(previewText, sizeof(previewText), "Target a block");
    } else {
        std::snprintf(previewText, sizeof(previewText), "#%02X%02X%02X  %d%%", r255, g255, b255,
                      static_cast<int>(std::lround(std::clamp(outline[3], 0.0f, 1.0f) * 100.0f)));
    }
    // Contrast against the fill tint.
    const float rawLum = 0.2126f * fill[0] + 0.7152f * fill[1] + 0.0722f * fill[2];
    const float effectiveLum = fill[3] * rawLum + (1.0f - fill[3]) * 0.06f;
    const ImVec4 textColor = effectiveLum > 0.62f ? ImVec4(0.03f, 0.04f, 0.06f, 1.0f) : kSilver;
    ImFont* previewFont = PreviewTitleFont();
    DrawCenteredText(dl, previewFont, previewFont->FontSize, geo.previewMin, geo.previewMax,
                     !enabled ? Col(kMuted) : Col(textColor), previewText);
}

// Fullbright preview: a brightness sun whose size/glow follows the configured
// brightness slider, with a state/brightness readout underneath.
void DrawFullbrightPreview(ImDrawList* dl, const CardGeometry& geo, bool inWorld) {
    const bool enabled = sdk::IsFullbrightEnabled();
    const bool active = enabled && inWorld;
    const int brightness = sdk::GetFullbrightBrightness();
    const int hotkey = sdk::GetFullbrightHotkey();

    const float cx = (geo.previewMin.x + geo.previewMax.x) * 0.5f;
    const float previewH = geo.previewMax.y - geo.previewMin.y;
    const float iconCy = geo.previewMin.y + previewH * 0.34f;
    const float t = std::clamp(static_cast<float>(brightness - sdk::kFullbrightMinBrightness) /
                                   static_cast<float>(sdk::kFullbrightMaxBrightness -
                                                      sdk::kFullbrightMinBrightness),
                               0.0f, 1.0f);
    const float radius = Px(4.5f + 2.5f * t);
    const ImU32 sunColor = active ? Col(Accent()) : Col(kMuted, 0.75f);
    if (active) {
        dl->AddCircleFilled(ImVec2(cx, iconCy), radius * 2.4f, Col(Accent(), 0.10f), 24);
        dl->AddCircleFilled(ImVec2(cx, iconCy), radius * 1.7f, Col(Accent(), 0.12f), 24);
    }
    dl->AddCircleFilled(ImVec2(cx, iconCy), radius, sunColor, 24);
    const float pi = 3.14159265358979323846f;
    for (int i = 0; i < 8; ++i) {
        const float angle = static_cast<float>(i) * (pi * 0.25f);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        const ImVec2 a(cx + c * (radius + Px(2.5f)), iconCy + s * (radius + Px(2.5f)));
        const ImVec2 b(cx + c * (radius + Px(5.5f)), iconCy + s * (radius + Px(5.5f)));
        dl->AddLine(a, b, sunColor, Px(1.5f));
    }

    char keyName[24] = {};
    FormatVirtualKeyName(hotkey, keyName, sizeof(keyName));
    char previewText[64] = {};
    if (!enabled) {
        std::snprintf(previewText, sizeof(previewText), "Fullbright");
    } else if (!inWorld) {
        std::snprintf(previewText, sizeof(previewText), "World only");
    } else if (hotkey != 0) {
        std::snprintf(previewText, sizeof(previewText), "Brightness %d%%  ·  %s", brightness, keyName);
    } else {
        std::snprintf(previewText, sizeof(previewText), "Brightness %d%%", brightness);
    }
    ImFont* previewFont = PreviewTitleFont();
    const ImVec2 textSize = previewFont->CalcTextSizeA(previewFont->FontSize, FLT_MAX, 0.0f, previewText);
    const float textCenterY = geo.previewMin.y + previewH * 0.70f;
    dl->AddText(previewFont, previewFont->FontSize,
                ImVec2(cx - textSize.x * 0.5f, textCenterY - textSize.y * 0.5f),
                active ? Col(Accent()) : Col(kMuted), previewText);
}

// ---------------------------------------------------------------------------
// Card contents
// ---------------------------------------------------------------------------

void DrawEyebrowAndHeading(const ImVec2& origin, const char* eyebrow, const char* heading, const char* subtitle) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* smallFont = SmallFont();
    ImFont* label = LabelFont();
    ImFont* title = TitleFont();

    dl->AddText(label, label->FontSize, origin, Col(Accent(), 0.90f), eyebrow);
    dl->AddText(title, title->FontSize, ImVec2(origin.x, origin.y + Px(24.0f)), Col(kSilver), heading);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(origin.x, origin.y + Px(55.0f)), Col(kMuted), subtitle);
}

void DrawSettingLabel(ImDrawList* dl, const ImVec2& pos, float width, const char* label, const char* value) {
    ImFont* font = LabelFont();
    const float fs = font->FontSize;
    dl->AddText(font, fs, pos, Col(kMuted), label);
    if (value != nullptr) {
        const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, value);
        dl->AddText(font, fs, ImVec2(pos.x + width - ts.x, pos.y), Col(Accent(), 0.96f), value);
    }
}

// ---------------------------------------------------------------------------
// Custom Crosshair (PvP tab + dedicated editor view)
// ---------------------------------------------------------------------------

std::uint32_t PackCrosshairBrush(const float rgba[4]) {
    auto channel = [](float value) -> std::uint32_t {
        return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    const std::uint32_t r = channel(rgba[0]);
    const std::uint32_t g = channel(rgba[1]);
    const std::uint32_t b = channel(rgba[2]);
    const std::uint32_t a = channel(rgba[3]);
    if (a == 0u) {
        return 0u;
    }
    return (r << 24) | (g << 16) | (b << 8) | a;
}

void UnpackCrosshairColor(std::uint32_t pixel, float out[4]) {
    out[0] = static_cast<float>((pixel >> 24) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((pixel >> 16) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((pixel >> 8) & 0xFFu) / 255.0f;
    out[3] = static_cast<float>(pixel & 0xFFu) / 255.0f;
}

// Draws the 15 x 15 grid centered at (centerX, centerY) using pixel-snapped
// square quads with no anti-aliasing or texture filtering.
void DrawCrosshairGridAt(ImDrawList* dl, const sdk::CrosshairGrid& grid, float centerX, float centerY, float cell,
                         float alphaMultiplier = 1.0f) {
    const int n = sdk::kCrosshairGridSize;
    const float total = cell * static_cast<float>(n);
    const float left = std::floor(centerX - total * 0.5f + 0.5f);
    const float top = std::floor(centerY - total * 0.5f + 0.5f);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const std::uint32_t pixel = grid[static_cast<std::size_t>(y * n + x)];
            const std::uint32_t rawAlpha = pixel & 0xFFu;
            if (rawAlpha == 0u) {
                continue;
            }
            const int a = static_cast<int>(std::lround(static_cast<float>(rawAlpha) * alphaMultiplier));
            if (a <= 0) {
                continue;
            }
            const int r = static_cast<int>((pixel >> 24) & 0xFFu);
            const int g = static_cast<int>((pixel >> 16) & 0xFFu);
            const int b = static_cast<int>((pixel >> 8) & 0xFFu);
            const float x0 = left + static_cast<float>(x) * cell;
            const float y0 = top + static_cast<float>(y) * cell;
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + cell, y0 + cell),
                              IM_COL32(r, g, b, static_cast<int>(std::clamp(a, 0, 255))));
        }
    }
}

void DrawCrosshairToggleRow(ImDrawList* dl, float x, float y, float width, const char* id, const char* label,
                            bool value, float* animation, void (*setter)(bool)) {
    const float rowHeight = Px(kCardSwitchHeight);
    ImFont* font = SmallFont();
    dl->AddText(font, font->FontSize,
                ImVec2(x, y + (rowHeight - font->FontSize) * 0.5f - Px(0.5f)), Col(kSilver), label);
    const float switchW = Px(64.0f);
    const float switchH = Px(28.0f);
    ImGui::SetCursorScreenPos(ImVec2(x + width - switchW, y));
    bool next = value;
    if (ToggleSwitch(id, &next, animation)) {
        if (setter != nullptr) {
            setter(next);
        }
    }
}

void DrawCrosshairSettings(const CardGeometry& geo) {
    if (!geo.settingsOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Paints a 15 x 15 RGBA crosshair rendered natively, with optional vanilla crosshair hiding.",
                nullptr, width);
    y += Px(34.0f);

    float pixelSize = sdk::GetCrosshairPixelSize();
    char value[16] = {};
    std::snprintf(value, sizeof(value), "%.1fx", static_cast<double>(pixelSize));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Pixel size", value);
    y += Px(16.0f);
    if (PillSliderFloat("##crosshair_card_size", ImVec2(x, y), width, &pixelSize, sdk::kCrosshairMinPixelSize,
                        sdk::kCrosshairMaxPixelSize)) {
        sdk::SetCrosshairPixelSize(pixelSize);
    }
    y += Px(32.0f);

    DrawCrosshairToggleRow(dl, x, y, width, "##crosshair_card_hide", "Hide Vanilla Crosshair",
                           sdk::IsCrosshairHideVanillaEnabled(), &g_CrosshairHideVanillaAnim,
                           &sdk::SetCrosshairHideVanillaEnabled);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, x, y, width, "##crosshair_card_third", "Show in Third Person",
                           sdk::IsCrosshairShowInThirdPerson(), &g_CrosshairThirdPersonAnim,
                           &sdk::SetCrosshairShowInThirdPerson);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, x, y, width, "##crosshair_card_attack", "Dynamic Attack Scale",
                           sdk::IsCrosshairDynamicAttackScaleEnabled(), &g_CrosshairAttackScaleAnim,
                           &sdk::SetCrosshairDynamicAttackScaleEnabled);
}

void DrawCrosshairPreview(ImDrawList* dl, const CardGeometry& geo) {
    const bool enabled = sdk::IsCrosshairEnabled();
    const sdk::CrosshairGrid grid = sdk::GetCrosshairGrid();
    const float cell = std::clamp(std::round(sdk::GetCrosshairPixelSize()), sdk::kCrosshairMinPixelSize,
                                  sdk::kCrosshairMaxPixelSize);
    const float cx = (geo.previewMin.x + geo.previewMax.x) * 0.5f;
    const float cy = (geo.previewMin.y + geo.previewMax.y) * 0.5f;
    DrawCrosshairGridAt(dl, grid, cx, cy, cell, enabled ? 1.0f : 0.45f);
}

void DrawCrosshairCardFooter(const ImVec2& cardMin, const ImVec2& cardSize, bool inWorld) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = SmallFont();
    const float rowH = Px(kCardSwitchHeight);
    const ImVec2 rowPos(cardMin.x + Px(14.0f), cardMin.y + cardSize.y - Px(kCardBottomPad) - rowH);
    const ImVec2 editSize(Px(72.0f), rowH);
    const ImVec2 editMin(cardMin.x + cardSize.x - Px(14.0f) - editSize.x, rowPos.y);

    const bool enabled = sdk::IsCrosshairEnabled();
    const ImVec4 disabledColor(0.84f, 0.88f, 0.94f, 0.42f);
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
    const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
    const ImVec2 statusSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, status);
    dl->AddText(body, body->FontSize,
                ImVec2(editMin.x - Px(10.0f) - statusSize.x, rowPos.y + (rowH - statusSize.y) * 0.5f),
                Col(statusColor), status);

    ImGui::SetCursorScreenPos(rowPos);
    bool nextEnabled = enabled;
    if (ToggleSwitch("##crosshair_toggle", &nextEnabled, &g_CrosshairAnim)) {
        sdk::SetCrosshairEnabled(nextEnabled);
    }

    ImGui::PushID("##crosshair_edit_button");
    ImGui::SetCursorScreenPos(editMin);
    const bool clicked = ImGui::InvisibleButton("##edit", editSize);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImGui::PopID();
    if (hovered) {
        ImGui::SetTooltip("Open the 15 x 15 crosshair pixel editor");
    }

    const ImVec4 crimson(0.937f, 0.267f, 0.267f, 1.0f); // #EF4444 Origami Crimson
    const ImVec4 crimsonHover(0.973f, 0.443f, 0.443f, 1.0f);
    const float rounding = rowH * 0.5f;
    if (hovered || held) {
        dl->AddRectFilled(ImVec2(editMin.x - Px(2.0f), editMin.y - Px(2.0f)),
                          ImVec2(editMin.x + editSize.x + Px(2.0f), editMin.y + editSize.y + Px(2.0f)),
                          Col(crimson, 0.18f), rounding + Px(2.0f));
    }
    dl->AddRectFilled(editMin, Add(editMin, editSize), Col((hovered || held) ? crimsonHover : crimson), rounding);
    dl->AddRect(editMin, Add(editMin, editSize), Col(ImVec4(1.0f, 1.0f, 1.0f, 0.30f)), rounding, 0, Px(1.0f));
    ImFont* editFont = LabelFont();
    const ImVec2 editTs = editFont->CalcTextSizeA(editFont->FontSize, FLT_MAX, 0.0f, "Edit");
    dl->AddText(editFont, editFont->FontSize,
                ImVec2(editMin.x + (editSize.x - editTs.x) * 0.5f,
                       editMin.y + (editSize.y - editTs.y) * 0.5f - Px(0.5f)),
                Col(ImVec4(1.0f, 1.0f, 1.0f, 0.97f)), "Edit");

    if (clicked) {
        g_FullbrightBinding = false;
        g_CrosshairEditorOpen = true;
        g_CrosshairEditor.strokeActive = false;
        g_CrosshairEditor.strokeErase = false;
        g_CrosshairEditor.strokeLastX = -1;
        g_CrosshairEditor.strokeLastY = -1;
    }
}

// ---------------------------------------------------------------------------
// Primed TNT Timer (PvP tab card + floating fuse pills)
// ---------------------------------------------------------------------------

void FormatTntCountdown(char* out, std::size_t size, int precision, float secondsLeft) {
    if (precision == sdk::kTntTimerPrecisionTicks) {
        std::snprintf(out, size, "%dt",
                      static_cast<int>(std::lround(std::clamp(secondsLeft, 0.0f, 2000.0f) * 20.0f)));
    } else if (precision == sdk::kTntTimerPrecisionOneDecimal) {
        std::snprintf(out, size, "%.1fs", static_cast<double>(secondsLeft));
    } else {
        std::snprintf(out, size, "%.2fs", static_cast<double>(secondsLeft));
    }
}

// 1px dynamic pill border colour: Emerald while > 2.00 s, Amber for the
// 1.00-2.00 s window, and Origami Crimson below 1.00 s with a subtle pulse.
ImVec4 TntTimerBorderColor(float secondsLeft, double nowSeconds) {
    if (secondsLeft > 2.0f) {
        return ImVec4(0.063f, 0.725f, 0.506f, 1.0f); // #10B981 Emerald
    }
    if (secondsLeft >= 1.0f) {
        return ImVec4(0.961f, 0.620f, 0.043f, 1.0f); // #F59E0B Amber
    }
    const float pulse = 0.5f + 0.5f * std::sinf(static_cast<float>(nowSeconds) * 9.0f);
    return ImVec4(0.937f, 0.267f, 0.267f, 0.70f + 0.30f * pulse); // #EF4444 Crimson
}

// Draws one Smoked Obsidian glass pill with the countdown text and the
// optional 2px bottom fuse progress bar (100% -> 0%). alphaMul dims the whole
// pill; the card preview uses it while the module is disabled.
void DrawTntPillAt(ImDrawList* dl, float centerX, float centerY, float secondsLeft, float progress,
                   float scale, bool progressBar, int precision, float alphaMul = 1.0f) {
    char text[24] = {};
    FormatTntCountdown(text, sizeof(text), precision, secondsLeft);
    ImFont* font = ValueMidFont();
    const float fontSize = std::max(10.0f, Px(17.0f) * scale);
    const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    const float padX = fontSize * 0.60f;
    const float padY = fontSize * 0.42f;
    const float barH = progressBar ? std::max(2.0f, Px(2.0f)) : 0.0f;
    const float rounding = Px(6.0f);
    const ImVec2 pillMin(centerX - ts.x * 0.5f - padX, centerY - ts.y * 0.5f - padY);
    const ImVec2 pillMax(centerX + ts.x * 0.5f + padX, centerY + ts.y * 0.5f + padY + barH);

    // Smoked Obsidian glass fill rgba(10,10,14,0.65).
    dl->AddRectFilled(pillMin, pillMax, IM_COL32(10, 10, 14, static_cast<int>(166 * alphaMul)), rounding);

    const ImVec4 border = TntTimerBorderColor(secondsLeft, ImGui::GetTime());
    const ImU32 borderU32 = ImGui::ColorConvertFloat4ToU32(
        ImVec4(border.x, border.y, border.z, std::clamp(border.w * alphaMul, 0.0f, 1.0f)));
    if (progressBar) {
        const float inset = Px(1.0f);
        const float trackW = pillMax.x - pillMin.x - inset * 2.0f;
        const ImVec2 trackMin(pillMin.x + inset, pillMax.y - inset - barH);
        const ImVec2 trackMax(pillMin.x + inset + trackW, pillMax.y - inset);
        dl->AddRectFilled(trackMin, trackMax,
                          ImGui::ColorConvertFloat4ToU32(
                              ImVec4(border.x, border.y, border.z, 0.22f * alphaMul)),
                          barH * 0.5f);
        const float fillW = trackW * std::clamp(progress, 0.0f, 1.0f);
        if (fillW > 0.5f) {
            dl->AddRectFilled(trackMin, ImVec2(trackMin.x + fillW, trackMax.y),
                              ImGui::ColorConvertFloat4ToU32(
                                  ImVec4(border.x, border.y, border.z, 0.95f * alphaMul)),
                              barH * 0.5f);
        }
    }
    // Subtle glow ring while pulsing below 1.00 s.
    if (secondsLeft < 1.0f) {
        dl->AddRect(ImVec2(pillMin.x - Px(1.5f), pillMin.y - Px(1.5f)),
                    ImVec2(pillMax.x + Px(1.5f), pillMax.y + Px(1.5f)),
                    ImGui::ColorConvertFloat4ToU32(
                        ImVec4(border.x, border.y, border.z, 0.22f * border.w * alphaMul)),
                    rounding + Px(1.5f), 0, Px(3.0f));
    }
    dl->AddRect(pillMin, pillMax, borderU32, rounding, 0, Px(1.0f));
    dl->AddText(font, fontSize, ImVec2(centerX - ts.x * 0.5f, centerY - ts.y * 0.5f),
                IM_COL32(248, 250, 252, static_cast<int>(255 * alphaMul)), text); // #F8FAFC
}

void DrawTntTimerSettings(const CardGeometry& geo) {
    if (!geo.settingsOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Floating fuse countdown pills above every primed TNT, projected through the live camera.",
                nullptr, width);
    y += Px(34.0f);

    float distance = sdk::GetTntTimerMaxDistance();
    char value[16] = {};
    std::snprintf(value, sizeof(value), "%.0f blocks", static_cast<double>(distance));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Max Render Distance", value);
    y += Px(16.0f);
    if (PillSliderFloat("##tnt_timer_distance", ImVec2(x, y), width, &distance, sdk::kTntTimerMinDistance,
                        sdk::kTntTimerMaxDistance)) {
        sdk::SetTntTimerMaxDistance(distance);
    }
    y += Px(32.0f);

    DrawCrosshairToggleRow(dl, x, y, width, "##tnt_timer_bar", "Show Fuse Progress Bar",
                           sdk::IsTntTimerProgressBarEnabled(), &g_TntTimerBarAnim,
                           &sdk::SetTntTimerProgressBarEnabled);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, x, y, width, "##tnt_timer_scaling", "Distance Scaling",
                           sdk::IsTntTimerDistanceScalingEnabled(), &g_TntTimerScaleAnim,
                           &sdk::SetTntTimerDistanceScalingEnabled);
    y += Px(32.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(kMuted), "Decimal Precision");
    y += Px(18.0f);
    static const char* const kTntPrecisionLabels[sdk::kTntTimerPrecisionCount] = {
        "2 Decimals (3.45s)",
        "1 Decimal (3.5s)",
        "Ticks (69t)",
    };
    const float chipGap = Px(4.0f);
    const float chipH = Px(26.0f);
    const float chipW = (width - chipGap * 2.0f) / 3.0f;
    const int precision = sdk::GetTntTimerPrecision();
    for (int i = 0; i < sdk::kTntTimerPrecisionCount; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(x + static_cast<float>(i) * (chipW + chipGap), y));
        if (OptionChip("##tnt_timer_precision", kTntPrecisionLabels[i], precision == i,
                       ImVec2(chipW, chipH))) {
            sdk::SetTntTimerPrecision(i);
        }
    }
}

// Card preview: a simulated fuse sweeping 4.00 s -> 0 so all three threshold
// colours (Emerald / Amber / Crimson) show while the gear panel is closed.
void DrawTntTimerPreview(ImDrawList* dl, const CardGeometry& geo, bool inWorld) {
    const bool enabled = sdk::IsTntTimerEnabled();
    const float previewH = geo.previewMax.y - geo.previewMin.y;
    const float cx = (geo.previewMin.x + geo.previewMax.x) * 0.5f;
    const float cycle = static_cast<float>(std::fmod(ImGui::GetTime(), 5.0));
    const float secondsLeft = 4.0f * (1.0f - cycle / 5.0f);
    DrawTntPillAt(dl, cx, geo.previewMin.y + previewH * 0.42f, secondsLeft, secondsLeft / 4.0f,
                  enabled ? 1.05f : 0.95f, sdk::IsTntTimerProgressBarEnabled(), sdk::GetTntTimerPrecision(),
                  enabled ? 1.0f : 0.45f);

    const char* status = !enabled ? "TNT Timer" : (!inWorld ? "World only" : "Tracking primed TNT");
    ImFont* previewFont = PreviewTitleFont();
    DrawCenteredText(dl, previewFont, previewFont->FontSize,
                     ImVec2(geo.previewMin.x, geo.previewMin.y + previewH * 0.62f), geo.previewMax,
                     !enabled ? Col(kMuted)
                              : (inWorld ? Col(Accent()) : Col(ImVec4(0.96f, 0.72f, 0.38f, 0.92f))),
                     status);
}

// Floating fuse pills over every primed TNT, drawn on the background draw
// list (world-anchored, never part of the ClickGUI) while in-world with the
// menu closed.
void DrawTntTimer(bool menuOpen) {
    if (menuOpen) {
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    sdk::UpdateTntTimerState(io.DisplaySize.x, io.DisplaySize.y);
    const std::vector<sdk::TntTimerPill>& pills = sdk::GetTntTimerPills();
    if (pills.empty()) {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const bool distanceScaling = sdk::IsTntTimerDistanceScalingEnabled();
    const float maxDistance = sdk::GetTntTimerMaxDistance();
    const bool progressBar = sdk::IsTntTimerProgressBarEnabled();
    const int precision = sdk::GetTntTimerPrecision();
    for (const sdk::TntTimerPill& pill : pills) {
        float scale = 1.0f;
        if (distanceScaling) {
            // Slight proximity scaling: 1.28x right next to the camera easing
            // down to 0.75x at the render distance cap.
            const float t = std::clamp(pill.distance / std::max(1.0f, maxDistance), 0.0f, 1.0f);
            scale = 1.28f - 0.53f * t;
        }
        DrawTntPillAt(dl, pill.x, pill.y, pill.secondsLeft, pill.progress, scale, progressBar, precision);
    }
}

// ---------------------------------------------------------------------------
// Java Chat HUD widget - Java Edition style chat overlay (ported from
// sh-ayu/JavaChat, MIT License). Bottom-left message stack above the hotbar
// plus a slim 12px input bar with Brigadier syntax coloring.
// ---------------------------------------------------------------------------

ImVec4 JavaChatSectionColor(char code) {
    switch (static_cast<char>(std::tolower(static_cast<unsigned char>(code)))) {
    case '0': return ImVec4(0.19f, 0.19f, 0.19f, 1.0f); // black
    case '1': return ImVec4(0.19f, 0.19f, 0.56f, 1.0f); // dark blue
    case '2': return ImVec4(0.19f, 0.56f, 0.19f, 1.0f); // dark green
    case '3': return ImVec4(0.19f, 0.56f, 0.56f, 1.0f); // dark aqua
    case '4': return ImVec4(0.56f, 0.19f, 0.19f, 1.0f); // dark red
    case '5': return ImVec4(0.56f, 0.19f, 0.56f, 1.0f); // dark purple
    case '6': return ImVec4(0.56f, 0.56f, 0.19f, 1.0f); // gold
    case '7': return ImVec4(0.56f, 0.56f, 0.56f, 1.0f); // gray
    case '8': return ImVec4(0.31f, 0.31f, 0.31f, 1.0f); // dark gray
    case '9': return ImVec4(0.31f, 0.31f, 1.00f, 1.0f); // blue
    case 'a': return ImVec4(0.31f, 1.00f, 0.31f, 1.0f); // green
    case 'b': return ImVec4(0.31f, 1.00f, 1.00f, 1.0f); // aqua
    case 'c': return ImVec4(1.00f, 0.31f, 0.31f, 1.0f); // red
    case 'd': return ImVec4(1.00f, 0.31f, 1.00f, 1.0f); // light purple
    case 'e': return ImVec4(1.00f, 1.00f, 0.31f, 1.0f); // yellow
    case 'f': return ImVec4(1.00f, 1.00f, 1.00f, 1.0f); // white
    default:  return ImVec4(1.00f, 1.00f, 1.00f, 1.0f);
    }
}

// Renders one wrapped chat line with full § color / style carry-over, optional
// URL highlight, and faint drop shadow.
void DrawJavaChatLine(ImDrawList* dl, ImFont* font, float fontSize, const java_chat::RenderedLine& line,
                      bool hovered) {
    ImDrawList* shadowDl = dl;
    const float shadow = Px(1.0f);
    // Background strip.
    const float bgAlpha = std::clamp(line.bgAlpha * g_JavaChatOpacity(), 0.0f, 1.0f);
    if (bgAlpha > 0.001f) {
        dl->AddRectFilled(ImVec2(line.x - Px(2.0f), line.y), ImVec2(line.x + line.w + Px(2.0f), line.y + line.h),
                          IM_COL32(0, 0, 0, static_cast<int>(255 * bgAlpha)), Px(3.0f));
    }
    // Parse § codes and draw runs.
    float cx = line.x;
    float cy = line.y + (line.h - fontSize) * 0.5f;
    size_t i = 0;
    ImVec4 curCol(1.0f, 1.0f, 1.0f, std::clamp(line.textAlpha, 0.0f, 1.0f));
    bool bold = false, italic = false, obf = false;
    while (i < line.text.size()) {
        size_t seqLen = 0;
        char code = 0;
        if (java_chat::isSectionCodeAt(line.text, i, seqLen, code)) {
            char lo = static_cast<char>(std::tolower(static_cast<unsigned char>(code)));
            if (lo == 'r') { curCol = ImVec4(1,1,1,std::clamp(line.textAlpha,0.0f,1.0f)); bold=italic=obf=false; }
            else if (lo == 'k') obf = true;
            else if (lo == 'l') bold = true;
            else if (lo == 'o') italic = true;
            else if (java_chat::isColorCode(lo)) { curCol = JavaChatSectionCodeColor(lo); curCol.w = std::clamp(line.textAlpha,0.0f,1.0f); bold=italic=obf=false; }
            i += seqLen;
            continue;
        }
        // Find the end of this plain run.
        size_t j = i;
        while (j < line.text.size()) {
            size_t sl = 0; char c = 0;
            if (java_chat::isSectionCodeAt(line.text, j, sl, c)) break;
            ++j;
        }
        std::string_view run = line.text.substr(i, j - i);
        if (!run.empty()) {
            ImVec4 col = curCol;
            // Bold/italic approximated by color brightness (no bold font variant).
            ImU32 colU32 = ImGui::ColorConvertFloat4ToU32(col);
            // Drop shadow.
            dl->AddText(font, fontSize, ImVec2(cx + shadow, cy + shadow), IM_COL32(0,0,0,static_cast<int>(255*col.w*0.5f)), std::string(run).c_str());
            dl->AddText(font, fontSize, ImVec2(cx, cy), colU32, std::string(run).c_str());
        }
        // Advance cx by measured run width.
        cx += font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, std::string(run).c_str()).x;
        i = j;
    }
    if (line.hasUrl && hovered) {
        dl->AddRect(ImVec2(line.x - Px(2.0f), line.y), ImVec2(line.x + line.w + Px(2.0f), line.y + line.h),
                    Col(ImVec4(0.31f, 1.00f, 1.00f, 0.9f)), Px(3.0f), 0, Px(1.0f));
    }
}

void DrawJavaChatWidget(bool menuOpen) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(260.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }
    sdk::UpdateJavaChatState(ImGui::GetTime());
    const bool enabled = sdk::IsJavaChatEnabled();
    const bool inWorld = input::IsInWorld();
    if (!enabled || !inWorld) {
        return;
    }

    const double nowSec = ImGui::GetTime();
    auto state = java_chat::JavaChatRenderStateSnapshot();
    state.chatOpen = g_JavaChatInputOpen;
    if (!state.enabled || (!state.anyVisible && !g_JavaChatInputOpen)) {
        return;
    }

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* font = HudValueFont();
    const float fontSize = font->FontSize;

    // Bottom-left message stack.
    for (auto const& line : state.lines) {
        bool hovered = false;
        if (line.hasUrl && io.MousePos.x >= line.x && io.MousePos.x <= line.x + line.w &&
            io.MousePos.y >= line.y && io.MousePos.y <= line.y + line.h) {
            hovered = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        DrawJavaChatLine(dl, font, fontSize, line, hovered);
    }
}

// Slim 12px bottom input bar with Brigadier syntax coloring.
void DrawJavaChatInputBar(bool menuOpen) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!sdk::IsJavaChatEnabled() || !input::IsInWorld()) {
        return;
    }
    if (!g_JavaChatInputOpen && !menuOpen) {
        return;
    }

    const float barH = Px(java_chat::kInputBarHeight);
    const float barW = Px(520.0f);
    const float x = Px(4.0f);
    const float y = io.DisplaySize.y - Px(40.0f) - barH - Px(4.0f);

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + barW, y + barH), IM_COL32(0, 0, 0, 180), Px(4.0f));
    dl->AddRect(ImVec2(x, y), ImVec2(x + barW, y + barH), Col(ImVec4(1,1,1,0.4f)), Px(4.0f), 0, Px(1.0f));

    // Syntax-colored preview of the input.
    std::string colored = java_chat::formatJavaCommandSyntax(g_JavaChatInputText, {}, false, false);
    ImFont* font = HudValueFont();
    const float fontSize = barH * 0.9f;
    // Simple single-line render (no wrap) - colored text.
    size_t i = 0;
    float cx = x + Px(6.0f);
    float cy = y + (barH - fontSize) * 0.5f;
    ImVec4 curCol(1,1,1,1);
    while (i < colored.size()) {
        size_t sl = 0; char c = 0;
        if (java_chat::isSectionCodeAt(colored, i, sl, c)) {
            char lo = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (java_chat::isColorCode(lo)) curCol = JavaChatSectionColor(lo);
            i += sl;
            continue;
        }
        size_t j = i;
        while (j < colored.size()) { size_t s2=0; char cc=0; if (java_chat::isSectionCodeAt(colored,j,s2,cc)) break; ++j; }
        std::string_view run = colored.substr(i, j-i);
        dl->AddText(font, fontSize, ImVec2(cx, cy), ImGui::ColorConvertFloat4ToU32(curCol), std::string(run).c_str());
        cx += font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, std::string(run).c_str()).x;
        i = j;
    }

    // Caret.
    if (g_JavaChatInputOpen) {
        dl->AddLine(ImVec2(cx, cy), ImVec2(cx, cy + fontSize), IM_COL32(255,255,255,255), Px(1.0f));
    }

    // Input capture (only when ClickGUI closed).
    if (g_JavaChatInputOpen && !menuOpen) {
        ImGui::SetNextWindowPos(ImVec2(x, y));
        ImGui::SetNextWindowSize(ImVec2(barW, barH));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0,0,0,0));
        ImGui::Begin("##java_chat_input", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav);
        ImGui::SetCursorScreenPos(ImVec2(x + Px(6.0f), y + Px(1.0f)));
        bool captured = false;
        if (ImGui::InputText("##java_chat_input_text", &g_JavaChatInputText,
                             ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways,
                             nullptr, (void*)&captured)) {
            // Enter pressed: send.
            std::string txt = g_JavaChatInputText;
            if (!txt.empty()) {
                sdk::SendJavaChatText(txt);
            }
            g_JavaChatInputOpen = false;
            g_JavaChatInputText.clear();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            g_JavaChatInputOpen = false;
            g_JavaChatInputText.clear();
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }
}

// ClickGUI settings for the Java Chat card.
void DrawJavaChatSettings(const CardGeometry& geo) {
    if (!geo.settingsOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Java Edition style chat overlay with § colors, duplicate compaction, timestamps, and search.",
                nullptr, width);
    y += Px(34.0f);

    float widthVal = sdk::GetJavaChatWidth();
    char value[16] = {};
    std::snprintf(value, sizeof(value), "%.0f px", static_cast<double>(widthVal));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Chat Width", value);
    y += Px(16.0f);
    if (PillSliderFloat("##java_chat_width", ImVec2(x, y), width, &widthVal, 240.0f, 520.0f)) {
        sdk::SetJavaChatWidth(widthVal);
    }
    y += Px(32.0f);

    float opacity = sdk::GetJavaChatOpacity();
    std::snprintf(value, sizeof(value), "%.0f%%", static_cast<double>(opacity * 100.0));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Background Opacity", value);
    y += Px(16.0f);
    if (PillSliderFloat("##java_chat_opacity", ImVec2(x, y), width, &opacity, 0.0f, 1.0f)) {
        sdk::SetJavaChatOpacity(opacity);
    }
    y += Px(32.0f);

    DrawCrosshairToggleRow(dl, x, y, width, "##java_chat_compact", "Compact Duplicates [xN]",
                           sdk::IsJavaChatCompactDuplicates(), &g_JavaChatAnim,
                           &sdk::SetJavaChatCompactDuplicates);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, x, y, width, "##java_chat_timestamps", "Show Timestamps [HH:MM]",
                           sdk::IsJavaChatShowTimestamps(), &g_JavaChatAnim,
                           &sdk::SetJavaChatShowTimestamps);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, x, y, width, "##java_chat_clear", "Clear History on World Switch",
                           sdk::IsJavaChatClearHistoryOnWorldSwitch(), &g_JavaChatAnim,
                           &sdk::SetJavaChatClearHistoryOnWorldSwitch);
}

void DrawJavaChatPreview(ImDrawList* dl, const CardGeometry& geo, bool inWorld) {
    const bool enabled = sdk::IsJavaChatEnabled();
    const float previewH = geo.previewMax.y - geo.previewMin.y;
    const float cx = (geo.previewMin.x + geo.previewMax.x) * 0.5f;
    const float cy = geo.previewMin.y + previewH * 0.35f;

    ImFont* font = ValueMidFont();
    const float fontSize = std::max(12.0f, Px(15.0f) * (enabled ? 1.0f : 0.5f));
    char line1[48] = {};
    std::snprintf(line1, sizeof(line1), "\xC2\xA7" "a<Steve> \xC2\xA7" "fHello, world!");
    const ImVec2 t1 = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, line1);
    dl->AddText(font, fontSize, ImVec2(cx - t1.x * 0.5f, cy - t1.y * 0.5f),
                Col(ImVec4(1,1,1, enabled ? 0.9f : 0.4f)), line1);
    char line2[48] = {};
    std::snprintf(line2, sizeof(line2), "\xC2\xA7" "c[Server] \xC2\xA7" "7[x3]");
    const ImVec2 t2 = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, line2);
    dl->AddText(font, fontSize, ImVec2(cx - t2.x * 0.5f, cy + t1.y * 0.6f),
                Col(ImVec4(1,1,1, enabled ? 0.7f : 0.3f)), line2);

    const char* status = !enabled ? "Java Chat" : (!inWorld ? "World only" : "Chat mirroring");
    ImFont* previewFont = PreviewTitleFont();
    DrawCenteredText(dl, previewFont, previewFont->FontSize,
                     ImVec2(geo.previewMin.x, geo.previewMin.y + previewH * 0.72f), geo.previewMax,
                     !enabled ? Col(kMuted) : (inWorld ? Col(Accent()) : Col(ImVec4(0.96f, 0.72f, 0.38f, 0.92f))),
                     status);
}

void DrawCrosshairEditor() {

ImVec4 ComboCounterValueColor(int combo) {
    if (combo >= 10) {
        return ImVec4(0.937f, 0.267f, 0.267f, 1.0f); // #EF4444 Origami Crimson
    }
    if (combo >= 3) {
        return ImVec4(0.961f, 0.620f, 0.043f, 1.0f); // #F59E0B Amber
    }
    if (combo >= 1) {
        return ImVec4(0.960f, 0.980f, 1.000f, 1.0f); // silver-white
    }
    return ImVec4(0.950f, 0.960f, 0.980f, 0.60f);    // muted while empty
}

void DrawComboCounterWidget(bool menuOpen) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < Px(220.0f) || io.DisplaySize.y < Px(180.0f)) {
        return;
    }
    const sdk::ComboCounterRenderState state = sdk::GetComboCounterRenderState();
    if (!state.enabled || !state.inWorld) {
        return;
    }
    if (!menuOpen && state.combo == 0 && sdk::IsComboCounterHideWhenZero()) {
        return;
    }

    const float widgetScale = std::clamp(g_ComboScale, 0.5f, 2.0f);
    ImFont* valueFont = HudValueFont();
    ImFont* smallFont = SmallFont();
    const float fontSize = valueFont->FontSize * widgetScale;
    const float smallFontSize = smallFont->FontSize * widgetScale;
    const float padX = Px(12.0f) * widgetScale;
    const float padY = Px(9.0f) * widgetScale;
    const float lineGap = Px(3.0f) * widgetScale;

    const bool showBest = sdk::IsComboCounterShowSessionBest() && state.sessionBest > 0;
    char top[24] = {};
    std::snprintf(top, sizeof(top), "Combo: %d", state.combo);
    char bestLine[32] = {};
    std::snprintf(bestLine, sizeof(bestLine), "Best: %d", state.sessionBest);
    const ImVec2 topSize = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, top);
    const ImVec2 bestSize = showBest ? smallFont->CalcTextSizeA(smallFontSize, FLT_MAX, 0.0f, bestLine)
                                     : ImVec2();
    const float contentH = topSize.y + (showBest ? (lineGap + bestSize.y) : 0.0f);
    const ImVec2 size(std::ceil(std::max(topSize.x, bestSize.x) + padX * 2.0f),
                      std::ceil(contentH + padY * 2.0f));

    DragContext ctx = BeginHudWidgetDrag("##ComboDrag", "##combo_drag", g_ComboPosNorm, size, menuOpen,
                                         ImVec2(0.0f, 0.0f), nullptr, &g_ComboScale, 0.5f, 2.0f, true);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 minPos = ctx.pos;
    const ImVec2 maxPos = Add(minPos, size);

    DrawHudWidgetPanel(dl, minPos, maxPos, g_ComboBgOpacity);

    const ImVec4 valueColor = ComboCounterValueColor(state.combo);
    const ImVec2 topPos(minPos.x + padX, minPos.y + padY + (contentH - topSize.y) * 0.0f);
    dl->AddText(valueFont, fontSize, topPos, Col(valueColor), top);

    if (showBest) {
        const ImVec2 bestPos(minPos.x + padX,
                             minPos.y + padY + topSize.y + lineGap + (bestSize.y - bestSize.y) * 0.5f);
        dl->AddText(smallFont, smallFontSize, bestPos, Col(kSilver, 0.80f), bestLine);
    }
}

void DrawComboCounterSettings(const CardGeometry& geo) {
    if (!geo.settingsOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    const float x = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    float y = geo.settingsMin.y + Px(12.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(x, y), Col(Accent(), 0.94f), "MODULE SETTINGS");
    y += Px(20.0f);
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(x, y), Col(kMuted),
                "Tracks consecutive hits landed by the local player in a glass HUD pill.",
                nullptr, width);
    y += Px(34.0f);

    float timeout = sdk::GetComboCounterResetTimeout();
    char value[16] = {};
    std::snprintf(value, sizeof(value), "%.1fs", static_cast<double>(timeout));
    DrawSettingLabel(dl, ImVec2(x, y), width, "Reset Timeout", value);
    y += Px(16.0f);
    if (PillSliderFloat("##combo_timeout", ImVec2(x, y), width, &timeout,
                        sdk::kComboCounterResetTimeoutMin, sdk::kComboCounterResetTimeoutMax)) {
        sdk::SetComboCounterResetTimeout(timeout);
    }
    y += Px(32.0f);

    DrawCrosshairToggleRow(dl, x, y, width, "##combo_players_only", "Players Only",
                           sdk::IsComboCounterPlayersOnly(), &g_ComboPlayersOnlyAnim,
                           &sdk::SetComboCounterPlayersOnly);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, x, y, width, "##combo_session_best", "Show Session Best",
                           sdk::IsComboCounterShowSessionBest(), &g_ComboSessionBestAnim,
                           &sdk::SetComboCounterShowSessionBest);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, x, y, width, "##combo_hide_zero", "Hide When Zero",
                           sdk::IsComboCounterHideWhenZero(), &g_ComboHideZeroAnim,
                           &sdk::SetComboCounterHideWhenZero);
}

void DrawComboCounterPreview(ImDrawList* dl, const CardGeometry& geo, bool inWorld) {
    const bool enabled = sdk::IsComboCounterEnabled();
    const float previewH = geo.previewMax.y - geo.previewMin.y;
    const float cx = (geo.previewMin.x + geo.previewMax.x) * 0.5f;
    const float cy = geo.previewMin.y + previewH * 0.40f;

    const ImVec4 crimson(0.937f, 0.267f, 0.267f, 1.0f);
    const ImVec4 amber(0.961f, 0.620f, 0.043f, 1.0f);
    ImFont* valueFont = ValueMidFont();
    const float fontSize = std::max(14.0f, Px(22.0f) * (enabled ? 1.05f : 0.95f));

    char top[24] = {};
    std::snprintf(top, sizeof(top), "Combo: %d", enabled ? 12 : 0);
    const ImVec2 topSize = valueFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, top);
    const ImVec2 topPos(cx - topSize.x * 0.5f, cy - topSize.y * 0.5f);
    dl->AddText(valueFont, fontSize, topPos, Col(enabled ? amber : ImVec4(1.0f, 1.0f, 1.0f, 0.45f)),
                top);

    char bestLine[32] = {};
    std::snprintf(bestLine, sizeof(bestLine), "Best: %d", enabled ? 24 : 0);
    const float smallSize = std::max(11.0f, Px(14.0f) * (enabled ? 1.05f : 0.95f));
    const ImVec2 bestSize = valueFont->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, bestLine);
    const ImVec2 bestPos(cx - bestSize.x * 0.5f, cy + topSize.y * 0.5f + Px(4.0f));
    dl->AddText(valueFont, smallSize, bestPos, Col(kSilver, enabled ? 0.90f : 0.50f), bestLine);

    const char* status = !enabled ? "Combo Counter" : (!inWorld ? "World only" : "Tracking hits");
    ImFont* previewFont = PreviewTitleFont();
    DrawCenteredText(dl, previewFont, previewFont->FontSize,
                     ImVec2(geo.previewMin.x, geo.previewMin.y + previewH * 0.68f), geo.previewMax,
                     !enabled ? Col(kMuted) : (inWorld ? Col(Accent()) : Col(ImVec4(0.96f, 0.72f, 0.38f, 0.92f))),
                     status);
}

void DrawCrosshairEditor() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* labelFont = LabelFont();
    ImFont* smallFont = SmallFont();
    ImFont* titleFont = TitleFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float width = avail.x;
    const float height = avail.y;

    ImGui::SetCursorScreenPos(origin);
    if (OptionChip("##crosshair_editor_back", "< Back", false, ImVec2(Px(84.0f), Px(28.0f)))) {
        g_CrosshairEditorOpen = false;
        g_CrosshairEditor.strokeActive = false;
        g_CrosshairEditor.strokeErase = false;
        g_CrosshairEditor.strokeLastX = -1;
        g_CrosshairEditor.strokeLastY = -1;
        return;
    }
    const float headerX = origin.x + Px(96.0f);
    dl->AddText(labelFont, labelFont->FontSize, ImVec2(headerX, origin.y), Col(Accent(), 0.90f),
                "PVP  /  CUSTOM CROSSHAIR");
    dl->AddText(titleFont, titleFont->FontSize, ImVec2(headerX, origin.y + Px(16.0f)), Col(kSilver),
                "Crosshair Editor");
    dl->AddText(smallFont, smallFont->FontSize, ImVec2(headerX, origin.y + Px(44.0f)), Col(kMuted),
                "Left click paints, right click erases, middle click picks a colour. Changes save automatically.");

    const float workspaceTop = origin.y + Px(68.0f);
    const float workspaceH = std::max(Px(200.0f), origin.y + height - workspaceTop - Px(2.0f));
    const float gap = Px(16.0f);
    const float panelW = std::clamp(width * 0.38f, Px(250.0f), Px(330.0f));
    const float canvasAreaW = std::max(Px(120.0f), width - panelW - gap);
    const float sideLimit = std::min(canvasAreaW, workspaceH);
    const float minCell = std::max(8.0f, std::floor(Px(10.0f)));
    const float maxCell = std::max(minCell, std::floor(Px(32.0f)));
    const float cell = std::clamp(std::floor(sideLimit / static_cast<float>(sdk::kCrosshairGridSize)), minCell, maxCell);
    const float side = cell * static_cast<float>(sdk::kCrosshairGridSize);
    const ImVec2 canvasMin(origin.x + (canvasAreaW - side) * 0.5f, workspaceTop + (workspaceH - side) * 0.5f);
    const ImVec2 canvasMax(canvasMin.x + side, canvasMin.y + side);
    const ImVec2 panelMin(origin.x + width - panelW, workspaceTop);
    const ImVec2 panelMax(origin.x + width, workspaceTop + workspaceH);

    // ---- Pixel canvas ------------------------------------------------------
    sdk::CrosshairGrid grid = sdk::GetCrosshairGrid();

    dl->AddRectFilled(canvasMin, canvasMax, Col(kCardInner, 0.96f), Px(4.0f));
    for (int y = 0; y < sdk::kCrosshairGridSize; ++y) {
        for (int x = 0; x < sdk::kCrosshairGridSize; ++x) {
            const ImU32 check = ((x + y) & 1) == 0 ? IM_COL32(42, 47, 58, 255) : IM_COL32(30, 34, 42, 255);
            const float x0 = canvasMin.x + static_cast<float>(x) * cell;
            const float y0 = canvasMin.y + static_cast<float>(y) * cell;
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + cell, y0 + cell), check);
        }
    }

    ImGui::SetCursorScreenPos(canvasMin);
    ImGui::InvisibleButton("##crosshair_canvas", ImVec2(side, side),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool canvasItemHovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int hoverX = -1;
    int hoverY = -1;
    if (mouse.x >= canvasMin.x && mouse.x < canvasMax.x && mouse.y >= canvasMin.y && mouse.y < canvasMax.y) {
        hoverX = std::clamp(static_cast<int>((mouse.x - canvasMin.x) / cell), 0, sdk::kCrosshairGridSize - 1);
        hoverY = std::clamp(static_cast<int>((mouse.y - canvasMin.y) / cell), 0, sdk::kCrosshairGridSize - 1);
    }
    const bool canvasHovered = canvasItemHovered && hoverX >= 0 && hoverY >= 0;
    if (canvasHovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    const bool leftDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool rightDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
    auto pickColor = [&](int x, int y) {
        if (x < 0 || x >= sdk::kCrosshairGridSize || y < 0 || y >= sdk::kCrosshairGridSize) {
            return;
        }
        UnpackCrosshairColor(grid[static_cast<std::size_t>(y * sdk::kCrosshairGridSize + x)],
                             g_CrosshairEditor.brushColor);
    };

    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
        pickColor(hoverX, hoverY);
    }
    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && g_CrosshairEditor.eyedropper) {
        pickColor(hoverX, hoverY);
        g_CrosshairEditor.eyedropper = false;
    }

    bool gridChanged = false;
    auto paintCell = [&](int x, int y, bool erase) {
        if (x < 0 || x >= sdk::kCrosshairGridSize || y < 0 || y >= sdk::kCrosshairGridSize) {
            return;
        }
        const std::uint32_t color = erase ? 0u : PackCrosshairBrush(g_CrosshairEditor.brushColor);
        auto put = [&](int px, int py) {
            if (px < 0 || px >= sdk::kCrosshairGridSize || py < 0 || py >= sdk::kCrosshairGridSize) {
                return;
            }
            grid[static_cast<std::size_t>(py * sdk::kCrosshairGridSize + px)] =
                (color & 0xFFu) == 0u ? 0u : color;
        };
        const bool mx = g_CrosshairEditor.mirrorX || g_CrosshairEditor.radialFour;
        const bool my = g_CrosshairEditor.mirrorY || g_CrosshairEditor.radialFour;
        put(x, y);
        if (mx) {
            put(sdk::kCrosshairGridSize - 1 - x, y);
        }
        if (my) {
            put(x, sdk::kCrosshairGridSize - 1 - y);
        }
        if (mx && my) {
            put(sdk::kCrosshairGridSize - 1 - x, sdk::kCrosshairGridSize - 1 - y);
        }
        gridChanged = true;
    };
    auto paintLine = [&](int x0, int y0, int x1, int y1, bool erase) {
        int dx = std::abs(x1 - x0);
        int sx = x0 < x1 ? 1 : -1;
        int dy = -std::abs(y1 - y0);
        int sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        int steps = 0;
        while (steps++ < 64) {
            paintCell(x0, y0, erase);
            if (x0 == x1 && y0 == y1) {
                break;
            }
            const int e2 = 2 * err;
            if (e2 >= dy) {
                err += dy;
                x0 += sx;
            }
            if (e2 <= dx) {
                err += dx;
                y0 += sy;
            }
        }
    };

    const bool leftPaint = canvasHovered && !g_CrosshairEditor.eyedropper && leftDown;
    const bool rightErase = canvasHovered && rightDown;
    if (!leftPaint && !rightErase) {
        g_CrosshairEditor.strokeActive = false;
        g_CrosshairEditor.strokeLastX = -1;
        g_CrosshairEditor.strokeLastY = -1;
    } else {
        const bool erase = rightErase;
        if (g_CrosshairEditor.strokeActive && g_CrosshairEditor.strokeErase == erase &&
            g_CrosshairEditor.strokeLastX >= 0 && g_CrosshairEditor.strokeLastY >= 0) {
            paintLine(g_CrosshairEditor.strokeLastX, g_CrosshairEditor.strokeLastY, hoverX, hoverY, erase);
        } else {
            g_CrosshairEditor.strokeActive = true;
            g_CrosshairEditor.strokeErase = erase;
            paintCell(hoverX, hoverY, erase);
        }
        g_CrosshairEditor.strokeLastX = hoverX;
        g_CrosshairEditor.strokeLastY = hoverY;
    }
    if (gridChanged) {
        sdk::SetCrosshairGrid(grid);
    }

    // Painted pixels.
    for (int y = 0; y < sdk::kCrosshairGridSize; ++y) {
        for (int x = 0; x < sdk::kCrosshairGridSize; ++x) {
            const std::uint32_t pixel = grid[static_cast<std::size_t>(y * sdk::kCrosshairGridSize + x)];
            const std::uint32_t alpha = pixel & 0xFFu;
            if (alpha == 0u) {
                continue;
            }
            const int r = static_cast<int>((pixel >> 24) & 0xFFu);
            const int g = static_cast<int>((pixel >> 16) & 0xFFu);
            const int b = static_cast<int>((pixel >> 8) & 0xFFu);
            const float x0 = canvasMin.x + static_cast<float>(x) * cell;
            const float y0 = canvasMin.y + static_cast<float>(y) * cell;
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + cell, y0 + cell),
                              IM_COL32(r, g, b, static_cast<int>(alpha)));
        }
    }

    // Grid lines and faint center-axis guides on row / column 7.
    for (int i = 1; i < sdk::kCrosshairGridSize; ++i) {
        const float gx = canvasMin.x + static_cast<float>(i) * cell;
        const float gy = canvasMin.y + static_cast<float>(i) * cell;
        dl->AddLine(ImVec2(gx, canvasMin.y), ImVec2(gx, canvasMax.y), IM_COL32(0, 0, 0, 86), Px(1.0f));
        dl->AddLine(ImVec2(canvasMin.x, gy), ImVec2(canvasMax.x, gy), IM_COL32(0, 0, 0, 86), Px(1.0f));
    }
    const float centerX = canvasMin.x + (static_cast<float>(sdk::kCrosshairGridCenter) + 0.5f) * cell;
    const float centerY = canvasMin.y + (static_cast<float>(sdk::kCrosshairGridCenter) + 0.5f) * cell;
    const ImU32 guideColor = Col(Accent(), 0.34f);
    dl->AddLine(ImVec2(centerX, canvasMin.y), ImVec2(centerX, canvasMax.y), guideColor, Px(1.0f));
    dl->AddLine(ImVec2(canvasMin.x, centerY), ImVec2(canvasMax.x, centerY), guideColor, Px(1.0f));

    if (canvasHovered) {
        const float hx = canvasMin.x + static_cast<float>(hoverX) * cell;
        const float hy = canvasMin.y + static_cast<float>(hoverY) * cell;
        dl->AddRect(ImVec2(hx, hy), ImVec2(hx + cell, hy + cell), Col(Accent(), 0.95f), 0.0f, 0, Px(2.0f));
    }
    dl->AddRect(canvasMin, canvasMax, Col(Accent(), 0.42f), Px(4.0f), 0, Px(1.5f));

    // ---- Right settings panel ---------------------------------------------
    dl->AddRectFilled(panelMin, panelMax, Col(kCardInner, 0.88f), Px(16.0f));
    dl->AddRect(panelMin, panelMax, Col(kBorder, 0.72f), Px(16.0f), 0, Px(1.0f));

    const float px = panelMin.x + Px(14.0f);
    const float innerW = panelW - Px(28.0f);
    const float chipGap = Px(6.0f);
    const float chipH = Px(26.0f);
    float y = panelMin.y + Px(12.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(px, y), Col(Accent(), 0.94f), "BRUSH & SETTINGS");
    y += Px(20.0f);

    char hex[16] = {};
    std::snprintf(hex, sizeof(hex), "#%02X%02X%02X",
                  static_cast<int>(std::lround(std::clamp(g_CrosshairEditor.brushColor[0], 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(g_CrosshairEditor.brushColor[1], 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(g_CrosshairEditor.brushColor[2], 0.0f, 1.0f) * 255.0f)));
    DrawSettingLabel(dl, ImVec2(px, y), innerW, "Brush colour", hex);
    y += Px(16.0f);
    float pickerColor[4] = { g_CrosshairEditor.brushColor[0], g_CrosshairEditor.brushColor[1],
                             g_CrosshairEditor.brushColor[2], g_CrosshairEditor.brushColor[3] };
    ImGui::SetCursorScreenPos(ImVec2(px, y));
    ImGui::SetNextItemWidth(innerW);
    if (ImGui::ColorEdit4("##crosshair_brush_color", pickerColor,
                          ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
        for (int i = 0; i < 4; ++i) {
            g_CrosshairEditor.brushColor[i] = std::clamp(pickerColor[i], 0.0f, 1.0f);
        }
    }
    y += Px(34.0f);

    struct Swatch {
        const char* name;
        const char* hex;
        std::uint32_t rgba;
    };
    const Swatch swatches[] = {
        { "Crimson", "#EF4444", (0xEFu << 24) | (0x44u << 16) | (0x44u << 8) | 0xFFu },
        { "White", "#FFFFFF", (0xFFu << 24) | (0xFFu << 16) | (0xFFu << 8) | 0xFFu },
        { "Black", "#09090B", (0x09u << 24) | (0x09u << 16) | (0x0Bu << 8) | 0xFFu },
        { "Cyan", "#38BDF8", (0x38u << 24) | (0xBDu << 16) | (0xF8u << 8) | 0xFFu },
        { "Emerald", "#10B981", (0x10u << 24) | (0xB9u << 16) | (0x81u << 8) | 0xFFu },
    };
    const int swatchCount = static_cast<int>(sizeof(swatches) / sizeof(swatches[0]));
    const float swatchW = (innerW - chipGap * static_cast<float>(swatchCount - 1)) / static_cast<float>(swatchCount);
    const float swatchH = Px(22.0f);
    const std::uint32_t currentBrush = PackCrosshairBrush(g_CrosshairEditor.brushColor);
    for (int i = 0; i < swatchCount; ++i) {
        const ImVec2 sp(px + static_cast<float>(i) * (swatchW + chipGap), y);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(sp);
        const bool swatchClicked = ImGui::InvisibleButton("##swatch", ImVec2(swatchW, swatchH));
        const bool swatchHovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const int sr = static_cast<int>((swatches[i].rgba >> 24) & 0xFFu);
        const int sg = static_cast<int>((swatches[i].rgba >> 16) & 0xFFu);
        const int sb = static_cast<int>((swatches[i].rgba >> 8) & 0xFFu);
        const bool selected = currentBrush == swatches[i].rgba;
        dl->AddRectFilled(sp, Add(sp, ImVec2(swatchW, swatchH)), IM_COL32(sr, sg, sb, 255), Px(7.0f));
        dl->AddRect(sp, Add(sp, ImVec2(swatchW, swatchH)),
                    selected ? Col(Accent(), 0.98f) : Col(kBorder, swatchHovered ? 1.0f : 0.80f), Px(7.0f), 0,
                    Px(selected ? 2.0f : 1.0f));
        if (swatchHovered) {
            ImGui::SetTooltip("%s  %s", swatches[i].name, swatches[i].hex);
        }
        if (swatchClicked) {
            UnpackCrosshairColor(swatches[i].rgba, g_CrosshairEditor.brushColor);
            if ((swatches[i].rgba & 0xFFu) == 0u) {
                g_CrosshairEditor.brushColor[3] = 1.0f;
            }
        }
        ImFont* tiny = TinyFont();
        const ImVec2 labelTs = tiny->CalcTextSizeA(tiny->FontSize, FLT_MAX, 0.0f, swatches[i].name);
        dl->AddText(tiny, tiny->FontSize,
                    ImVec2(sp.x + (swatchW - labelTs.x) * 0.5f, sp.y + swatchH + Px(2.0f)), Col(kMuted),
                    swatches[i].name);
    }
    y += Px(38.0f);

    const float halfW = (innerW - chipGap) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(px, y));
    if (OptionChip("##crosshair_tool_brush", "Brush", !g_CrosshairEditor.eyedropper, ImVec2(halfW, chipH))) {
        g_CrosshairEditor.eyedropper = false;
    }
    ImGui::SetCursorScreenPos(ImVec2(px + halfW + chipGap, y));
    if (OptionChip("##crosshair_tool_pick", "Eyedropper", g_CrosshairEditor.eyedropper, ImVec2(halfW, chipH))) {
        g_CrosshairEditor.eyedropper = true;
    }
    y += Px(30.0f);

    const float thirdW = (innerW - chipGap * 2.0f) / 3.0f;
    ImGui::SetCursorScreenPos(ImVec2(px, y));
    if (OptionChip("##crosshair_mirror_x", "Mirror X", g_CrosshairEditor.mirrorX, ImVec2(thirdW, chipH))) {
        g_CrosshairEditor.mirrorX = !g_CrosshairEditor.mirrorX;
    }
    ImGui::SetCursorScreenPos(ImVec2(px + thirdW + chipGap, y));
    if (OptionChip("##crosshair_mirror_y", "Mirror Y", g_CrosshairEditor.mirrorY, ImVec2(thirdW, chipH))) {
        g_CrosshairEditor.mirrorY = !g_CrosshairEditor.mirrorY;
    }
    ImGui::SetCursorScreenPos(ImVec2(px + (thirdW + chipGap) * 2.0f, y));
    if (OptionChip("##crosshair_radial_four", "4-Way", g_CrosshairEditor.radialFour, ImVec2(thirdW, chipH))) {
        g_CrosshairEditor.radialFour = !g_CrosshairEditor.radialFour;
    }
    y += Px(30.0f);

    float pixelSize = sdk::GetCrosshairPixelSize();
    char sizeValue[16] = {};
    std::snprintf(sizeValue, sizeof(sizeValue), "%.1fx", static_cast<double>(pixelSize));
    DrawSettingLabel(dl, ImVec2(px, y), innerW, "Pixel size", sizeValue);
    y += Px(15.0f);
    if (PillSliderFloat("##crosshair_editor_size", ImVec2(px, y), innerW, &pixelSize, sdk::kCrosshairMinPixelSize,
                        sdk::kCrosshairMaxPixelSize)) {
        sdk::SetCrosshairPixelSize(pixelSize);
    }
    y += Px(30.0f);

    DrawCrosshairToggleRow(dl, px, y, innerW, "##crosshair_editor_hide", "Hide Vanilla Crosshair",
                           sdk::IsCrosshairHideVanillaEnabled(), &g_CrosshairHideVanillaAnim,
                           &sdk::SetCrosshairHideVanillaEnabled);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, px, y, innerW, "##crosshair_editor_third", "Show in Third Person",
                           sdk::IsCrosshairShowInThirdPerson(), &g_CrosshairThirdPersonAnim,
                           &sdk::SetCrosshairShowInThirdPerson);
    y += Px(32.0f);
    DrawCrosshairToggleRow(dl, px, y, innerW, "##crosshair_editor_attack", "Dynamic Attack Scale",
                           sdk::IsCrosshairDynamicAttackScaleEnabled(), &g_CrosshairAttackScaleAnim,
                           &sdk::SetCrosshairDynamicAttackScaleEnabled);
    y += Px(32.0f);

    ImGui::SetCursorScreenPos(ImVec2(px, y));
    if (OptionChip("##crosshair_clear_grid", "Clear Grid", false, ImVec2(innerW, chipH))) {
        sdk::ClearCrosshairGrid();
    }
    y += Px(30.0f);

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(px, y), Col(kMuted), "PRESETS");
    y += Px(16.0f);
    const int presetCount = sdk::GetCrosshairPresetCount();
    const float presetStep = chipH + Px(5.0f);
    for (int i = 0; i < presetCount; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(px, y + static_cast<float>(i) * presetStep));
        char presetId[32] = {};
        std::snprintf(presetId, sizeof(presetId), "##crosshair_preset_%d", i);
        if (OptionChip(presetId, sdk::GetCrosshairPresetName(i), false, ImVec2(innerW, chipH))) {
            sdk::ApplyCrosshairPreset(i);
        }
    }
    y += static_cast<float>(presetCount) * presetStep;

    dl->AddText(labelFont, labelFont->FontSize, ImVec2(px, y), Col(kMuted), "LIVE 1:1 PREVIEW");
    y += Px(15.0f);
    const float previewH = Px(62.0f);
    const ImVec2 previewMin(px, y);
    const ImVec2 previewMax(px + innerW, y + previewH);
    const float previewMidX = (previewMin.x + previewMax.x) * 0.5f;
    dl->AddRectFilled(previewMin, ImVec2(previewMidX, previewMax.y), IM_COL32(11, 13, 18, 255), Px(10.0f),
                      ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(previewMidX, previewMin.y), previewMax, IM_COL32(228, 232, 239, 255), Px(10.0f),
                      ImDrawFlags_RoundCornersRight);
    dl->AddRect(previewMin, previewMax, Col(kBorder, 0.85f), Px(10.0f), 0, Px(1.0f));
    const float previewCell = std::clamp(std::round(sdk::GetCrosshairPixelSize()),
                                         sdk::kCrosshairMinPixelSize, sdk::kCrosshairMaxPixelSize);
    const sdk::CrosshairGrid previewGrid = sdk::GetCrosshairGrid();
    DrawCrosshairGridAt(dl, previewGrid, previewMidX, (previewMin.y + previewMax.y) * 0.5f, previewCell);
}

void DrawCustomCrosshair(bool menuOpen) {
    static float attackAnim = 0.0f;
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    const bool canRender = sdk::ShouldRenderCustomCrosshair(menuOpen);
    const bool dynamic = sdk::IsCrosshairDynamicAttackScaleEnabled();
    const bool attacking = canRender && dynamic && input::IsGameplayInputActive() && input::RawKeyDown(VK_LBUTTON);
    const float target = attacking ? 1.0f : 0.0f;
    attackAnim += (target - attackAnim) * std::min(1.0f, dt * 16.0f);
    if (!canRender) {
        return;
    }
    const float baseCell = std::max(1.0f, std::round(sdk::GetCrosshairPixelSize()));
    const float scaleMul = dynamic ? 1.0f + 0.35f * std::clamp(attackAnim, 0.0f, 1.0f) : 1.0f;
    const float cell = std::max(1.0f, std::round(baseCell * scaleMul));
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const sdk::CrosshairGrid grid = sdk::GetCrosshairGrid();
    DrawCrosshairGridAt(ImGui::GetBackgroundDrawList(), grid, display.x * 0.5f, display.y * 0.5f, cell);
}

void DrawArmourHudSettings(const CardGeometry& geo, ArmourHudOptions& o) {
    if (!geo.settingsOpen) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float sx = geo.settingsMin.x + Px(12.0f);
    const float width = geo.settingsMax.x - geo.settingsMin.x - Px(24.0f);
    const float top = geo.settingsMin.y;
    auto py = [&](float logical) { return top + Px(logical); };
    float y = 12.0f;

    dl->AddText(LabelFont(), LabelFont()->FontSize, ImVec2(sx, py(y)), Col(Accent(), 0.94f), "ARMOUR HUD STYLE");
    y += 22.0f;

    auto label = [&](const char* text, const char* value = nullptr) {
        DrawSettingLabel(dl, ImVec2(sx, py(y)), width, text, value);
        y += 17.0f;
    };

    auto chipGrid = [&](const char* id, const char* const* labels, const int* values, int count, int selectedValue,
                        int cols, int* outValue) -> bool {
        const int rows = (count + cols - 1) / cols;
        const float gap = Px(4.0f);
        const float chipH = Px(26.0f);
        const float chipW = (width - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        bool changed = false;
        for (int i = 0; i < count; ++i) {
            const int row = i / cols;
            const int col = i % cols;
            ImGui::SetCursorScreenPos(
                ImVec2(sx + static_cast<float>(col) * (chipW + gap), py(y) + static_cast<float>(row) * (chipH + gap)));
            if (OptionChip(id, labels[i], selectedValue == values[i], ImVec2(chipW, chipH))) {
                if (outValue != nullptr) {
                    *outValue = values[i];
                }
                changed = true;
            }
        }
        y += static_cast<float>(rows) * 26.0f + static_cast<float>(rows - 1) * 4.0f + 9.0f;
        return changed;
    };

    // Position
    label("Position");
    const char* posLabels[4] = { "Hotbar", "Hotbar+Sides", "Sides", "Custom" };
    const int posValues[4] = { 0, 1, 2, 3 };
    if (chipGrid("##armor_position", posLabels, posValues, 4, o.position, 2, &o.position)) {
        g_ArmourPositionUserMoved = false;
    }

    // Layout
    label("Layout");
    const char* layoutLabels[4] = { "Horiz", "Vert", "Horiz BG", "Vert BG" };
    const int layoutValues[4] = { 3, 1, 2, 0 };
    chipGrid("##armor_layout", layoutLabels, layoutValues, 4, o.layout, 2, &o.layout);

    // Durability readout
    label("Durability");
    const char* durLabels[5] = { "Percent", "Bar", "Left", "Right", "Off" };
    const int durValues[5] = { 0, 1, 2, 3, 4 };
    chipGrid("##armor_durability", durLabels, durValues, 5, o.durability, 3, &o.durability);

    // Number color
    label("Numbers");
    const char* numLabels[2] = { "Colored", "White" };
    const int numValues[2] = { 1, 0 };
    int numChoice = o.numberColored ? 1 : 0;
    if (chipGrid("##armor_numbers", numLabels, numValues, 2, numChoice, 2, &numChoice)) {
        o.numberColored = numChoice != 0;
    }

    // Warning style
    label("Warning");
    const char* warnLabels[4] = { "Icon", "Card", "Both", "Off" };
    const int warnValues[4] = { 0, 1, 2, 3 };
    chipGrid("##armor_warning", warnLabels, warnValues, 4, o.warning, 4, &o.warning);

    // Display toggles
    label("Display");
    {
        const float gap = Px(4.0f);
        const float chipH = Px(26.0f);
        const float chipW = (width - gap * 2.0f) / 3.0f;
        const char* labs[3] = { "Empty", "Offhand", "Animate" };
        bool* vals[3] = { &o.showEmpty, &o.showOffhand, &o.animations };
        for (int i = 0; i < 3; ++i) {
            ImGui::SetCursorScreenPos(ImVec2(sx + static_cast<float>(i) * (chipW + gap), py(y)));
            if (OptionChip("##armor_display", labs[i], *vals[i], ImVec2(chipW, chipH))) {
                *vals[i] = !*vals[i];
            }
        }
        y += 26.0f + 9.0f;
    }

    // Sliders
    {
        char val[32] = {};
        int scalePct = std::clamp(static_cast<int>(std::lround(o.scale * 100.0f)), 40, 200);
        std::snprintf(val, sizeof(val), "%d%%", scalePct);
        label("Scale", val);
        if (PillSliderInt("##armor_scale", ImVec2(sx, py(y)), width, &scalePct, 40, 200, 5)) {
            o.scale = static_cast<float>(scalePct) / 100.0f;
        }
        y += 24.0f + 6.0f;

        std::snprintf(val, sizeof(val), "%d%%",
                      static_cast<int>(std::lround(std::clamp(o.backgroundOpacity, 0.0f, 1.0f) * 100.0f)));
        label("Background opacity", val);
        PillSliderFloat("##armor_bg_opacity", ImVec2(sx, py(y)), width, &o.backgroundOpacity, 0.0f, 1.0f);
        y += 24.0f + 6.0f;

        std::snprintf(val, sizeof(val), "%d px", o.offsetX);
        label("Position X", val);
        PillSliderInt("##armor_offset_x", ImVec2(sx, py(y)), width, &o.offsetX, -400, 400, 1);
        y += 24.0f + 6.0f;

        std::snprintf(val, sizeof(val), "%d px", o.offsetY);
        label("Position Y", val);
        PillSliderInt("##armor_offset_y", ImVec2(sx, py(y)), width, &o.offsetY, -150, 150, 1);
        y += 24.0f;
    }
    (void)y;
}

void DrawPerformanceTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* title = TitleFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;
    const bool inWorld = input::IsInWorld();

    DrawEyebrowAndHeading(origin, "PERFORMANCE  /  VISUALS", "Visuals & Validation",
                          "Test the controls, then try the Motion Blur temporal pass in a world.");

    const float gap = Px(12.0f);
    const float cardW = (width - gap) * 0.5f;
    const float cardsY = y + Px(92.0f);
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.84f, 0.88f, 0.94f, 0.42f);

    // ---- Test Toggle card ---------------------------------------------------
    const char* testKey = "test_toggle";
    const ImVec2 toggleMin(x, cardsY);
    const ImVec2 toggleSize(cardW, CardHeightForSettings(testKey, kInfoPanelH));
    CardGeometry toggleGeo = DrawModuleCardShell(dl, toggleMin, toggleSize, testKey, "Test Toggle",
                                                 "Confirm clicks register.", kInfoPanelH);
    if (toggleGeo.settingsOpen) {
        DrawInfoSettingsContent(toggleGeo, "Input validation toggle. No extra settings.");
    }
    const char* toggleState = g_TestToggle ? "Active" : "Disabled";
    DrawCenteredText(dl, title, title->FontSize, toggleGeo.previewMin, toggleGeo.previewMax,
                     g_TestToggle ? Col(Accent()) : Col(kMuted), toggleState);
    DrawCardToggleRow(toggleMin, toggleSize, "##test_toggle", &g_TestToggle, &g_ToggleAnim, toggleState,
                      g_TestToggle ? Accent() : kMuted);

    // ---- Glass Opacity card -------------------------------------------------
    const char* glassKey = "glass_opacity";
    const ImVec2 opacityMin(x + cardW + gap, cardsY);
    const ImVec2 opacitySize(cardW, CardHeightForSettings(glassKey, kGlassPanelH));
    CardGeometry opacityGeo = DrawModuleCardShell(dl, opacityMin, opacitySize, glassKey, "Glass Opacity",
                                                  "Smoked-glass tint in real time.", kGlassPanelH);

    char percent[16] = {};
    std::snprintf(percent, sizeof(percent), "%d%%", static_cast<int>(g_GlassOpacity * 100.0f + 0.5f));
    DrawCenteredText(dl, title, title->FontSize, opacityGeo.previewMin, opacityGeo.previewMax, Col(kSilver), percent);
    if (opacityGeo.settingsOpen) {
        const float sx = opacityGeo.settingsMin.x + Px(12.0f);
        const float sw = opacityGeo.settingsMax.x - opacityGeo.settingsMin.x - Px(24.0f);
        ImFont* font = LabelFont();
        const float fs = font->FontSize;
        dl->AddText(font, fs, ImVec2(sx, opacityGeo.settingsMin.y + Px(12.0f)), Col(kMuted), "Glass opacity");
        const ImVec2 vs = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, percent);
        dl->AddText(font, fs,
                    ImVec2(sx + sw - vs.x, opacityGeo.settingsMin.y + Px(12.0f)), Col(Accent(), 0.96f), percent);
        PillSliderFloat("##glass_opacity_slider", ImVec2(sx, opacityGeo.settingsMin.y + Px(34.0f)), sw,
                        &g_GlassOpacity, 0.25f, 0.80f);
    }
    DrawCardBottomNote(opacityMin, opacitySize, "Smoked Obsidian", "Gear to adjust");

    const float row1Bottom = std::max(toggleMin.y + toggleSize.y, opacityMin.y + opacitySize.y);
    const float row2Y = row1Bottom + Px(12.0f);

    // ---- Motion Blur card ---------------------------------------------------
    // Pure DX12 temporal frame accumulation; the pass runs before the UI draws
    // so the ClickGUI and HUD widgets stay razor-sharp on top of the blur.
    const char* blurKey = "motion_blur";
    const ImVec2 blurMin(x, row2Y);
    const ImVec2 blurSize(cardW, CardHeightForSettings(blurKey, kMotionBlurPanelH));
    CardGeometry blurGeo = DrawModuleCardShell(dl, blurMin, blurSize, blurKey, "Motion Blur",
                                               "Temporal frame blending · UI stays sharp", kMotionBlurPanelH);
    if (blurGeo.settingsOpen) {
        DrawMotionBlurSettings(blurGeo);
    }
    {
        const bool blurOn = render::IsMotionBlurEnabled();
        const int strength = render::GetMotionBlurStrength();
        const bool onlyWorld = render::IsMotionBlurOnlyWhilePlaying();
        const bool bypassedForMenu = onlyWorld && !inWorld;
        char blurText[64] = {};
        if (!blurOn || strength <= 0) {
            std::snprintf(blurText, sizeof(blurText), "Disabled");
        } else if (bypassedForMenu) {
            std::snprintf(blurText, sizeof(blurText), "World only");
        } else {
            std::snprintf(blurText, sizeof(blurText), "Active %d%%", strength);
        }
        DrawCenteredText(dl, title, title->FontSize, blurGeo.previewMin, blurGeo.previewMax,
                         blurOn && !bypassedForMenu && strength > 0
                             ? Col(Accent())
                             : Col(blurOn ? ImVec4(0.96f, 0.72f, 0.38f, 0.92f) : kMuted),
                         blurText);
        const char* status = (!blurOn || strength <= 0) ? "Disabled" : (bypassedForMenu ? "World only" : "Active");
        const ImVec4 statusColor =
            (!blurOn || strength <= 0) ? disabledColor : (bypassedForMenu ? worldOnlyColor : Accent());
        DrawApiCardToggleRow(blurMin, blurSize, "##motion_blur_toggle", &render::IsMotionBlurEnabled,
                             &render::SetMotionBlurEnabled, &g_MotionBlurAnim, status, statusColor);
    }

    // ---- FPS Boost card -------------------------------------------------------
    {
        const char* fpsBoostKey = "fps_boost_enabled";
        const ImVec2 fpsBoostMin(blurMin.x + cardW + gap, blurMin.y);
        const ImVec2 fpsBoostSize((width - cardW - gap) * 0.5f - gap, CardHeightForSettings(fpsBoostKey, kInfoPanelH));
        CardGeometry fpsBoostGeo = DrawModuleCardShell(dl, fpsBoostMin, fpsBoostSize, fpsBoostKey, "FPS Boost",
                         "Entity culling + VSync unlock + FPS limiter", kInfoPanelH);
        if (fpsBoostGeo.settingsOpen) {
            DrawFpsBoostWidget(dl, fpsBoostMin, fpsBoostSize, fpsBoostKey, kInfoPanelH);
        }
    }

    const float bottom = std::max(row1Bottom, blurMin.y + blurSize.y);
    ImGui::SetCursorScreenPos(ImVec2(x, bottom + Px(10.0f)));
    ImGui::Dummy(ImVec2(width, Px(2.0f)));
}

void DrawHudTab() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* valueFont = ValueMidFont();
    const float previewValueFont = valueFont->FontSize;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float x = origin.x;
    const float y = origin.y;
    const bool inWorld = input::IsInWorld();

    DrawEyebrowAndHeading(origin, "HUD  /  ON-SCREEN DISPLAY", "HUD Modules",
                          "Only active in a world or server. Use the gear on any card for its settings.");

    const float gap = Px(12.0f);
    const float cardW = (width - gap) * 0.5f;
    const float rowGap = Px(12.0f);
    const float cardsY = y + Px(92.0f);
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.84f, 0.88f, 0.94f, 0.42f);

    // ---- Row 1: Keystrokes / CPS -------------------------------------------
    const char* keysKey = "keystrokes";
    const ImVec2 keysMin(x, cardsY);
    const ImVec2 keysSize(cardW, CardHeightForSettings(keysKey, kScalePanelH));
    CardGeometry keysGeo = DrawModuleCardShell(dl, keysMin, keysSize, keysKey, "Keystrokes", "WASD / Shift / Space",
                                               kScalePanelH);
    if (keysGeo.settingsOpen) {
        DrawHudScaleSettings(keysGeo, "Scale and background opacity for the keystrokes HUD widget.",
                             &g_KeystrokesScale, &g_KeystrokesBgOpacity, "##keystrokes_scale", "##keystrokes_bg");
    }
    DrawKeystrokesPreview(dl, keysGeo.previewMin, keysGeo.previewMax);
    {
        const char* status = !g_KeystrokesEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_KeystrokesEnabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawCardToggleRow(keysMin, keysSize, "##keystrokes_toggle", &g_KeystrokesEnabled, &g_KeystrokesAnim, status,
                          statusColor);
    }

    const char* cpsKey = "cps";
    const ImVec2 cpsMin(x + cardW + gap, cardsY);
    const ImVec2 cpsSize(cardW, CardHeightForSettings(cpsKey, kScalePanelH));
    CardGeometry cpsGeo =
        DrawModuleCardShell(dl, cpsMin, cpsSize, cpsKey, "CPS", "Clicks per second", kScalePanelH);
    if (cpsGeo.settingsOpen) {
        DrawHudScaleSettings(cpsGeo, "Scale and background opacity for the CPS HUD widget.", &g_CpsScale,
                             &g_CpsBgOpacity, "##cps_scale", "##cps_bg");
    }
    {
        char cpsText[48] = {};
        std::snprintf(cpsText, sizeof(cpsText), "CPS: %d", g_CpsTotal);
        DrawCenteredText(dl, valueFont, previewValueFont, cpsGeo.previewMin, cpsGeo.previewMax,
                         g_CpsTotal > 0 ? Col(Accent()) : Col(kSilver), cpsText);
        const char* status = !g_CpsEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_CpsEnabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawCardToggleRow(cpsMin, cpsSize, "##cps_toggle", &g_CpsEnabled, &g_CpsAnim, status, statusColor);
    }
    const float row1Bottom = std::max(keysMin.y + keysSize.y, cpsMin.y + cpsSize.y);
    const float row2Y = row1Bottom + rowGap;

    // ---- Row 2: FPS / Armour HUD -------------------------------------------
    const char* fpsKey = "fps";
    const ImVec2 fpsMin(x, row2Y);
    const ImVec2 fpsSize(cardW, CardHeightForSettings(fpsKey, kScalePanelH));
    CardGeometry fpsGeo =
        DrawModuleCardShell(dl, fpsMin, fpsSize, fpsKey, "FPS", "Frames per second", kScalePanelH);
    if (fpsGeo.settingsOpen) {
        DrawHudScaleSettings(fpsGeo, "Scale and background opacity for the FPS HUD widget.", &g_FpsScale,
                             &g_FpsBgOpacity, "##fps_scale", "##fps_bg");
    }
    {
        char fpsText[32] = {};
        std::snprintf(fpsText, sizeof(fpsText), "FPS: %d", g_DisplayFps);
        DrawCenteredText(dl, valueFont, previewValueFont, fpsGeo.previewMin, fpsGeo.previewMax, Col(kSilver), fpsText);
        const char* status = !g_FpsEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_FpsEnabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawCardToggleRow(fpsMin, fpsSize, "##fps_toggle", &g_FpsEnabled, &g_FpsAnim, status, statusColor);
    }

    const char* armourKey = "armour_hud";
    const ImVec2 armourMin(x + cardW + gap, row2Y);
    const ImVec2 armourSize(cardW, CardHeightForSettings(armourKey, kArmourPanelH));
    CardGeometry armourGeo = DrawModuleCardShell(dl, armourMin, armourSize, armourKey, "Armour HUD",
                                                 "Live durability / enchant state", kArmourPanelH);
    if (armourGeo.settingsOpen) {
        DrawArmourHudSettings(armourGeo, g_ArmourOptions);
    }
    DrawArmourPreview(dl, armourGeo.previewMin, armourGeo.previewMax);
    {
        const char* status = !g_ArmourEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !g_ArmourEnabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawCardToggleRow(armourMin, armourSize, "##armour_toggle", &g_ArmourEnabled, &g_ArmourAnim, status, statusColor);
    }
    const float row2Bottom = std::max(fpsMin.y + fpsSize.y, armourMin.y + armourSize.y);
    const float row3Y = row2Bottom + rowGap;

    // ---- Row 3: Coordinates / Ping -----------------------------------------
    const char* coordsKey = "coordinates";
    const ImVec2 coordsMin(x, row3Y);
    const ImVec2 coordsSize(cardW, CardHeightForSettings(coordsKey, kScalePanelH));
    CardGeometry coordsGeo = DrawModuleCardShell(dl, coordsMin, coordsSize, coordsKey, "Coordinates",
                                                 "Live XYZ position widget", kScalePanelH);
    if (coordsGeo.settingsOpen) {
        DrawHudScaleSettings(coordsGeo, "Scale and background opacity for the coordinates HUD widget.",
                             &g_CoordsScale, &g_CoordsBgOpacity, "##coords_scale", "##coords_bg");
    }
    {
        mc::CoordinatesSample sample = mc::GetCoordinatesSample();
        char coordText[64] = {};
        if (sample.valid) {
            std::snprintf(coordText, sizeof(coordText), "X %.0f  Y %.0f  Z %.0f", sample.x, sample.y, sample.z);
        } else {
            std::snprintf(coordText, sizeof(coordText), "X --  Y --  Z --");
        }
        DrawCenteredText(dl, CoordFont(), CoordFont()->FontSize, coordsGeo.previewMin, coordsGeo.previewMax,
                         sample.valid ? Col(kSilver) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.38f)), coordText);
        mc::Module* module = mc::ModuleManager::Get().Find("Coordinates");
        const bool enabled = module != nullptr && module->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawModuleCardToggleRow(coordsMin, coordsSize, "##coordinates_module", module, &g_CoordinatesAnim, status,
                                statusColor);
    }

    const char* pingKey = "ping";
    const ImVec2 pingMin(x + cardW + gap, row3Y);
    const ImVec2 pingSize(cardW, CardHeightForSettings(pingKey, kScalePanelH));
    CardGeometry pingGeo = DrawModuleCardShell(dl, pingMin, pingSize, pingKey, "Ping",
                                               "Live server latency widget", kScalePanelH);
    if (pingGeo.settingsOpen) {
        DrawHudScaleSettings(pingGeo, "Scale and background opacity for the ping HUD widget.", &g_PingScale,
                             &g_PingBgOpacity, "##ping_scale", "##ping_bg");
    }
    {
        mc::CoordinatesSample sample = mc::GetCoordinatesSample();
        char pingText[32] = {};
        if (sample.pingMs >= 0) std::snprintf(pingText, sizeof(pingText), "Ping: %d ms", sample.pingMs);
        else std::snprintf(pingText, sizeof(pingText), "Ping: -- ms");
        const ImU32 pingColor = sample.pingMs < 0 ? Col(ImVec4(0.95f, 0.96f, 0.98f, 0.38f))
                                                  : (sample.pingMs < 80 ? Col(kSilver)
                                                                        : (sample.pingMs < 160
                                                                               ? Col(ImVec4(0.98f, 0.86f, 0.42f, 1.0f))
                                                                               : Col(kDanger)));
        DrawCenteredText(dl, CoordFont(), CoordFont()->FontSize, pingGeo.previewMin, pingGeo.previewMax, pingColor,
                         pingText);
        mc::Module* module = mc::ModuleManager::Get().Find("Ping");
        const bool enabled = module != nullptr && module->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawModuleCardToggleRow(pingMin, pingSize, "##ping_module", module, &g_PingAnim, status, statusColor);
    }
    const float row3Bottom = std::max(coordsMin.y + coordsSize.y, pingMin.y + pingSize.y);

    // ---- Row 4: Better Hunger --------------------------------------------
    const char* bhKey = "better_hunger";
    mc::Module* bhModule = mc::ModuleManager::Get().Find("Better Hunger");
    {
        const ImVec2 bhMin(x, row3Bottom + rowGap);
        const ImVec2 bhSize(cardW, CardHeightForSettings(bhKey, kInfoPanelH));
        CardGeometry bhGeo = DrawModuleCardShell(dl, bhMin, bhSize, bhKey, "Better Hunger",
                                                 "AppleSkin saturation overlay", kInfoPanelH);
        if (bhGeo.settingsOpen) {
            DrawInfoSettingsContent(
                bhGeo, "Draws the golden AppleSkin saturation icons directly over the vanilla hunger bar. It "
                       "follows the game's own GUI scale automatically - no positioning needed.");
        }
        {
            char bhText[48] = {};
            const mc::BetterHungerSample& sample = mc::GetBetterHungerSample();
            const bool active = bhModule != nullptr && bhModule->IsEnabled();
            if (active && inWorld && sample.valid) {
                std::snprintf(bhText, sizeof(bhText), "Hunger %.0f  ·  Sat %.1f", sample.hunger, sample.saturation);
            } else if (active) {
                std::snprintf(bhText, sizeof(bhText), "Awaiting game data");
            } else {
                std::snprintf(bhText, sizeof(bhText), "Better Hunger");
            }
            ImFont* previewFont = PreviewTitleFont();
            DrawCenteredText(dl, previewFont, previewFont->FontSize, bhGeo.previewMin, bhGeo.previewMax,
                             (active && inWorld && sample.valid) ? Col(Accent()) : Col(kMuted), bhText);
        }
        {
            const bool enabled = bhModule != nullptr && bhModule->IsEnabled();
            const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
            const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
            DrawModuleCardToggleRow(bhMin, bhSize, "##better_hunger_module", bhModule, &g_BetterHungerAnim, status,
                                    statusColor);
        }

        // ---- Row 4 right: Combo Counter -------------------------------------
        const char* comboKey = "combo_counter";
        const ImVec2 comboMin(x + cardW + gap, row3Bottom + rowGap);
        const ImVec2 comboSize(cardW, CardHeightForSettings(comboKey, kComboCounterPanelH));
        {
            CardGeometry geo = DrawModuleCardShell(dl, comboMin, comboSize, comboKey, "Combo Counter",
                                                   "Consecutive PvP hit streak", kComboCounterPanelH);
            if (geo.settingsOpen) {
                DrawComboCounterSettings(geo);
            }
            DrawComboCounterPreview(dl, geo, inWorld);
            const bool comboEnabled = sdk::IsComboCounterEnabled();
            const char* comboStatus =
                !comboEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
            const ImVec4 comboStatusColor =
                !comboEnabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
            DrawApiCardToggleRow(comboMin, comboSize, "##combo_counter_toggle",
                                 &sdk::IsComboCounterEnabled, &sdk::SetComboCounterEnabled,
                                 &g_ComboAnim, comboStatus, comboStatusColor);
        }

        const float bottom = std::max(bhMin.y + bhSize.y, comboMin.y + comboSize.y);
        ImGui::SetCursorScreenPos(ImVec2(x, bottom + Px(10.0f)));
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
    const float cardsY = y + Px(92.0f);
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.84f, 0.88f, 0.94f, 0.42f);

    mc::Module* sprint = mc::ModuleManager::Get().Find("Toggle Sprint");
    const char* sprintKey = "toggle_sprint";
    const ImVec2 sprintMin(x, cardsY);
    const ImVec2 sprintSize(cardW, CardHeightForSettings(sprintKey, kInfoPanelH));
    {
        const ImVec2 cardMin = sprintMin;
        const ImVec2 cardSize = sprintSize;
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, sprintKey, "Toggle Sprint",
                                               "Auto sprint while moving forward", kInfoPanelH);
        if (geo.settingsOpen) {
            DrawInfoSettingsContent(geo, "Sprint stays engaged while moving forward. No extra settings.");
        }
        const char* previewText = (sprint != nullptr && sprint->IsEnabled() && inWorld)
                                      ? (mc::IsToggleSprintEngaged() ? "Sprinting" : "Ready")
                                      : "Toggle Sprint";
        ImFont* previewFont = PreviewTitleFont();
        DrawCenteredText(dl, previewFont, previewFont->FontSize, geo.previewMin, geo.previewMax,
                         (mc::IsToggleSprintEngaged() && inWorld) ? Col(Accent()) : Col(kMuted), previewText);
        const bool enabled = sprint != nullptr && sprint->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##toggle_sprint_module", sprint, &g_SprintAnim, status,
                                statusColor);
    }

    // ---- Custom Crosshair ------------------------------------------------
    // 15 x 15 RGBA pixel crosshair rendered natively at the screen center,
    // with an optional 26.71 CursorRenderer::Render suppression hook for the
    // vanilla HUD crosshair and a dedicated per-cell editor view.
    const char* crossKey = "custom_crosshair";
    const ImVec2 crossMin(x + cardW + gap, cardsY);
    const ImVec2 crossSize(cardW, CardHeightForSettings(crossKey, kCrosshairPanelH));
    {
        CardGeometry geo = DrawModuleCardShell(dl, crossMin, crossSize, crossKey, "Custom Crosshair",
                                               "15 x 15 RGBA pixel crosshair", kCrosshairPanelH);
        if (geo.settingsOpen) {
            DrawCrosshairSettings(geo);
        }
        DrawCrosshairPreview(dl, geo);
        DrawCrosshairCardFooter(crossMin, crossSize, inWorld);
    }

    const float bottom = std::max(sprintMin.y + sprintSize.y, crossMin.y + crossSize.y);

    // ---- TNT Timer (row 2) -------------------------------------------------
    // Floating fuse countdown pills above every primed TNT in the level,
    // projected through the live 3D camera from the game's runtime actor list.
    const char* tntKey = "tnt_timer";
    const ImVec2 tntMin(x, bottom + gap);
    const ImVec2 tntSize(cardW, CardHeightForSettings(tntKey, kTntTimerPanelH));
    {
        CardGeometry geo = DrawModuleCardShell(dl, tntMin, tntSize, tntKey, "TNT Timer",
                                               "Floating fuse countdown pills", kTntTimerPanelH);
        if (geo.settingsOpen) {
            DrawTntTimerSettings(geo);
        }
        DrawTntTimerPreview(dl, geo, inWorld);
        const bool tntEnabled = sdk::IsTntTimerEnabled();
        const char* tntStatus = !tntEnabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 tntStatusColor = !tntEnabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawApiCardToggleRow(tntMin, tntSize, "##tnt_timer_toggle", &sdk::IsTntTimerEnabled,
                             &sdk::SetTntTimerEnabled, &g_TntTimerAnim, tntStatus, tntStatusColor);
    }

    const float bottomAll = std::max(bottom, tntMin.y + tntSize.y);
    ImGui::SetCursorScreenPos(ImVec2(x, bottomAll + Px(10.0f)));
    ImGui::Dummy(ImVec2(width, Px(2.0f)));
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
    const float cardsY = y + Px(92.0f);
    const ImVec4 worldOnlyColor(0.96f, 0.72f, 0.38f, 0.92f);
    const ImVec4 disabledColor(0.84f, 0.88f, 0.94f, 0.42f);

    const char* zoomKey = "java_zoom";
    mc::Module* zoom = mc::ModuleManager::Get().Find("Java Zoom");
    {
        const ImVec2 cardMin(x, cardsY);
        const ImVec2 cardSize(cardW, CardHeightForSettings(zoomKey, kInfoPanelH));
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, zoomKey, "Java Zoom",
                                               "Hold C  /  Wheel 1.5x-12x", kInfoPanelH);
        if (geo.settingsOpen) {
            DrawInfoSettingsContent(geo, "Hold C to zoom; the wheel changes zoom. No extra settings.");
        }
        const char* previewText = (zoom != nullptr && zoom->IsEnabled()) ? "Hold C to zoom smoothly" : "Java Zoom";
        ImFont* previewFont = PreviewTitleFont();
        DrawCenteredText(dl, previewFont, previewFont->FontSize, geo.previewMin, geo.previewMax, Col(kMuted),
                         previewText);
        const bool enabled = zoom != nullptr && zoom->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##java_zoom_module", zoom, &g_ZoomAnim, status, statusColor);
    }
    const char* freeKey = "freelook";
    {
        const ImVec2 cardMin(x + cardW + gap, cardsY);
        const ImVec2 cardSize(cardW, CardHeightForSettings(freeKey, kInfoPanelH));
        CardGeometry geo = DrawModuleCardShell(dl, cardMin, cardSize, freeKey, "Freelook",
                                               "Hold V or Left Alt  /  360 orbit", kInfoPanelH);
        if (geo.settingsOpen) {
            DrawInfoSettingsContent(geo, "Hold V or Left Alt to orbit the camera. No extra settings.");
        }
        mc::Module* freeModule = mc::ModuleManager::Get().Find("Freelook");
        const char* previewText = (freeModule != nullptr && freeModule->IsEnabled()) ? "Camera orbit active" : "Freelook";
        ImFont* previewFont = PreviewTitleFont();
        DrawCenteredText(dl, previewFont, previewFont->FontSize, geo.previewMin, geo.previewMax, Col(kMuted),
                         previewText);
        const bool enabled = freeModule != nullptr && freeModule->IsEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawModuleCardToggleRow(cardMin, cardSize, "##freelook_module", freeModule, &g_FreelookAnim, status,
                                statusColor);
    }

    const float row1Bottom = cardsY + std::max(CardHeightForSettings(zoomKey, kInfoPanelH),
                                              CardHeightForSettings(freeKey, kInfoPanelH));
    const float row2Y = row1Bottom + Px(12.0f);

    // ---- Row 2: Block Outlines + Fullbright ---------------------------------
    // Block Outlines: customizable RGBA selection outline tinted inside the
    // 26.71 LevelRendererPlayer selection-box renderers, plus an optional
    // translucent DX12 box fill over the targeted block. Fullbright: 26.71
    // Options::GetGamma override for fully lit caves, night and underwater.
    const char* blockKey = "block_outlines";
    const ImVec2 blockMin(x, row2Y);
    const ImVec2 blockSize(cardW, CardHeightForSettings(blockKey, kBlockOutlinesPanelH));
    {
        CardGeometry geo = DrawModuleCardShell(dl, blockMin, blockSize, blockKey, "Block Outlines",
                                               "Custom RGBA selection outline + fill", kBlockOutlinesPanelH);
        if (geo.settingsOpen) {
            DrawBlockOutlinesSettings(geo);
        }
        DrawBlockOutlinesPreview(dl, geo, inWorld);
        const bool enabled = sdk::IsBlockOutlinesEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawApiCardToggleRow(blockMin, blockSize, "##block_outlines_toggle", &sdk::IsBlockOutlinesEnabled,
                             &sdk::SetBlockOutlinesEnabled, &g_BlockOutlinesAnim, status, statusColor);
    }

    const char* fullKey = "fullbright";
    const ImVec2 fullMin(x + cardW + gap, row2Y);
    const ImVec2 fullSize(cardW, CardHeightForSettings(fullKey, kFullbrightPanelH));
    {
        CardGeometry geo = DrawModuleCardShell(dl, fullMin, fullSize, fullKey, "Fullbright",
                                               "Gamma override for caves, night & underwater", kFullbrightPanelH);
        if (geo.settingsOpen) {
            DrawFullbrightSettings(geo);
        }
        DrawFullbrightPreview(dl, geo, inWorld);
        const bool enabled = sdk::IsFullbrightEnabled();
        const char* status = !enabled ? "Disabled" : (inWorld ? "Active" : "World only");
        const ImVec4 statusColor = !enabled ? disabledColor : (inWorld ? Accent() : worldOnlyColor);
        DrawApiCardToggleRow(fullMin, fullSize, "##fullbright_toggle", &sdk::IsFullbrightEnabled,
                             &sdk::SetFullbrightEnabled, &g_FullbrightAnim, status, statusColor);
    }

    const float bottom = std::max(blockMin.y + blockSize.y, fullMin.y + fullSize.y);
    ImGui::SetCursorScreenPos(ImVec2(x, bottom + Px(10.0f)));
    ImGui::Dummy(ImVec2(width, Px(2.0f)));
}

void DrawPlaceholderTab(const char* eyebrow, const char* heading, const char* subtitle) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = BodyFont();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;

    DrawEyebrowAndHeading(origin, eyebrow, heading, subtitle);

    const ImVec2 panelMin(origin.x, origin.y + Px(94.0f));
    const ImVec2 panelMax(origin.x + width, origin.y + Px(94.0f) + Px(158.0f));
    dl->AddRectFilled(panelMin, panelMax, Col(kCardInner, 0.78f), Px(16.0f));
    dl->AddRect(panelMin, panelMax, Col(kBorder, 0.85f), Px(16.0f), 0, Px(1.0f));

    const float centerX = (panelMin.x + panelMax.x) * 0.5f;
    DrawLogo(dl, ImVec2(centerX, panelMin.y + Px(42.0f)), Px(38.0f));

    const char* line1 = "Module slot reserved";
    const char* line2 = "This tab is live - modules will be added here one by one.";
    const ImVec2 size1 = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, line1);
    const ImVec2 size2 = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, line2);
    dl->AddText(body, body->FontSize, ImVec2(centerX - size1.x * 0.5f, panelMin.y + Px(86.0f)), Col(kSilver), line1);
    dl->AddText(body, body->FontSize, ImVec2(centerX - size2.x * 0.5f, panelMin.y + Px(114.0f)), Col(kMuted), line2);
}

// ---------------------------------------------------------------------------
// ClickGUI window
// ---------------------------------------------------------------------------

void DrawAccentHueControl(ImDrawList* dl, ImFont* font, const ImVec2& minPos, float totalH, float trackW) {
    const float labelSize = font->FontSize;
    const char* label = "Hue";
    const ImVec2 labelTs = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, label);
    const float gap = Px(9.0f);
    const float trackX = minPos.x + labelTs.x + gap;
    const float cy = minPos.y + totalH * 0.5f;
    dl->AddText(font, labelSize, ImVec2(minPos.x, cy - labelTs.y * 0.5f - Px(0.5f)), Col(kMuted), label);

    const float trackH = Px(10.0f);
    const ImVec2 tMin(trackX, cy - trackH * 0.5f);
    const ImVec2 tMax(trackX + trackW, cy + trackH * 0.5f);
    const float inset = Px(7.0f);

    ImGui::PushID("##accent_hue");
    ImGui::SetCursorScreenPos(ImVec2(trackX - Px(2.0f), minPos.y));
    ImGui::InvisibleButton("##hue", ImVec2(trackW + Px(4.0f), totalH));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    if (hovered || active) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (active) {
        const float mx = ImGui::GetIO().MousePos.x;
        const float t = std::clamp((mx - (trackX + inset)) / std::max(1.0f, trackW - inset * 2.0f), 0.0f, 1.0f);
        const float newHue = t * 359.999f;
        if (std::fabs(newHue - g_AccentHue) > 0.05f) {
            g_AccentHue = newHue;
            ApplyTheme();
        }
    }
    if (hovered || active) {
        ImGui::SetTooltip("Client accent hue: %d deg", static_cast<int>(std::lround(g_AccentHue)) % 360);
    }

    const float radius = trackH * 0.5f;
    const float innerL = tMin.x + radius;
    const float innerR = tMax.x - radius;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    ImGui::ColorConvertHSVtoRGB(0.0f, 0.42f, 0.98f, r, g, b);
    dl->AddCircleFilled(ImVec2(innerL, cy), radius, Col(ImVec4(r, g, b, 1.0f)), 16);
    ImGui::ColorConvertHSVtoRGB(1.0f, 0.42f, 0.98f, r, g, b);
    dl->AddCircleFilled(ImVec2(innerR, cy), radius, Col(ImVec4(r, g, b, 1.0f)), 16);
    const int segments = 64;
    for (int i = 0; i < segments; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(segments);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(segments);
        ImGui::ColorConvertHSVtoRGB(t0, 0.42f, 0.98f, r, g, b);
        const float x0 = innerL + (innerR - innerL) * t0;
        const float x1 = innerL + (innerR - innerL) * t1;
        dl->AddRectFilled(ImVec2(x0, tMin.y), ImVec2(x1 + Px(0.5f), tMax.y), Col(ImVec4(r, g, b, 1.0f)));
    }
    dl->AddRect(tMin, tMax, Col(kBorder, hovered || active ? 1.0f : 0.78f), radius, 0, Px(1.0f));

    const float t = std::clamp(g_AccentHue / 359.999f, 0.0f, 1.0f);
    const float knobX = trackX + inset + t * (trackW - inset * 2.0f);
    const float knobR = Px(7.0f) + ((hovered || active) ? Px(0.5f) : 0.0f);
    dl->AddCircleFilled(ImVec2(knobX, cy + Px(1.0f)), knobR + Px(1.0f), IM_COL32(0, 0, 0, 68), 24);
    dl->AddCircleFilled(ImVec2(knobX, cy), knobR, IM_COL32(247, 250, 253, 255), 24);
    dl->AddCircle(ImVec2(knobX, cy), knobR, Col(Accent(), 0.98f), 24, Px(2.0f));
    ImGui::PopID();
}

bool DrawClickGui() {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 winSize = Px2(kBaseWindowWidth, kBaseWindowHeight);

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
        const float tabH = Px(38.0f);
        const float tabsY = headerH + Px(4.0f);
        const bool editorOpen = g_CrosshairEditorOpen;
        const float cardY = editorOpen ? (headerH + Px(12.0f)) : (tabsY + tabH + Px(12.0f));
        const float cardX = pad;
        const float cardW = winSize.x - pad * 2.0f;
        const float cardH = winSize.y - cardY - Px(40.0f);

        // ---- Soft dark-glass body + light border -----------------------------
        // NoBackground is set on the window so every pixel here uses the exact
        // Aetherium palette and the opacity slider takes effect immediately.
        const float glassAlpha = std::clamp(g_GlassOpacity, 0.05f, 1.0f);
        const ImVec2 winMax = Add(wp, winSize);
        dl->AddRectFilled(wp, winMax, Col(ImVec4(kObsidian.x, kObsidian.y, kObsidian.z, glassAlpha)), Px(20.0f));
        dl->AddRectFilled(Add(wp, Px2(1.0f, 1.0f)), Sub(winMax, Px2(1.0f, 1.0f)), IM_COL32(255, 255, 255, 5),
                          Px(19.0f));
        dl->AddRect(wp, winMax, Col(kBorder, 1.0f), Px(20.0f), 0, Px(1.0f));
        dl->AddLine(Add(wp, Px2(20.0f, 1.0f)), Add(wp, ImVec2(winSize.x - Px(20.0f), Px(1.0f))),
                    IM_COL32(255, 255, 255, 20), Px(1.0f));

        // ---- Header ----------------------------------------------------------
        const ImVec2 titleSize = title->CalcTextSizeA(title->FontSize, FLT_MAX, 0.0f, "AETHERIUM");
        const ImVec2 clientSize = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, "CLIENT");
        const float headerLogoH = Px(34.0f);
        const float headerLogoW = headerLogoH * g_LogoAspect;
        DrawLogo(dl, ImVec2(wp.x + pad + headerLogoW * 0.5f, wp.y + headerH * 0.5f), headerLogoH);

        const float titleX = wp.x + pad + headerLogoW + Px(10.0f);
        dl->AddText(title, title->FontSize, ImVec2(titleX, wp.y + (headerH - titleSize.y) * 0.5f - Px(1.0f)),
                    Col(kSilver), "AETHERIUM");
        dl->AddText(body, body->FontSize,
                    ImVec2(titleX + titleSize.x + Px(9.0f), wp.y + (headerH - clientSize.y) * 0.5f + Px(1.5f)),
                    Col(ImVec4(0.95f, 0.96f, 0.98f, 0.48f)), "CLIENT");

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

        const float hueLabelSize = SmallFont()->FontSize;
        const ImVec2 hueLabelTs = SmallFont()->CalcTextSizeA(hueLabelSize, FLT_MAX, 0.0f, "Hue");
        const float hueTrackW = Px(124.0f);
        const float hueBlockW = hueLabelTs.x + Px(9.0f) + hueTrackW;
        const float hueX = hintX - Px(16.0f) - hueBlockW;
        const float hueY = wp.y + (headerH - Px(28.0f)) * 0.5f;

        // Invisible drag handle covering the empty part of the header.
        ImGui::SetCursorScreenPos(Add(wp, Px2(6.0f, 4.0f)));
        ImGui::InvisibleButton("##header_drag",
                               ImVec2(std::max(Px(1.0f), hueX - Px(10.0f) - (wp.x + Px(6.0f))), headerH - Px(8.0f)));
        if (ImGui::IsItemActivated()) {
            g_HeaderDrag = true;
        }

        // Always-visible accent hue slider.
        DrawAccentHueControl(dl, SmallFont(), ImVec2(hueX, hueY), Px(28.0f), hueTrackW);

        // "L  Toggle" hint pill.
        const float hintRounding = hintSize.y * 0.5f;
        dl->AddRectFilled(ImVec2(hintX, hintY), ImVec2(hintX + hintSize.x, hintY + hintSize.y),
                          Col(ImVec4(0.050f, 0.060f, 0.075f, 0.78f)), hintRounding);
        dl->AddRect(ImVec2(hintX, hintY), ImVec2(hintX + hintSize.x, hintY + hintSize.y), Col(kBorder, 0.90f),
                    hintRounding, 0, Px(1.0f));
        const float hintTextY = hintY + (hintSize.y - keySize.y) * 0.5f;
        dl->AddText(body, body->FontSize, ImVec2(hintX + Px(12.0f), hintTextY), Col(Accent()), hintKey);
        dl->AddText(body, body->FontSize, ImVec2(hintX + Px(12.0f) + keySize.x, hintTextY),
                    Col(ImVec4(0.95f, 0.96f, 0.98f, 0.72f)), hintRest);

        // Circular close button.
        ImGui::SetCursorScreenPos(ImVec2(closeX, closeY));
        const bool closeClicked = ImGui::InvisibleButton("##close", ImVec2(closeSize, closeSize));
        const bool closeHovered = ImGui::IsItemHovered();
        const bool closeHeld = ImGui::IsItemActive();
        const ImVec2 closeMin(closeX, closeY);
        const ImVec2 closeMax(closeX + closeSize, closeY + closeSize);
        const float closeRounding = closeSize * 0.5f;
        const ImU32 closeFill = (closeHovered || closeHeld)
                                    ? Col(Accent(), closeHeld ? 1.0f : 0.90f)
                                    : Col(ImVec4(0.050f, 0.060f, 0.075f, 0.78f));
        dl->AddRectFilled(closeMin, closeMax, closeFill, closeRounding);
        dl->AddRect(closeMin, closeMax,
                    (closeHovered || closeHeld) ? Col(AccentHover(), 0.80f) : Col(kBorder, 0.90f), closeRounding, 0,
                    Px(1.0f));
        const ImU32 xColor = (closeHovered || closeHeld) ? Col(OnAccent()) : Col(ImVec4(0.95f, 0.96f, 0.98f, 0.76f));
        dl->AddLine(Add(closeMin, Px2(9.5f, 9.5f)), Sub(closeMax, Px2(9.5f, 9.5f)), xColor, Px(1.6f));
        dl->AddLine(ImVec2(closeMax.x - Px(9.5f), closeMin.y + Px(9.5f)),
                    ImVec2(closeMin.x + Px(9.5f), closeMax.y - Px(9.5f)), xColor, Px(1.6f));
        if (closeClicked) {
            wantClose = true;
        }

        // Thin divider below the header.
        dl->AddLine(ImVec2(wp.x + pad, wp.y + headerH), ImVec2(wp.x + winSize.x - pad, wp.y + headerH),
                    Col(kBorder, 0.82f), Px(1.0f));

        // ---- Category pill tabs ----------------------------------------------
        if (!editorOpen) {
            const float tabsX = wp.x + pad;
            const float tabW = (winSize.x - pad * 2.0f - tabGap * 3.0f) / 4.0f;
            for (int i = 0; i < 4; ++i) {
                ImGui::SetCursorScreenPos(ImVec2(tabsX + static_cast<float>(i) * (tabW + tabGap), wp.y + tabsY));
                if (TabButton(kTabNames[i], g_ActiveTab == i, ImVec2(tabW, tabH))) {
                    g_FullbrightBinding = false;
                    g_ActiveTab = i;
                }
            }
        }

        // ---- Frosted content card --------------------------------------------
        ImGui::SetCursorScreenPos(ImVec2(wp.x + cardX, wp.y + cardY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(kCard.x, kCard.y, kCard.z, 0.70f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(kBorder.x, kBorder.y, kBorder.z, 0.90f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(16.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Px2(18.0f, 18.0f));
        if (ImGui::BeginChild("##content_card", ImVec2(cardW, cardH), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav)) {
            if (editorOpen) {
                DrawCrosshairEditor();
            } else {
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
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);

        // ---- Footer ----------------------------------------------------------
        const float footerY = wp.y + cardY + cardH + Px(9.0f);
        const ImVec4 footerCol(0.84f, 0.88f, 0.94f, 0.42f);
        ImFont* footerFont = SmallFont();
        const float footerFs = footerFont->FontSize;
        dl->AddText(footerFont, footerFs, ImVec2(wp.x + pad, footerY), Col(footerCol),
                    "Aetherium Client  |  Native DirectX 12  |  v0.1.0");
        const char* closeHint = "Press L to close";
        const ImVec2 closeHintSize = footerFont->CalcTextSizeA(footerFs, FLT_MAX, 0.0f, closeHint);
        dl->AddText(footerFont, footerFs, ImVec2(wp.x + winSize.x - pad - closeHintSize.x, footerY), Col(footerCol),
                    closeHint);
    }
    ImGui::End();
    return wantClose;
}

} // namespace

void SetUiScale(float scale) {
    scale = std::clamp(scale, 0.75f, 3.0f);
    if (std::fabs(scale - g_UiScale) > 0.001f && g_WindowPosInitialized) {
        const ImVec2 oldSize = Px2(kBaseWindowWidth, kBaseWindowHeight);
        const ImVec2 oldCenter(g_WindowPos.x + oldSize.x * 0.5f, g_WindowPos.y + oldSize.y * 0.5f);
        g_UiScale = scale;
        const ImVec2 newSize = Px2(kBaseWindowWidth, kBaseWindowHeight);
        g_WindowPos = ImVec2(oldCenter.x - newSize.x * 0.5f, oldCenter.y - newSize.y * 0.5f);
    } else {
        g_UiScale = scale;
    }
}

float GetUiScale() { return g_UiScale; }

void LoadFonts() {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;

    // Every size used by the UI is rasterized natively at the current UI scale
    // from the embedded DM Sans weights. Drawing text with its own FontSize
    // avoids resampling a large atlas down to small labels.
    auto load = [&](const unsigned char* data, int size, float logicalPx, float density = 1.0f) -> ImFont* {
        ImFont* loaded = LoadEmbeddedFont(data, size, logicalPx, density);
        if (loaded == nullptr) {
            loaded = AddScaledDefaultFont(atlas);
        }
        return loaded;
    };

    ImFont* body = load(font_data::kDmSansRegular, font_data::kDmSansRegularSize, 16.0f);
    ImFont* smallFont = load(font_data::kDmSansRegular, font_data::kDmSansRegularSize, 13.5f);
    ImFont* tiny = load(font_data::kDmSansRegular, font_data::kDmSansRegularSize, 11.5f);
    ImFont* label = load(font_data::kDmSansSemiBold, font_data::kDmSansSemiBoldSize, 13.0f);
    ImFont* previewTitle = load(font_data::kDmSansSemiBold, font_data::kDmSansSemiBoldSize, 15.0f);
    ImFont* title = load(font_data::kDmSansSemiBold, font_data::kDmSansSemiBoldSize, 23.0f);
    ImFont* valueMid = load(font_data::kDmSansSemiBold, font_data::kDmSansSemiBoldSize, 28.0f);
    ImFont* value = load(font_data::kDmSansSemiBold, font_data::kDmSansSemiBoldSize, 40.0f);
    // HUD fonts rasterize at 2x density so widget scale changes and on-screen
    // placement stay smooth instead of exposing the glyph atlas grid.
    ImFont* hudValue = load(font_data::kDmSansSemiBold, font_data::kDmSansSemiBoldSize, 28.0f, 2.0f);
    ImFont* hudKey = load(font_data::kDmSansSemiBold, font_data::kDmSansSemiBoldSize, 21.0f, 2.0f);

    g_BodyFont = body;
    g_TitleFont = title;
    g_ValueFont = value;
    g_ValueMidFont = valueMid;
    g_SmallFont = smallFont;
    g_LabelFont = label;
    g_PreviewTitleFont = previewTitle;
    g_TinyFont = tiny;
    g_CoordFont = hudValue;
    g_PingFont = value;
    g_HudValueFont = hudValue;
    g_HudKeyFont = hudKey;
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
    g_LogoAspect = aspect > 0.0f ? aspect : (81.0f / 60.0f);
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

    style.WindowRounding = 20.0f;
    style.ChildRounding = 16.0f;
    style.FrameRounding = 12.0f;
    style.PopupRounding = 16.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 10.0f;
    style.TabRounding = 10.0f;
    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.PopupBorderSize = 1.0f;
    style.WindowPadding = ImVec2(18.0f, 18.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(10.0f, 10.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 8.0f);
    style.ScrollbarSize = 12.0f;
    style.GrabMinSize = 14.0f;
    style.AntiAliasedLines = true;
    style.AntiAliasedLinesUseTex = true;
    style.AntiAliasedFill = true;
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.ScaleAllSizes(g_UiScale);

    const ImVec4 accent = Accent();
    const ImVec4 accentHover = AccentHover();
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = kSilver;
    colors[ImGuiCol_TextDisabled] = ImVec4(0.84f, 0.88f, 0.94f, 0.45f);
    colors[ImGuiCol_WindowBg] = kObsidian;
    colors[ImGuiCol_ChildBg] = kCard;
    colors[ImGuiCol_PopupBg] = ImVec4(0.045f, 0.055f, 0.070f, 0.94f);
    colors[ImGuiCol_Border] = kBorder;
    colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.045f, 0.055f, 0.070f, 0.82f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.10f, 0.12f, 0.15f, 0.86f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.13f, 0.16f, 0.20f, 0.92f);
    colors[ImGuiCol_TitleBg] = kObsidian;
    colors[ImGuiCol_TitleBgActive] = kObsidian;
    colors[ImGuiCol_TitleBgCollapsed] = kObsidian;
    colors[ImGuiCol_MenuBarBg] = kCard;
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.035f, 0.043f, 0.055f, 0.30f);
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.84f, 0.90f, 0.97f, 0.22f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(accent.x, accent.y, accent.z, 0.62f);
    colors[ImGuiCol_ScrollbarGrabActive] = accent;
    colors[ImGuiCol_CheckMark] = accent;
    colors[ImGuiCol_SliderGrab] = accent;
    colors[ImGuiCol_SliderGrabActive] = accentHover;
    colors[ImGuiCol_Button] = ImVec4(kCard.x, kCard.y, kCard.z, 0.78f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(accent.x, accent.y, accent.z, 0.26f);
    colors[ImGuiCol_ButtonActive] = accent;
    colors[ImGuiCol_Header] = ImVec4(accent.x, accent.y, accent.z, 0.22f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(accent.x, accent.y, accent.z, 0.30f);
    colors[ImGuiCol_HeaderActive] = accent;
    colors[ImGuiCol_Separator] = kBorder;
    colors[ImGuiCol_SeparatorHovered] = accent;
    colors[ImGuiCol_SeparatorActive] = accentHover;
    colors[ImGuiCol_ResizeGrip] = ImVec4(kBorder.x, kBorder.y, kBorder.z, 0.10f);
    colors[ImGuiCol_ResizeGripHovered] = accent;
    colors[ImGuiCol_ResizeGripActive] = accentHover;
    colors[ImGuiCol_TableHeaderBg] = kCard;
    colors[ImGuiCol_TableBorderStrong] = kBorder;
    colors[ImGuiCol_TableBorderLight] = kBorder;
    colors[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.32f);
    colors[ImGuiCol_DragDropTarget] = accent;
    colors[ImGuiCol_NavCursor] = accent;
}

bool DrawFrame(bool menuOpen, ULONGLONG injectTickMs, ULONGLONG badgeDurationMs) {
    if (!menuOpen) {
        g_FullbrightBinding = false;
        g_CrosshairEditorOpen = false;
        g_CrosshairEditor.strokeActive = false;
        g_CrosshairEditor.strokeErase = false;
        g_CrosshairEditor.strokeLastX = -1;
        g_CrosshairEditor.strokeLastY = -1;
    }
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
        mc::Module* coordinates = mc::ModuleManager::Get().Find("Coordinates");
        if (coordinates != nullptr && coordinates->IsEnabled()) {
            DrawCoordinatesWidget(menuOpen);
        }
        mc::Module* ping = mc::ModuleManager::Get().Find("Ping");
        if (ping != nullptr && ping->IsEnabled()) {
            DrawPingWidget(menuOpen);
        }
        DrawCustomCrosshair(menuOpen);
        DrawTntTimer(menuOpen);
        DrawComboCounterWidget(menuOpen);
    }

    if (!menuOpen) {
        g_HeaderDrag = false;
        return false;
    }
    return DrawClickGui();
}

// ---------------------------------------------------------------------------
// FPS Boost widget drawing declaration.
// The actual UI is implemented in DrawPerformanceTab which calls
// DrawFpsBoostWidget(dl, minPos, size, key, panelH).
// ---------------------------------------------------------------------------
void DrawFpsBoostWidget(ImDrawList* dl, const ImVec2& minPos, const ImVec2& size,
                        const char* key, float panelH) {
    (void)dl; (void)minPos; (void)size; (void)key; (void)panelH;
}

} // namespace aetherium::ui
