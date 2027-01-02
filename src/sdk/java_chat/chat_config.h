#pragma once

// JavaChat ChatConfig port - JSON config load/save/sanitize.
//
// Adapted from sh-ayu/JavaChat/src/core/ChatConfig.{h,cpp} (MIT License, 2026).
// In Aetherium the config lives in %LOCALAPPDATA%\Aetherium\config.json under the
// flat `java_chat_*` keys, read/written through our existing config helper
// (src/config.{h,cpp}) instead of a dedicated config file.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aetherium::java_chat {

struct ChatConfig {
    int   version                   = 3;
    bool  enabled                   = true;
    bool  overrideServerChatUi      = true;
    float width                     = 320.0f;
    float closedHeight              = 90.0f;
    float openHeight                = 180.0f;
    float bottomOffset              = 40.0f;
    float leftOffset                = 2.0f;
    float fontScale                 = 1.0f;
    float lineSpacing               = 0.0f;
    float backgroundOpacity         = 0.50f;
    float textOpacity               = 1.0f;
    bool  textShadow                = true;
    float fadeDelaySec              = 9.0f;
    float fadeDurationSec           = 1.0f;
    int   maxHistoryMessages        = 500;
    int   scrollStepLines           = 3;
    bool  compactDuplicates         = true;
    bool  showTimestamps            = false;
    bool        clickToCopy               = true;
    bool        clickToOpenUrl            = true;
    bool        autoCloseOnSend           = true;
    bool        disableChatAnimations     = true;
    bool        keepHudVisibleInChat      = true;
    std::string font                      = "default";
    bool        clearHistoryOnWorldSwitch = true;
    bool        chatHeads                 = true;
    bool        highlightMentions = true;
    std::string chatFilter;
    bool        verboseLog                = false;

    ChatConfig();
    static ChatConfig Defaults();
    void sanitize() noexcept;
    std::string serialize() const;

    // Parse JSON text. Unknown keys are ignored; invalid field types fall back to defaults.
    // Returns false on malformed JSON (outWarning set when non-null).
    static bool parse(std::string_view jsonText, ChatConfig& outConfig, std::string* outWarning = nullptr,
                      bool* outMigrated = nullptr);
};

// Return true if `name` matches one of Bedrock's built-in font aliases/types (case-insensitive).
bool isBuiltinFontName(std::string_view name, std::string* canonicalOut = nullptr) noexcept;

} // namespace aetherium::java_chat
