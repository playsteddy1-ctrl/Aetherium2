#pragma once

// JavaChat ChatFormatter port - § color-code parser, wrapping, URL extraction, search highlight.
//
// Adapted from sh-ayu/JavaChat/src/core/ChatFormatter.{h,cpp} (MIT License, 2026).

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include "sdk/java_chat/chat_history.h"
#include <string_view>
#include <utility>
#include <vector>

namespace aetherium::java_chat {

// Match a localized /locate success template formatted with the tokens below.
// Structure results omit Y. Use the relative coordinate ~ in that case.
inline constexpr std::string_view locateTokens[]{"{jc1}", "{jc2}", "{jc3}", "{jc4}", "{jc5}"};

// Decode one UTF-8 codepoint starting at `pos` and advance `pos`.
// Invalid byte sequences consume 1 byte and return U+FFFD.
uint32_t nextUtf8Codepoint(std::string_view s, size_t& pos) noexcept;

// True if `s` starts with a Bedrock section-sign (§, UTF-8 0xC2 0xA7) followed by a code char.
// When true, `seqLen` is set to the byte length of the formatting token (typically 3 bytes).
bool isSectionCodeAt(std::string_view s, size_t pos, size_t& seqLen, char& codeOut) noexcept;

// Remove all Bedrock § formatting codes and unsafe control characters (converting tabs to spaces).
std::string stripFormatting(std::string_view text);

// Case-insensitive (ASCII A-Z) UTF-8 substring check. Empty `needle` returns true.
bool containsIgnoreCaseAscii(std::string_view haystack, std::string_view needle) noexcept;

// Highlight every case-insensitive match of `query` inside `formattedText` with `§<highlightColorCode>`,
// restoring the original formatting state after each match so glyph metrics and `stripFormatting()` stay intact.
std::string highlightFormattedMatches(
    std::string_view formattedText,
    std::string_view query,
    char             highlightColorCode = 'e'
);

// Byte range [first, second) in the plain text.
using TextSpan = std::pair<size_t, size_t>;

// Color the ranges returned by `findSpans(plain)` (sorted, not overlapping) and restore the original formatting
// after each. Returns the text unchanged when there are none.
std::string highlightFormattedSpans(
    std::string_view                                               formattedText,
    std::function<std::vector<TextSpan>(std::string_view)> const& findSpans,
    char                                                           highlightColorCode = 'e'
);

struct UrlSpan {
    size_t      start = 0;
    size_t      end   = 0;
    std::string url;
};

// Extract all safe http:// or https:// URLs with byte spans in `plainText` (already stripped of § codes).
std::vector<UrlSpan> extractUrlsWithSpans(std::string_view plainText);

// Extract the first safe http:// or https:// URL from a chat line (after stripping § codes).
std::optional<std::string> extractFirstUrl(std::string_view text);

// Fallback text width estimation in GUI pixels (ignores § codes, handles ASCII + CJK/wide chars).
float estimateTextWidth(std::string_view text, float fontScale = 1.0f) noexcept;

// Track active Bedrock color/style state across lines so wrapped lines preserve formatting.
struct FormatState {
    char colorCode = 0; // '0'-'9', 'a'-'v', or 0 if default
    bool bold      = false;
    bool italic    = false;
    bool obf       = false;

    void        apply(char code) noexcept;
    std::string toPrefix() const;
};

// Wrap `text` into visual lines whose measured width does not exceed `maxWidth`.
// Preserves active § color/style codes across wrapped lines and honors explicit '\n'.
std::vector<std::string>
wrapFormattedText(std::string_view text, float maxWidth, TextMeasureFn const& measure);

// Match a localized /locate success template (Bedrock structure/biome locate messages)
// and extract the coordinate triple, e.g. "-100 ~ 23". Returns nullopt on mismatch.
std::optional<std::string> locateCoordinates(std::string_view message, std::string_view pattern, bool biome);

} // namespace aetherium::java_chat
