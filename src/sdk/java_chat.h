#pragma once

// Java Chat (sh-ayu/JavaChat, MIT License, 2026) port integration for Aetherium
// Client. The standalone core logic lives in src/sdk/java_chat/; this header is
// the public SDK-facing API implemented in src/sdk/java_chat.cpp.
//
// Bedrock 26.71 GuiData::mGuiMessages mirroring + slim input bar interception.

#include <cstdint>
#include <string>
#include <string_view>

namespace aetherium::sdk {

bool IsJavaChatEnabled();
void SetJavaChatEnabled(bool enabled);

bool IsJavaChatCompactDuplicates();
void SetJavaChatCompactDuplicates(bool enabled);

bool IsJavaChatShowTimestamps();
void SetJavaChatShowTimestamps(bool enabled);

bool IsJavaChatClearHistoryOnWorldSwitch();
void SetJavaChatClearHistoryOnWorldSwitch(bool enabled);

float GetJavaChatWidth();
void SetJavaChatWidth(float width);

float GetJavaChatOpacity();
void SetJavaChatOpacity(float opacity);

// Called once per rendered frame from overlay.cpp: mirrors GuiData::mGuiMessages
// into the JavaChat history buffer and applies world-switch clears.
void UpdateJavaChatState(double nowSec);

// True when the slim bottom input bar should intercept T / / keypresses
// (Java Chat enabled, in-world, ClickGUI closed).
bool ShouldSuppressVanillaChatInput();

// Send a chat/command string to Bedrock. Best-effort; no-ops when the chat
// send path can't be resolved for this build.
bool SendJavaChatText(std::string_view text);

} // namespace aetherium::sdk
