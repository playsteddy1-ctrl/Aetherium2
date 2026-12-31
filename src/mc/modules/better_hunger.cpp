#include "mc/modules/better_hunger.h"

#include "input.h"
#include "log.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace aetherium::mc {

// ---------------------------------------------------------------------------
// AppleSkin-style food math — used for prediction and exhaustion simulation.
// These formulas match the AppleSkin Bedrock resource pack behavior:
//   * hunger drops by 1 for every 4.0 exhaustion points (0.25 exhaustion
//     drains 0.01 hunger per tick),
//   * saturation decays 0.005 per tick while food is being digested.
// ---------------------------------------------------------------------------

namespace {

int ClampInt(int v, int lo, int hi) {
    return std::max(lo, std::min(hi, v));
}

float ClampFloat(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

// Predict next hunger level based on exhaustion and consumption.
static int PredictHunger(int current, float exhaustion, float consumption) {
    const float exhaustionPerTick = exhaustion * 0.25f;
    int predicted = current - static_cast<int>(std::round(exhaustionPerTick));
    predicted += static_cast<int>(std::round(consumption * 10.0f));
    return ClampInt(predicted, 0, 20);
}

// Simulate saturation decay: 0.005 per tick while digesting.
static float TickSaturationDecay(float current) {
    if (current <= 0.0f) return 0.0f;
    return ClampFloat(current - 0.005f, 0.0f, 20.0f);
}

// ---------------------------------------------------------------------------
// Module state
// ---------------------------------------------------------------------------

BetterHungerSample g_Sample;

// Widget layout state. The panel is drawn with plain public ImGui API so it
// stays compatible with the vendored Dear ImGui version.
bool g_PosInitialized = false;
ImVec2 g_WidgetPos(0.0f, 0.0f);
float g_WidgetScale = 1.0f;
bool g_Dragging = false;

// AppleSkin texture names from hud_screen.json bindings (hunger_full,
// hunger_half, saturation_full, saturation_half, exhaustion, hunger_half).
// Documented here so a future texture pass can bind the real PNGs from the
// resource pack folder; the widget currently renders styled glyphs.
const char* const kAppleSkinTextureNames[6] = {
    "textures/ui/hunger_full",   "textures/ui/hunger_half", "textures/ui/saturation_full",
    "textures/ui/saturation_half", "textures/ui/exhaustion", "textures/ui/hunger_exhaustion",
};

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

BetterHungerModule::BetterHungerModule()
    : Module("Better Hunger", "Displays hunger & saturation with AppleSkin-style widgets.", ModuleCategory::Hud) {}

void BetterHungerModule::OnEnable() {
    g_Sample = BetterHungerSample{};
    g_PosInitialized = false;
}

void BetterHungerModule::OnDisable() {
    g_Dragging = false;
}

void BetterHungerModule::OnTick() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        return;
    }

    // AppleSkin-style prediction. Bedrock attribute reads are not wired in
    // this snapshot, so the values follow the AppleSkin decay math alone.
    g_Sample.predictedHunger = PredictHunger(g_Sample.predictedHunger, 0.0f, 0.0f);
    if (g_Sample.predictedSaturation > 0.0f) {
        g_Sample.predictedSaturation = TickSaturationDecay(g_Sample.predictedSaturation);
    }
}

// ---------------------------------------------------------------------------
// HUD widget (public ImGui API only)
// ---------------------------------------------------------------------------

void BetterHungerModule::OnRender() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        return;
    }

    ImGuiIO& io = ImGui::GetIO();

    // Default position: bottom-right corner with a margin.
    if (!g_PosInitialized) {
        g_WidgetPos = ImVec2(io.DisplaySize.x - 250.0f, io.DisplaySize.y - 200.0f);
        g_PosInitialized = true;
    }

    const float scale = g_WidgetScale;
    const ImVec2 winSize(232.0f * scale, 148.0f * scale);
    ImGui::SetNextWindowPos(g_WidgetPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(winSize, ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.025f, 0.030f, 0.040f, 0.82f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.80f, 0.85f, 0.95f, 0.22f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * scale, 8.0f * scale));

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;

    ImGui::SetNextWindowSize(winSize, ImGuiCond_Always);
    ImGui::Begin("Better Hunger", nullptr, flags);
    {
        // --- Header: drag handle + title -------------------------------------
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.07f, 0.09f, 0.60f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.10f, 0.12f, 0.16f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.14f, 0.16f, 0.22f, 1.00f));
        ImGui::Button("##bh_drag", ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::PopStyleColor(3);
        if (ImGui::IsItemActivated()) {
            g_Dragging = true;
        }
        if (g_Dragging) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && ImGui::IsItemActive()) {
                g_WidgetPos.x += io.MouseDelta.x;
                g_WidgetPos.y += io.MouseDelta.y;
            } else {
                g_Dragging = false;
            }
        }
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.90f, 0.93f, 0.98f, 1.00f), "Better Hunger");
        ImGui::SameLine();
        ImGui::TextDisabled("(drag)");

        // --- Hunger row (AppleSkin full/half icons, 0-20) ---------------------
        const int hunger = g_Sample.predictedHunger;
        const int fullIcons = hunger / 2;
        const bool halfIcon = (hunger % 2) != 0;
        ImGui::TextColored(ImVec4(0.84f, 0.88f, 0.94f, 0.58f), "Hunger");
        ImGui::SameLine(72.0f * scale);
        for (int i = 0; i < 10; ++i) {
            if (i > 0) ImGui::SameLine();
            if (i < fullIcons) {
                ImGui::TextColored(ImVec4(0.98f, 0.72f, 0.28f, 1.0f), "#");
            } else if (i == fullIcons && halfIcon) {
                ImGui::TextColored(ImVec4(0.98f, 0.72f, 0.28f, 0.75f), "+");
            } else {
                ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.55f, 0.6f), "-");
            }
        }

        // --- Saturation row (0-20) --------------------------------------------
        const int satFull = static_cast<int>(g_Sample.predictedSaturation);
        ImGui::TextColored(ImVec4(0.84f, 0.88f, 0.94f, 0.58f), "Saturation");
        ImGui::SameLine(72.0f * scale);
        for (int i = 0; i < 10; ++i) {
            if (i > 0) ImGui::SameLine();
            if (i < satFull) {
                ImGui::TextColored(ImVec4(0.30f, 0.70f, 1.0f, 1.0f), "o");
            } else {
                ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.55f, 0.6f), "-");
            }
        }

        // --- Exhaustion indicator ----------------------------------------------
        ImGui::TextColored(ImVec4(0.84f, 0.88f, 0.94f, 0.58f), "Exhaustion");
        ImGui::SameLine(72.0f * scale);
        ImGui::TextColored(ImVec4(1.0f, 0.90f, 0.30f, 1.0f), "--");

        // --- Settings: scale slider + reset --------------------------------------
        ImGui::Spacing();
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("Scale", &g_WidgetScale, 0.4f, 2.0f, "%.1fx");
        if (ImGui::Button("Reset position", ImVec2(-1, 0))) {
            g_PosInitialized = false;
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

const BetterHungerSample& GetBetterHungerSample() {
    return g_Sample;
}

} // namespace aetherium::mc
