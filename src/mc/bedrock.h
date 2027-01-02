#pragma once

#include <cstddef>
#include <cstdint>

namespace aetherium::mc {

// Armour material tiers, matching the atlas column order.
enum class ArmourMaterial : int {
    Unknown = 0,
    Leather = 1,
    Chainmail = 2,
    Iron = 3,
    Gold = 4,
    Diamond = 5,
    Netherite = 6,
    Copper = 7,
};

enum class OffhandKind : int {
    None = 0,
    Totem = 1,
    Shield = 2,
    Other = 3,
};

// Per-slot worn armour data read directly from Minecraft Bedrock memory.
// Slot order matches the game's armour container: helmet, chestplate,
// leggings, boots.
struct ArmourSlot {
    bool present = false;
    bool enchanted = false;
    int remaining = 0;
    int maxDurability = 0;
    int material = 0; // ArmourMaterial value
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
    int offhandKind = 0; // OffhandKind value
    int potionCount = 0;
    int arrowCount = 0;
};

// Live local-player state used by movement/visual/HUD modules.
struct PlayerSnapshot {
    bool valid = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
    bool sprinting = false;
    bool movingForward = false;
    bool sneaking = false;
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

// Reads the local player's live position, velocity, rotation and sprint flag.
bool ReadPlayerSnapshot(PlayerSnapshot& out);

// Live hunger/saturation attributes plus the game's current GUI scale, used
// by the AppleSkin-style saturation overlay to align with the vanilla bar.
struct HungerState {
    bool valid = false;
    float hunger = 0.0f;     // 0..20
    float saturation = 0.0f; // 0..20
    float guiScale = 1.0f;   // Bedrock GUI scale multiplier
    bool guiScaleKnown = false; // true when the scale was derived from GuiData
    // Raw framebuffer size reported by GuiData (diagnostics: the overlay
    // compares it against its own swapchain size).
    float guiWidth = 0.0f;
    float guiHeight = 0.0f;
    // ---- Diagnostics for the temporary on-screen readout ----------------
    int stage = 0;            // 0 ok, 1 no player, 2 no component, 3 bad map, 4 no attributes
    unsigned int componentHash = 0;   // entt type hash the component was found under
    int mapKeyCount = 0;              // number of attribute IDs in the map
    unsigned int mapKeys[16] = {};    // first attribute IDs (diagnostics)
    unsigned int hungerKey = 0;       // attribute ID identified as hunger (0 = none)
    unsigned int saturationKey = 0;   // attribute ID identified as saturation (0 = none)
};

// Reads the local player's hunger/saturation attributes (fault-protected).
// The reader discovers the attribute component by probing known entt type
// hashes, then falls back to enumerating the registry's component storages
// and validating the BaseAttributeMap structure. Hunger/saturation are
// identified by their value signatures (min 0, max 20, defaults 20 and 5)
// rather than by attribute ID, so the read works across versions. When
// displayWidth/displayHeight are passed (the overlay swapchain size), the
// GUI scale is derived from the GuiData raw/scaled size ratio anchored to
// the known display size. Returns true when both attributes were resolved.
bool ReadHungerState(HungerState& out, float displayWidth = 0.0f, float displayHeight = 0.0f);

// Applies sprint input flags to the local player's MoveInputComponent.
// Returns false while no player/component is available.
bool SetSprintInput(bool active);

// Reads/writes the local player's yaw/pitch rotation component (degrees).
bool ReadPlayerRotation(float& yaw, float& pitch);
bool WritePlayerRotation(float yaw, float pitch);

// While locked, zeroes the local player's movement input so the body stays put
// (used by Freelook while orbiting the camera).
void SetMovementInputLocked(bool locked);

// Reads a live Bedrock FOV pair (X/Y in degrees) if available and writes modified
// values back into the client's cached FOV fields.
bool ReadClientFov(float& fovX, float& fovY);
bool WriteClientFov(float fovX, float fovY);

// Java Zoom: global multiplier applied to the live 26.71 CameraComponent FOV
// for the duration of each projection matrix update (1.0 = unchanged).
void SetRenderFovScale(float scale);
bool IsRenderFovHookAvailable();

// Best-effort camera perspective switch (0 = first person, 1 = third-person
// back, 2 = third-person front). Returns -1 when the perspective component is
// unavailable.
int ReadCameraPerspective();
bool SetCameraPerspective(int mode);

// True when the local player's ActorGameTypeComponent reports Creative.
bool IsLocalPlayerCreative();

// Resolves the local player Actor (LocalPlayer*) through the version-safe
// ClientInstance vtable slot probe, or null when no player is available.
// Fault protected; safe to call every frame.
void* GetLocalPlayerActor();

// Fault-protected ECS component lookup on any loaded actor (registry at
// Actor+0x10, entity id at Actor+0x18, entt type identified by its FNV-1a
// hash). Returns null when the actor, component storage or dense payload is
// unavailable. Used by the Primed TNT Timer to read components off every
// entity in the level's runtime actor list.
void* FindActorComponent(void* actor, std::uint32_t componentHash, std::size_t componentSize);

// Latency to the current server in milliseconds (-1 when unavailable).
int GetServerPingMs();

// Writes the resolved game module/version and resolved signature summary to
// the Aetherium diagnostic log (at most once per resolved target set).
void LogSdkStatus();

} // namespace aetherium::mc
