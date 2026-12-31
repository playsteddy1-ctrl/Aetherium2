#include "mc/modules/better_hunger.h"
#include "mc/modules/better_hunger_icons.h"

#include "input.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace aetherium::mc {

// ---------------------------------------------------------------------------
// AppleSkin-style food math (kept for wiring real Bedrock attribute reads).
// ---------------------------------------------------------------------------

namespace {

int ClampInt(int v, int lo, int hi) {
    return std::max(lo, std::min(hi, v));
}

float ClampFloat(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

// AppleSkin: hunger drops by 1 for every 4.0 exhaustion points; each
// "nutrient" unit restores 0.1 hunger.
int PredictHunger(int current, float exhaustion, float consumption) {
    const float exhaustionPerTick = exhaustion * 0.25f;
    int predicted = current - static_cast<int>(std::round(exhaustionPerTick));
    predicted += static_cast<int>(std::round(consumption * 10.0f));
    return ClampInt(predicted, 0, 20);
}

// AppleSkin: saturation decays 0.005 per tick while food is digesting.
float TickSaturationDecay(float current) {
    if (current <= 0.0f) {
        return 0.0f;
    }
    return ClampFloat(current - 0.005f, 0.0f, 20.0f);
}

// ---------------------------------------------------------------------------
// Widget state
// ---------------------------------------------------------------------------

BetterHungerSample g_Sample;
float g_Scale = 1.0f;

// Drag offset applied on top of the AppleSkin default position (pixels).
ImVec2 g_DragOffset(0.0f, 0.0f);

// Per-icon x offsets from hud_screen.json (bottom_middle anchor): icon 1 at
// +87 GUI units, icon 10 at +15 GUI units, 8px pitch, y offset -32.
constexpr float kIconOffsets[kAppleSkinIconCount] = {87.0f, 79.0f, 71.0f, 63.0f, 55.0f,
                                                     47.0f, 39.0f, 31.0f, 23.0f, 15.0f};

// Bedrock GUI units are ~2.25 screen pixels at the default desktop GUI scale.
constexpr float kBedrockGuiScale = 2.25f;

void DrawAppleSkinIcon(ImDrawList* dl, const AppleSkinIcon& icon, const ImVec2& pos, float px, float alpha) {
    if (alpha <= 0.0f) {
        return;
    }
    const int a = static_cast<int>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
    for (int i = 0; i < icon.count; ++i) {
        const AppleSkinPixel& p = icon.pixels[i];
        const float x0 = pos.x + static_cast<float>(p.x) * px;
        const float y0 = pos.y + static_cast<float>(p.y) * px;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + px, y0 + px), IM_COL32(p.r, p.g, p.b, a), 0.0f, 0);
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

BetterHungerModule::BetterHungerModule()
    : Module("Better Hunger", "Displays hunger & saturation with AppleSkin-style widgets.", ModuleCategory::Hud) {}

void BetterHungerModule::OnEnable() {
    g_Sample = BetterHungerSample{};
}

void BetterHungerModule::OnDisable() {}

void BetterHungerModule::OnTick() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        return;
    }
    // Real Bedrock hunger/saturation/exhaustion attribute reads are not wired
    // in this snapshot; the AppleSkin math helpers above (PredictHunger /
    // TickSaturationDecay) are ready for that wiring.
}

// ---------------------------------------------------------------------------
// AppleSkin icon row (drawn above the hotbar, bottom-middle anchored)
// ---------------------------------------------------------------------------

void BetterHungerModule::OnRender() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    const float gui = kBedrockGuiScale * g_Scale;
    const float px = gui;                      // one texture pixel in screen px
    const float iconSize = kAppleSkinIconSize * gui;

    // Row geometry from hud_screen.json: bottom_middle anchor, y offset -32.
    const float centerY = io.DisplaySize.y;
    const float rowBottom = centerY - 32.0f * gui + g_DragOffset.y;
    const float iconTop = rowBottom - iconSize;
    const float centerX = io.DisplaySize.x * 0.5f + g_DragOffset.x;

    ImVec2 rowMin(FLT_MAX, iconTop);
    ImVec2 rowMax(-FLT_MAX, iconTop + iconSize);
    for (int i = 0; i < kAppleSkinIconCount; ++i) {
        const float iconX = centerX + kIconOffsets[i] * gui;
        rowMin.x = std::min(rowMin.x, iconX);
        rowMax.x = std::max(rowMax.x, iconX + iconSize);
    }

    const int hunger = std::clamp(g_Sample.predictedHunger, 0, 20);
    const float saturation = std::clamp(g_Sample.predictedSaturation, 0.0f, 20.0f);

    for (int i = 0; i < kAppleSkinIconCount; ++i) {
        const float iconX = centerX + kIconOffsets[i] * gui;
        const ImVec2 pos(iconX, iconTop);

        // Icon 1 (rightmost) reflects the first hunger point, matching the
        // resource pack bindings: full at value > 2*i+1, half at 2*i+1.
        const int hungerUnits = hunger - i * 2;
        if (hungerUnits > 1) {
            DrawAppleSkinIcon(dl, kHunger_full, pos, px, 1.0f);
        } else if (hungerUnits == 1) {
            DrawAppleSkinIcon(dl, kHunger_half, pos, px, 1.0f);
        } else {
            // Empty slot: faint shank silhouette so the row keeps its shape.
            DrawAppleSkinIcon(dl, kHunger_full, pos, px, 0.30f);
        }

        // Saturation overlay (golden) on top of the hunger icon.
        const float satUnits = saturation - static_cast<float>(i * 2);
        if (satUnits > 1.0f) {
            DrawAppleSkinIcon(dl, kSaturation_full, pos, px, 1.0f);
        } else if (satUnits >= 1.0f) {
            DrawAppleSkinIcon(dl, kSaturation_half, pos, px, 1.0f);
        }
    }

    // Drag handle: only interactive while the cursor is free (ClickGUI open),
    // exactly like the other Aetherium HUD widgets.
    if (!input::IsGameplayInputActive()) {
        const ImVec2 handleSize(rowMax.x - rowMin.x + gui, rowMax.y - rowMin.y + gui);
        ImGui::SetNextWindowPos(ImVec2(rowMin.x - gui * 0.5f, rowMin.y - gui * 0.5f));
        ImGui::SetNextWindowSize(handleSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));
        ImGui::Begin("##better_hunger_drag", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                         ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
        ImGui::InvisibleButton("##better_hunger_handle", handleSize);
        if (ImGui::IsItemActive()) {
            g_DragOffset.x += io.MouseDelta.x;
            g_DragOffset.y += io.MouseDelta.y;
        }
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
    }
}

const BetterHungerSample& GetBetterHungerSample() {
    return g_Sample;
}

float* GetBetterHungerScalePtr() {
    return &g_Scale;
}

} // namespace aetherium::mc
