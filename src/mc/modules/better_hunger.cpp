#include "mc/modules/better_hunger.h"
#include "mc/modules/better_hunger_icons.h"
#include "mc/bedrock.h"

#include "input.h"
#include "log.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace aetherium::mc {

namespace {

// Live sample, polled from the game at ~10 Hz (same cadence as the armour HUD
// reads in overlay.cpp) so the render loop stays cheap.
BetterHungerSample g_Sample;
ULONGLONG g_LastPollMs = 0;
// Last time a full read succeeded; transient failures hold the previous
// sample for up to two seconds (eating mutates the game's attribute map).
ULONGLONG g_LastGoodMs = 0;
bool g_StaleShown = false;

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
    g_LastGoodMs = 0;
    g_StaleShown = false;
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
    // Pass the overlay's swapchain size so the GUI scale is derived from the
    // GuiData raw/scaled ratio anchored to the known display size.
    ImGuiIO& io = ImGui::GetIO();
    if (ReadHungerState(state, io.DisplaySize.x, io.DisplaySize.y) && state.valid) {
        g_Sample.valid = true;
        g_Sample.hunger = state.hunger;
        g_Sample.saturation = state.saturation;
        g_Sample.guiScale = state.guiScale;
        g_Sample.guiScaleKnown = state.guiScaleKnown;
        g_Sample.rawWidth = state.guiWidth;
        g_Sample.rawHeight = state.guiHeight;
        g_Sample.stage = state.stage;
        g_Sample.componentHash = state.componentHash;
        g_Sample.mapKeyCount = state.mapKeyCount;
        g_Sample.hungerKey = state.hungerKey;
        g_Sample.saturationKey = state.saturationKey;
        g_LastGoodMs = GetTickCount64();
        g_StaleShown = false;
    } else {
        // Transient read failures are expected while eating (the game mutates
        // the attribute map). Keep serving the last good sample for up to two
        // seconds so the overlay stays stable; only then flag as invalid.
        const ULONGLONG nowMs = GetTickCount64();
        if (g_LastGoodMs != 0 && nowMs - g_LastGoodMs < 2000) {
            if (!g_StaleShown) {
                g_StaleShown = true;
                Log("MC Hunger: holding last good sample through transient read failure (stage %d)", state.stage);
            }
        } else {
            g_Sample.valid = false;
        }
        g_Sample.stage = state.stage;
        g_Sample.componentHash = state.componentHash;
        g_Sample.mapKeyCount = state.mapKeyCount;
        g_Sample.hungerKey = state.hungerKey;
        g_Sample.saturationKey = state.saturationKey;
    }
}

// ---------------------------------------------------------------------------
// AppleSkin saturation overlay on the vanilla hunger bar
// ---------------------------------------------------------------------------

void BetterHungerModule::OnRender() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        return;
    }

    // ---- TEMPORARY diagnostic readout (remove once alignment is verified) --
    {
        ImGuiIO& dbgIo = ImGui::GetIO();
        ImDrawList* dbgDl = ImGui::GetForegroundDrawList();
        char dbg[256] = {};
        if (g_Sample.valid) {
            std::snprintf(dbg, sizeof(dbg),
                          "BH dbg | ok | h=%.2f sat=%.2f hk=%u sk=%u | guiScale=%.3f known=%d | disp=%.0fx%.0f "
                          "gameGui=%.0fx%.0f",
                          g_Sample.hunger, g_Sample.saturation, g_Sample.hungerKey, g_Sample.saturationKey,
                          g_Sample.guiScale, g_Sample.guiScaleKnown ? 1 : 0, dbgIo.DisplaySize.x,
                          dbgIo.DisplaySize.y, g_Sample.rawWidth, g_Sample.rawHeight);
        } else {
            static const char* const kStageNames[5] = { "ok", "no player", "no component", "bad map layout",
                                                         "attrs not validated" };
            const int stageIdx = g_Sample.stage >= 0 && g_Sample.stage <= 4 ? g_Sample.stage : 4;
            std::snprintf(dbg, sizeof(dbg), "BH dbg | FAILED stage %d (%s) | hash=0x%08X keys=%d | see Aetherium.log",
                          g_Sample.stage, kStageNames[stageIdx], g_Sample.componentHash, g_Sample.mapKeyCount);
        }
        const ImVec2 dbgPos(12.0f, 64.0f);
        const ImVec2 dbgShadow(dbgPos.x + 1.0f, dbgPos.y + 1.0f);
        dbgDl->AddText(dbgShadow, IM_COL32(0, 0, 0, 220), dbg);
        dbgDl->AddText(dbgPos, IM_COL32(255, 255, 255, 255), dbg);
    }

    if (!g_Sample.valid) {
        return;
    }

    // Only draw when the GUI scale was actually derived from GuiData; a
    // misplaced overlay (scale fallback of 1.0) is worse than none. The debug
    // readout shows guiScaleKnown=0 when this guard is active.
    if (!g_Sample.guiScaleKnown) {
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
        // Icon 0 is the rightmost icon (first saturation point), matching the
        // AppleSkin bindings. Each icon covers two saturation points [2i,
        // 2i+1]: it needs at least one point to show (half icon) and both to
        // be full. The old '(satUnits-1)/2 != i' rule made the last drawn
        // icon half unconditionally, so even saturation values (20, 18, ...)
        // never showed a complete final shank.
        if (satUnits < i * 2 + 1) {
            break; // this icon has no saturation points left
        }
        const bool fullIcon = satUnits >= (i + 1) * 2;
        const ImVec2 pos(rightIconX - static_cast<float>(i) * pitch, iconTop);
        DrawAppleSkinIcon(dl, fullIcon ? kSaturation_full : kSaturation_half, pos, px, 1.0f);
    }
}

const BetterHungerSample& GetBetterHungerSample() {
    return g_Sample;
}

} // namespace aetherium::mc
