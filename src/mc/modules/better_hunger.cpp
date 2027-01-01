#include "mc/modules/better_hunger.h"
#include "mc/modules/better_hunger_icons.h"
#include "mc/bedrock.h"

#include "input.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace aetherium::mc {

namespace {

// Live sample, polled from the game at ~10 Hz (same cadence as the armour HUD
// reads in overlay.cpp) so the render loop stays cheap.
BetterHungerSample g_Sample;
ULONGLONG g_LastPollMs = 0;

// Vanilla hunger bar geometry in Bedrock GUI units (matches the AppleSkin
// resource pack's hud_screen.json anchors and Flarial's proven layout):
//   * 10 icons, 9x9 each, 8px pitch, drawn right-to-left,
//   * rightmost icon's left edge sits 82 GUI units right of screen center,
//   * icon top edge 41 GUI units above the screen bottom.
constexpr float kVanillaBarOffsetX = 82.0f;
constexpr float kVanillaBarOffsetY = 41.0f;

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
    g_LastPollMs = 0;
}

void BetterHungerModule::OnDisable() {}

void BetterHungerModule::OnTick() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        return;
    }
    // Fault-protected poll of the real hunger/saturation attributes (~10 Hz).
    const ULONGLONG nowMs = GetTickCount64();
    if (g_LastPollMs != 0 && nowMs - g_LastPollMs < 100) {
        return;
    }
    g_LastPollMs = nowMs;

    HungerState state;
    if (ReadHungerState(state) && state.valid) {
        g_Sample.valid = true;
        g_Sample.hunger = state.hunger;
        g_Sample.saturation = state.saturation;
        g_Sample.guiScale = state.guiScale;
    } else {
        g_Sample.valid = false;
    }
}

// ---------------------------------------------------------------------------
// AppleSkin saturation overlay on the vanilla hunger bar
// ---------------------------------------------------------------------------

void BetterHungerModule::OnRender() {
    if (!input::IsInWorld() || !input::IsGameForeground() || !g_Sample.valid) {
        return;
    }

    // The overlay must track the vanilla bar, so everything is derived from
    // the game's live GUI scale — no user positioning.
    const float gui = g_Sample.guiScale;
    if (!std::isfinite(gui) || gui < 0.25f || gui > 8.0f) {
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    const float px = gui; // one icon texel in screen pixels
    const float pitch = kAppleSkinIconPitch * gui;
    const float rightIconX = io.DisplaySize.x * 0.5f + kVanillaBarOffsetX * gui;
    const float iconTop = io.DisplaySize.y - kVanillaBarOffsetY * gui;

    const float saturation = std::clamp(g_Sample.saturation, 0.0f, 20.0f);
    const int satUnits = static_cast<int>(std::floor(saturation));

    for (int i = 0; i < kAppleSkinIconCount; ++i) {
        // Icon 0 is the rightmost icon (first hunger point), matching the
        // AppleSkin bindings: visible while floor(sat)/2 > i; full icon except
        // for the final partially covered slot, which renders the half icon.
        if (static_cast<float>(satUnits) / 2.0f <= static_cast<float>(i)) {
            break;
        }
        const bool fullIcon = static_cast<int>((satUnits - 1) / 2) != i;
        const ImVec2 pos(rightIconX - static_cast<float>(i) * pitch, iconTop);
        DrawAppleSkinIcon(dl, fullIcon ? kSaturation_full : kSaturation_half, pos, px, 1.0f);
    }
}

const BetterHungerSample& GetBetterHungerSample() {
    return g_Sample;
}

} // namespace aetherium::mc
