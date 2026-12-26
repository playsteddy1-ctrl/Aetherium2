#pragma once

namespace aetherium::mc {

// Per-slot worn armour data read directly from Minecraft Bedrock memory.
// Slot order matches the game's armour container: helmet, chestplate,
// leggings, boots.
struct ArmourSlot {
    bool present = false;
    bool enchanted = false;
    int remaining = 0;
    int maxDurability = 0;
};

struct ArmourState {
    ArmourSlot slots[4];
    // True when the local player's equipment component and armour container
    // were reached. Individual slots may still be empty.
    bool resolved = false;
    bool hasClient = false;
    bool hasPlayer = false;
    bool hasGui = false;
    int guiWidth = 0;
    int guiHeight = 0;
};

// Resolves the Bedrock game module, version-specific signatures/offsets and
// queues MinHook detours for ScreenView::setupAndRender / ClientInstance::update
// (used to capture the live ClientInstance). Must be called after
// MH_Initialize() and before MH_EnableHook(MH_ALL_HOOKS). Safe to call when
// Minecraft.Windows.exe is not the host process: it logs and does nothing.
bool InstallGameHooks();

// Reads the local player's worn armour from the running Bedrock game. Safe to
// call every frame; every memory access and game call is fault protected.
// Returns true when the equipment component was reached.
bool ReadArmourState(ArmourState& out);

// Returns the tracked Bedrock ClientInstance (or resolves it through the
// Platform_GameCore fallback). Null when unavailable.
void* GetClientInstance();

// Reads the current Bedrock GuiData dimensions (0x0 when unavailable).
void GetGuiSize(int& width, int& height);

// Writes the resolved game module/version and resolved signature summary to
// the Aetherium diagnostic log (at most once per resolved target set).
void LogSdkStatus();

} // namespace aetherium::mc
