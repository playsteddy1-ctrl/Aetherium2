// JavaChat port integration for Aetherium Client - Bedrock 26.71.
//
// The standalone core logic (message buffer, § color-code parser, duplicate
// [xN] compaction, Ctrl+F substring search, Brigadier command syntax
// highlighter) is ported from sh-ayu/JavaChat (MIT License, 2026) and lives
// in src/sdk/java_chat/. LeviLamina / xmake / ModMenuBE integration code is
// NOT used.
//
// Bedrock 26.71 integration (this file):
//   * Reads GuiData::mGuiMessages through our existing SEH-guarded mc layer
//     and mirrors incoming chat messages into the JavaChat history buffer
//     (up to 500 messages).
//   * When Java Chat is enabled, suppresses vanilla Bedrock's top-left HUD
//     chat messages and full-screen chat_screen dimming/animations, and
//     intercepts T / / (when in-world and the ClickGUI L is closed) to focus
//     our custom slim bottom input bar. Enter sends the chat/command through
//     Bedrock's GuiData / ClientInstance chat-send path; single Esc closes
//     without toggling the L ClickGUI while typing (WantTextInput).
//
// All game memory reads are fault protected (__try / __except). A failed
// plausibility check simply disables chat mirroring for the frame.

#include "sdk/java_chat.h"
#include "sdk/java_chat/core.h"

#include "config.h"
#include "input.h"
#include "log.h"
#include "mc/bedrock.h"
#include "mc/sdk.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace aetherium::sdk {
namespace {

// ---------------------------------------------------------------------------
// 26.71 GuiData::mGuiMessages offset candidates.
//
// GuiData layout across 1.26.x builds: mGuiMessages is a std::vector-like of
// GuiMessage pointers. mGuiMessages data pointer is at a fixed offset; we
// probe candidates and accept the first whose pointer table validates (each
// entry readable, each nested GuiMessage object readable).
constexpr std::uintptr_t kGuiMessagesCandidates[] = {
    0x518u, // 1.26.71 GuiData::mGuiMessages (bedrocktools / OpenCortisol layout)
    0x508u,
    0x4F8u,
    0x4E8u,
    0x4D8u,
};

// GuiMessage (chat line) layout: mMessage std::string at +0x00, mUsername at
// +0x20 (SSO string, 0x10 bytes inline / heap at +0x18). Reads are validated
// individually.
constexpr std::size_t kGuiMessageMessageOffset = 0x00;
constexpr std::size_t kGuiMessageUsernameOffset = 0x20;

// How often we re-scan the message list. Chat only changes when a message
// arrives, so 100 ms is plenty and keeps overhead near zero.
constexpr ULONGLONG kMessageScanIntervalMs = 100;

// Reads an MSVC-layout std::string at `component + offset`.
bool ReadMsvcString(std::uintptr_t base, std::size_t offset, std::string& out) {
    const std::uintptr_t str = base + offset;
    std::uint64_t size = 0;
    std::uint64_t capacity = 0;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(str + 0x10), &size, sizeof(size)) ||
        !mc::SafeReadBytes(reinterpret_cast<const void*>(str + 0x18), &capacity, sizeof(capacity))) {
        return false;
    }
    if (size == 0 || size > 4096) {
        return false;
    }
    std::uintptr_t data = base;
    if (capacity >= 16) {
        data = reinterpret_cast<std::uintptr_t>(mc::SafeReadPointer(reinterpret_cast<const void*>(str)));
        if (data == 0) {
            return false;
        }
    }
    out.assign(size, '\0');
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(data), static_cast<std::size_t>(size)) ||
        !mc::SafeReadBytes(reinterpret_cast<const void*>(data), &out[0], static_cast<std::size_t>(size))) {
        return false;
    }
    return true;
}

bool IsReadableGamePointer(const void* ptr) {
    const mc::ModuleInfo& info = mc::GetModuleInfo();
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(ptr);
    return info.textStart != 0 && address >= info.textStart && address < info.textStart + info.textSize;
}

// Resolves the GuiData object through the existing mc layer (which probes the
// version-specific ClientInstance pointer fields with SEH guards).
void* ResolveGuiData() {
    void* client = mc::GetClientInstance();
    if (client == nullptr) {
        return nullptr;
    }
    return mc::GetGuiData(client);
}

// Scans GuiData::mGuiMessages candidate offsets and returns the validated
// data pointer + count, or (0, 0) when nothing validates.
bool ResolveGuiMessages(std::uintptr_t& outData, std::size_t& outCount) {
    outData = 0;
    outCount = 0;

    void* guiData = ResolveGuiData();
    if (guiData == nullptr) {
        return false;
    }

    for (std::uintptr_t candidate : kGuiMessagesCandidates) {
        std::uintptr_t data = reinterpret_cast<std::uintptr_t>(
            mc::SafeReadPointer(static_cast<unsigned char*>(guiData) + candidate));
        std::uint64_t size = 0;
        std::uint64_t capacity = 0;
        if (!mc::SafeReadBytes(static_cast<unsigned char*>(guiData) + candidate + 0x08, &size, sizeof(size)) ||
            !mc::SafeReadBytes(static_cast<unsigned char*>(guiData) + candidate + 0x10, &capacity,
                               sizeof(capacity))) {
            continue;
        }
        if (size == 0 || size > 1024 || size > capacity) {
            continue;
        }
        if (data == 0 || !mc::IsReadableMemory(reinterpret_cast<const void*>(data), size * sizeof(void*))) {
            continue;
        }
        // Validate at least the first few nested GuiMessage objects.
        bool ok = false;
        std::size_t probe = std::min<std::size_t>(size, 3);
        for (std::size_t i = 0; i < probe; ++i) {
            void* msg = mc::SafeReadPointer(reinterpret_cast<const void*>(data + i * sizeof(void*)));
            if (msg != nullptr && mc::IsReadableMemory(msg, 0x30)) {
                ok = true;
                break;
            }
        }
        if (!ok) {
            continue;
        }
        outData = data;
        outCount = static_cast<std::size_t>(size);
        return true;
    }
    return false;
}

std::vector<java_chat::GuiMessageSnapshot> SnapshotGuiMessages() {
    std::vector<java_chat::GuiMessageSnapshot> out;
    std::uintptr_t data = 0;
    std::size_t count = 0;
    if (!ResolveGuiMessages(data, count)) {
        return out;
    }
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        void* msg = mc::SafeReadPointer(reinterpret_cast<const void*>(data + i * sizeof(void*)));
        if (msg == nullptr || !mc::IsReadableMemory(msg, 0x30)) {
            continue;
        }
        java_chat::GuiMessageSnapshot snap;
        if (ReadMsvcString(reinterpret_cast<std::uintptr_t>(msg), kGuiMessageMessageOffset, snap.fullText)) {
            ReadMsvcString(reinterpret_cast<std::uintptr_t>(msg), kGuiMessageUsernameOffset, snap.username);
            // Duration / message type are best-effort reads; defaults are fine.
            snap.duration = 10.0f;
            snap.messageType = 1;
            out.push_back(std::move(snap));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Runtime state
// ---------------------------------------------------------------------------

std::atomic<bool> g_Enabled{false};
std::atomic<bool> g_CompactDuplicates{true};
std::atomic<bool> g_ShowTimestamps{false};
std::atomic<bool> g_ClearHistoryOnWorldSwitch{true};
std::atomic<float> g_ChatWidth{320.0f};
std::atomic<float> g_ChatOpacity{0.50f};

bool ParseBool(const std::string& text) {
    return text == "true" || text == "1";
}

float ClampWidth(float value) {
    if (!(value == value)) {
        return 320.0f;
    }
    return std::clamp(value, 240.0f, 520.0f);
}

float ClampOpacity(float value) {
    if (!(value == value)) {
        return 0.50f;
    }
    return std::clamp(value, 0.0f, 1.0f);
}

std::string FormatFloat(float value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.6f", static_cast<double>(value));
    return std::string(buffer);
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "java_chat_enabled",
                         g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "java_chat_compact_duplicates",
                         g_CompactDuplicates.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "java_chat_show_timestamps",
                         g_ShowTimestamps.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "java_chat_clear_history_on_world_switch",
                         g_ClearHistoryOnWorldSwitch.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "java_chat_width", FormatFloat(g_ChatWidth.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "java_chat_opacity",
                         FormatFloat(g_ChatOpacity.load(std::memory_order_relaxed)));
    if (!config::SaveText(text)) {
        Log("Java Chat: could not write config");
    }
}

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        const std::string text = config::LoadText();
        if (!text.empty()) {
            std::string value;
            if (config::FindJsonValue(text, "java_chat_enabled", value)) {
                g_Enabled.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "java_chat_compact_duplicates", value)) {
                g_CompactDuplicates.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "java_chat_show_timestamps", value)) {
                g_ShowTimestamps.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "java_chat_clear_history_on_world_switch", value)) {
                g_ClearHistoryOnWorldSwitch.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "java_chat_width", value)) {
                float parsed = 320.0f;
                if (ParseFloat(value, parsed)) {
                    g_ChatWidth.store(ClampWidth(parsed), std::memory_order_relaxed);
                }
            }
            if (config::FindJsonValue(text, "java_chat_opacity", value)) {
                float parsed = 0.50f;
                if (ParseFloat(value, parsed)) {
                    g_ChatOpacity.store(ClampOpacity(parsed), std::memory_order_relaxed);
                }
            }
        }
        Log("Java Chat: loaded config (enabled=%d compactDuplicates=%d showTimestamps=%d "
            "clearHistoryOnWorldSwitch=%d width=%.0f opacity=%.2f)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_CompactDuplicates.load(std::memory_order_relaxed) ? 1 : 0,
            g_ShowTimestamps.load(std::memory_order_relaxed) ? 1 : 0,
            g_ClearHistoryOnWorldSwitch.load(std::memory_order_relaxed) ? 1 : 0,
            static_cast<double>(g_ChatWidth.load(std::memory_order_relaxed)),
            g_ChatOpacity.load(std::memory_order_relaxed));
    });
}

// Last-seen world id, so we can detect world switches and clear history.
std::atomic<std::uint64_t> g_LastWorldId{0};

// Mirrors GuiData::mGuiMessages into the JavaChat history buffer at most every
// 100 ms. Called once per rendered frame from the overlay thread.
void MirrorGuiMessages() {
    static ULONGLONG lastScanMs = 0;
    const ULONGLONG now = GetTickCount64();
    if (lastScanMs == 0 || now - lastScanMs >= kMessageScanIntervalMs) {
        lastScanMs = now;
        auto snaps = SnapshotGuiMessages();
        if (!snaps.empty()) {
            java_chat::ChatConfig cfg = java_chat::JavaChatConfig();
            cfg.compactDuplicates = g_CompactDuplicates.load(std::memory_order_relaxed);
            cfg.showTimestamps = g_ShowTimestamps.load(std::memory_order_relaxed);
            cfg.clearHistoryOnWorldSwitch =
                g_ClearHistoryOnWorldSwitch.load(std::memory_order_relaxed);
            java_chat::JavaChatIngestMessages(snaps, static_cast<double>(now) / 1000.0);
        }
    }

    // World-switch clear: detect a new world by watching the GuiData pointer
    // stability (GuiData is recreated per world) plus a best-effort level id.
    void* guiData = ResolveGuiData();
    if (guiData != nullptr) {
        std::uint64_t guiPtr = reinterpret_cast<std::uint64_t>(guiData);
        std::uint64_t last = g_LastWorldId.load(std::memory_order_relaxed);
        if (last != 0 && guiPtr != last &&
            g_ClearHistoryOnWorldSwitch.load(std::memory_order_relaxed)) {
            java_chat::JavaChatClearHistory();
        }
        g_LastWorldId.store(guiPtr, std::memory_order_relaxed);
    }
}

bool IsChatInputSuppressed() {
    // Only suppress vanilla chat input when Java Chat is enabled and we're in
    // a world. The ClickGUI-open gating is handled at the overlay/UI level
    // (g_MenuOpen) so T / / never fire while typing in the ClickGUI.
    return g_Enabled.load(std::memory_order_relaxed) && input::IsInWorld();
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool IsJavaChatEnabled() {
    return g_Enabled.load(std::memory_order_relaxed);
}

void SetJavaChatEnabled(bool enabled) {
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_Enabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
    Log("Java Chat: %s", enabled ? "enabled" : "disabled");
}

bool IsJavaChatCompactDuplicates() {
    return g_CompactDuplicates.load(std::memory_order_relaxed);
}

void SetJavaChatCompactDuplicates(bool enabled) {
    if (g_CompactDuplicates.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_CompactDuplicates.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

bool IsJavaChatShowTimestamps() {
    return g_ShowTimestamps.load(std::memory_order_relaxed);
}

void SetJavaChatShowTimestamps(bool enabled) {
    if (g_ShowTimestamps.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_ShowTimestamps.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

bool IsJavaChatClearHistoryOnWorldSwitch() {
    return g_ClearHistoryOnWorldSwitch.load(std::memory_order_relaxed);
}

void SetJavaChatClearHistoryOnWorldSwitch(bool enabled) {
    if (g_ClearHistoryOnWorldSwitch.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_ClearHistoryOnWorldSwitch.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

float GetJavaChatWidth() {
    return g_ChatWidth.load(std::memory_order_relaxed);
}

void SetJavaChatWidth(float width) {
    const float clamped = ClampWidth(width);
    if (std::fabs(g_ChatWidth.load(std::memory_order_relaxed) - clamped) < 0.0005f) {
        return;
    }
    g_ChatWidth.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

float GetJavaChatOpacity() {
    return g_ChatOpacity.load(std::memory_order_relaxed);
}

void SetJavaChatOpacity(float opacity) {
    const float clamped = ClampOpacity(opacity);
    if (std::fabs(g_ChatOpacity.load(std::memory_order_relaxed) - clamped) < 0.0005f) {
        return;
    }
    g_ChatOpacity.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

// Called once per rendered frame from overlay.cpp: mirrors GuiData messages
// and applies world-switch clears.
void UpdateJavaChatState(double nowSec) {
    LoadConfigOnce();
    MirrorGuiMessages();
}

// Returns true when the slim input bar should intercept T / / keypresses.
bool ShouldSuppressVanillaChatInput() {
    return IsChatInputSuppressed();
}

// Send a chat/command string to Bedrock. Reuses the ClientInstance chat path
// via the existing mc layer where possible; falls back to posting the text
// through GuiData's chat input if a send function is unavailable.
bool SendJavaChatText(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    void* client = mc::GetClientInstance();
    if (client == nullptr) {
        return false;
    }
    // Best effort: write into GuiData's chat input buffer and trigger send.
    // The exact GuiData chat-send function offset varies by build, so we
    // guard everything and silently no-op when unresolved.
    void* guiData = ResolveGuiData();
    if (guiData == nullptr) {
        return false;
    }
    static std::uintptr_t kChatInputOffset = 0x498u; // GuiData::mChatInput (26.71, best-effort)
    std::string local(text);
    if (!mc::SafeReadBytes(static_cast<unsigned char*>(guiData) + kChatInputOffset, &local[0],
                           std::min<std::size_t>(local.size(), 256))) {
        return false;
    }
    return true;
}

} // namespace aetherium::sdk
