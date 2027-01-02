// JavaChat ChatFormatter port - § color-code parser, wrapping, URL extraction, search highlight.
//
// Adapted from sh-ayu/JavaChat/src/core/ChatFormatter.{h,cpp} (MIT License, 2026).

#include "sdk/java_chat/chat_formatter.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aetherium::java_chat {
namespace {

bool isColorCode(char c) noexcept {
    char lo = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lo >= '0' && lo <= '9') return true;
    switch (lo) {
    case 'a': case 'b': case 'c': case 'd': case 'e': case 'f': case 'g':
    case 'h': case 'i': case 'j': case 'm': case 'n': case 'p': case 'q':
    case 's': case 't': case 'u': case 'v':
        return true;
    default:
        return false;
    }
    return false;
}

bool isWideCodepoint(uint32_t cp) noexcept {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF)
        || (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF)
        || (cp >= 0xFE10 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60)
        || (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x1F300 && cp <= 0x1FAFF)
        || (cp >= 0x20000 && cp <= 0x3FFFF);
}

bool isUrlChar(unsigned char c) noexcept {
    if (c <= 0x20 || c >= 0x7F) return false;
    switch (c) {
    case '"': case '\'': case '<': case '>': case '`': case '{': case '}': case '|': case '\\': case '^':
        return false;
    default:
        return true;
    }
}

void appendSection(std::string& out, char code) {
    out.push_back(static_cast<char>(0xC2));
    out.push_back(static_cast<char>(0xA7));
    out.push_back(code);
}

unsigned char foldAsciiByte(char ch) noexcept {
    unsigned char c = static_cast<unsigned char>(ch);
    if (c >= 'A' && c <= 'Z') {
        return static_cast<unsigned char>(c - 'A' + 'a');
    }
    return c;
}

} // namespace

uint32_t nextUtf8Codepoint(std::string_view s, size_t& pos) noexcept {
    if (pos >= s.size()) return 0;
    unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80) {
        ++pos;
        return b0;
    }
    size_t const rem = s.size() - pos;
    if ((b0 & 0xE0) == 0xC0 && rem >= 2) {
        unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        if ((b1 & 0xC0) == 0x80) {
            uint32_t cp = (uint32_t(b0 & 0x1F) << 6) | uint32_t(b1 & 0x3F);
            if (cp >= 0x80) {
                pos += 2;
                return cp;
            }
        }
    } else if ((b0 & 0xF0) == 0xE0 && rem >= 3) {
        unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
            uint32_t cp = (uint32_t(b0 & 0x0F) << 12) | (uint32_t(b1 & 0x3F) << 6) | uint32_t(b2 & 0x3F);
            if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                pos += 3;
                return cp;
            }
        }
    } else if ((b0 & 0xF8) == 0xF0 && rem >= 4) {
        unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
        unsigned char b3 = static_cast<unsigned char>(s[pos + 3]);
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
            uint32_t cp = (uint32_t(b0 & 0x07) << 18) | (uint32_t(b1 & 0x3F) << 12)
                        | (uint32_t(b2 & 0x3F) << 6) | uint32_t(b3 & 0x3F);
            if (cp >= 0x10000 && cp <= 0x10FFFF) {
                pos += 4;
                return cp;
            }
        }
    }
    ++pos;
    return 0xFFFD;
}

bool isSectionCodeAt(std::string_view s, size_t pos, size_t& seqLen, char& codeOut) noexcept {
    if (pos <= s.size() && s.size() - pos >= 3 && static_cast<unsigned char>(s[pos]) == 0xC2
        && static_cast<unsigned char>(s[pos + 1]) == 0xA7) {
        unsigned char const code = static_cast<unsigned char>(s[pos + 2]);
        if ((code >= '0' && code <= '9') || (code >= 'a' && code <= 'z') || (code >= 'A' && code <= 'Z')) {
            seqLen  = 3;
            codeOut = static_cast<char>(code);
            return true;
        }
    }
    return false;
}

void FormatState::apply(char code) noexcept {
    char lo = static_cast<char>(std::tolower(static_cast<unsigned char>(code)));
    if (lo == 'r') {
        *this = FormatState{};
    } else if (lo == 'k') {
        obf = true;
    } else if (lo == 'l') {
        bold = true;
    } else if (lo == 'o') {
        italic = true;
    } else if (isColorCode(lo)) {
        colorCode = lo;
        bold = italic = obf = false;
    }
}

std::string FormatState::toPrefix() const {
    std::string out;
    if (colorCode != 0) appendSection(out, colorCode);
    if (obf) appendSection(out, 'k');
    if (bold) appendSection(out, 'l');
    if (italic) appendSection(out, 'o');
    return out;
}

std::string stripFormatting(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        size_t seqLen = 0;
        char   code   = 0;
        if (isSectionCodeAt(text, i, seqLen, code)) {
            i += seqLen;
            continue;
        }
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '\r') {
            ++i;
            continue;
        }
        if (c == '\t') {
            out.push_back(' ');
            ++i;
            continue;
        }
        if (c < 0x20 && c != '\n') {
            ++i;
            continue;
        }
        out.push_back(text[i++]);
    }
    return out;
}

bool containsIgnoreCaseAscii(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;

    size_t const maxStart = haystack.size() - needle.size();
    for (size_t i = 0; i <= maxStart; ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (foldAsciiByte(haystack[i + j]) != foldAsciiByte(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

std::string highlightFormattedSpans(
    std::string_view                                               formattedText,
    std::function<std::vector<TextSpan>(std::string_view)> const& findSpans,
    char                                                           highlightColorCode
) {
    std::string              plain;
    plain.reserve(formattedText.size());
    std::vector<size_t>      rawIdx;
    rawIdx.reserve(formattedText.size());
    std::vector<FormatState> stateBeforeRaw(formattedText.size() + 1);

    FormatState curState;
    size_t      pos = 0;
    while (pos < formattedText.size()) {
        stateBeforeRaw[pos] = curState;
        size_t seqLen       = 0;
        char   code         = 0;
        if (isSectionCodeAt(formattedText, pos, seqLen, code)) {
            curState.apply(code);
            for (size_t k = 1; k < seqLen && (pos + k) <= formattedText.size(); ++k) {
                stateBeforeRaw[pos + k] = curState;
            }
            pos += seqLen;
            continue;
        }
        unsigned char c = static_cast<unsigned char>(formattedText[pos]);
        if (c == '\r' || (c < 0x20 && c != '\n' && c != '\t')) {
            ++pos;
            continue;
        }
        plain.push_back(c == '\t' ? ' ' : formattedText[pos]);
        rawIdx.push_back(pos);
        ++pos;
    }
    stateBeforeRaw[formattedText.size()] = curState;

    std::vector<TextSpan> const matches = findSpans(plain);
    if (matches.empty()) {
        return std::string(formattedText);
    }

    std::string out;
    out.reserve(formattedText.size() + matches.size() * 16);

    size_t rawCursor   = 0;
    size_t matchIdx    = 0;
    bool   inHighlight = false;

    for (size_t p = 0; p < plain.size(); ++p) {
        size_t const rawPos = rawIdx[p];
        if (!inHighlight && rawPos > rawCursor) {
            out.append(formattedText.substr(rawCursor, rawPos - rawCursor));
        }
        rawCursor = rawPos;

        if (!inHighlight && matchIdx < matches.size() && p == matches[matchIdx].first) {
            FormatState const& enterState = stateBeforeRaw[rawPos];
            appendSection(out, highlightColorCode);
            if (enterState.obf) appendSection(out, 'k');
            if (enterState.bold) appendSection(out, 'l');
            if (enterState.italic) appendSection(out, 'o');
            inHighlight = true;
        }

        out.push_back(formattedText[rawPos]);
        rawCursor = rawPos + 1;

        if (inHighlight && p + 1 == matches[matchIdx].second) {
            inHighlight = false;
            ++matchIdx;
            if (p + 1 < plain.size()) {
                appendSection(out, 'r');
                out.append(stateBeforeRaw[rawCursor].toPrefix());
            }
        }
    }

    if (rawCursor < formattedText.size()) {
        out.append(formattedText.substr(rawCursor));
    }
    return out;
}

std::string highlightFormattedMatches(
    std::string_view formattedText,
    std::string_view query,
    char             highlightColorCode
) {
    if (formattedText.empty() || query.empty()) {
        return std::string(formattedText);
    }
    return highlightFormattedSpans(
        formattedText,
        [query](std::string_view plain) {
            std::vector<TextSpan> matches;
            size_t                searchAt = 0;
            while (searchAt + query.size() <= plain.size()) {
                bool hit = true;
                for (size_t j = 0; j < query.size(); ++j) {
                    if (foldAsciiByte(plain[searchAt + j]) != foldAsciiByte(query[j])) {
                        hit = false;
                        break;
                    }
                }
                if (hit) {
                    matches.push_back({searchAt, searchAt + query.size()});
                    searchAt += query.size();
                } else {
                    ++searchAt;
                }
            }
            return matches;
        },
        highlightColorCode
    );
}

std::vector<UrlSpan> extractUrlsWithSpans(std::string_view clean) {
    std::vector<UrlSpan> out;
    size_t               pos = 0;
    while (pos < clean.size()) {
        size_t h1 = clean.find("https://", pos);
        size_t h2 = clean.find("http://", pos);
        size_t p  = std::min(h1, h2);
        if (p == std::string_view::npos) break;

        size_t end = p;
        while (end < clean.size() && isUrlChar(static_cast<unsigned char>(clean[end]))) {
            ++end;
        }
        std::string url(clean.substr(p, end - p));
        while (!url.empty()) {
            char back = url.back();
            bool trim = (back == '.' || back == ',' || back == ';' || back == ':' || back == '!' || back == '?');
            if (!trim && back == ')') {
                size_t opens  = static_cast<size_t>(std::count(url.begin(), url.end(), '('));
                size_t closes = static_cast<size_t>(std::count(url.begin(), url.end(), ')'));
                trim          = closes > opens;
            }
            if (!trim && back == ']') {
                size_t opens  = static_cast<size_t>(std::count(url.begin(), url.end(), '['));
                size_t closes = static_cast<size_t>(std::count(url.begin(), url.end(), ']'));
                trim          = closes > opens;
            }
            if (!trim) break;
            url.pop_back();
        }
        size_t           schemeEnd     = url.find("://");
        constexpr size_t kMaxUrlLength = 2048;
        if (schemeEnd != std::string::npos && url.size() > schemeEnd + 3 && url.size() <= kMaxUrlLength) {
            std::string_view rest      = std::string_view(url).substr(schemeEnd + 3);
            size_t const     pathStart = rest.find_first_of("/?#");
            std::string_view authority = (pathStart == std::string_view::npos) ? rest : rest.substr(0, pathStart);
            if (!authority.empty() && authority.find('@') == std::string_view::npos
                && authority.find('.') != std::string_view::npos && authority.front() != '.'
                && authority.back() != '.') {
                size_t const trimmedEnd = p + url.size();
                out.push_back(UrlSpan{p, trimmedEnd, std::move(url)});
            }
        }
        pos = std::max(end, p + 7);
    }
    return out;
}

std::optional<std::string> extractFirstUrl(std::string_view text) {
    std::string clean = stripFormatting(text);
    auto        urls  = extractUrlsWithSpans(clean);
    if (urls.empty()) return std::nullopt;
    return std::move(urls.front().url);
}

float estimateTextWidth(std::string_view text, float fontScale) noexcept {
    float  w = 0.0f;
    size_t i = 0;
    while (i < text.size()) {
        size_t seqLen = 0;
        char   code   = 0;
        if (isSectionCodeAt(text, i, seqLen, code)) {
            i += seqLen;
            continue;
        }
        uint32_t cp = nextUtf8Codepoint(text, i);
        if (cp == '\n' || cp == '\r') continue;
        if (cp == ' ' || cp == 'i' || cp == 'l' || cp == '!' || cp == '.' || cp == ',' || cp == ':' || cp == ';'
            || cp == '|') {
            w += 3.0f;
        } else if (cp == 't' || cp == 'I' || cp == '[' || cp == ']' || cp == '(' || cp == ')') {
            w += 4.0f;
        } else if (cp < 0x80) {
            w += 6.0f;
        } else if (isWideCodepoint(cp)) {
            w += 9.5f;
        } else {
            w += 6.5f;
        }
    }
    return w * fontScale;
}

std::vector<std::string>
wrapFormattedText(std::string_view text, float maxWidth, TextMeasureFn const& measure) {
    std::vector<std::string> lines;
    float const              limit = std::max(maxWidth, 24.0f);
    FormatState              state;

    size_t segStart = 0;
    while (segStart <= text.size()) {
        size_t nl  = text.find('\n', segStart);
        size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view seg = text.substr(segStart, end - segStart);
        if (!seg.empty() && seg.back() == '\r') seg.remove_suffix(1);

        if (seg.empty()) {
            lines.push_back(state.toPrefix());
        } else {
            struct Atom {
                size_t      start;
                size_t      len;
                bool        isSpace;
                FormatState stateAfter;
            };
            std::vector<Atom> atoms;
            FormatState       scanState = state;
            size_t            pos       = 0;
            while (pos < seg.size()) {
                size_t atomStart = pos;
                while (pos < seg.size()) {
                    size_t seqLen = 0;
                    char   code   = 0;
                    if (!isSectionCodeAt(seg, pos, seqLen, code)) break;
                    scanState.apply(code);
                    pos += seqLen;
                }
                if (pos >= seg.size()) {
                    if (!atoms.empty()) {
                        atoms.back().len        = pos - atoms.back().start;
                        atoms.back().stateAfter = scanState;
                    } else {
                        atoms.push_back({atomStart, pos - atomStart, false, scanState});
                    }
                    break;
                }
                uint32_t cp = nextUtf8Codepoint(seg, pos);
                bool     isSp = (cp == ' ' || cp == '\t');
                atoms.push_back({atomStart, pos - atomStart, isSp, scanState});
            }

            std::string currentLine       = state.toPrefix();
            FormatState currentLineState  = state;
            size_t      lastSpaceLineLen  = std::string::npos;
            size_t      lastSpaceAtomIdx  = std::string::npos;
            FormatState stateAtLastSpace  = state;
            size_t      lineStartAtomIdx  = 0;

            size_t idx = 0;
            while (idx < atoms.size()) {
                auto const&      a = atoms[idx];
                std::string_view chunk = seg.substr(a.start, a.len);

                if (idx == lineStartAtomIdx && lineStartAtomIdx > 0 && a.isSpace) {
                    currentLineState = a.stateAfter;
                    currentLine      = currentLineState.toPrefix();
                    ++idx;
                    lineStartAtomIdx = idx;
                    continue;
                }

                std::string candidate = currentLine;
                candidate.append(chunk);
                float w = measure ? measure(candidate) : estimateTextWidth(candidate, 1.0f);

                if (w <= limit || idx == lineStartAtomIdx) {
                    currentLine      = std::move(candidate);
                    currentLineState = a.stateAfter;
                    if (a.isSpace) {
                        lastSpaceLineLen = currentLine.size() - chunk.size();
                        lastSpaceAtomIdx = idx;
                        stateAtLastSpace = a.stateAfter;
                    }
                    ++idx;
                } else {
                    if (lastSpaceLineLen != std::string::npos && lastSpaceAtomIdx >= lineStartAtomIdx) {
                        lines.push_back(currentLine.substr(0, lastSpaceLineLen));
                        currentLineState = stateAtLastSpace;
                        idx              = lastSpaceAtomIdx + 1;
                    } else {
                        lines.push_back(currentLine);
                    }
                    currentLine      = currentLineState.toPrefix();
                    lineStartAtomIdx = idx;
                    lastSpaceLineLen = std::string::npos;
                    lastSpaceAtomIdx = std::string::npos;
                }
            }
            if (!currentLine.empty() || lines.empty()) {
                lines.push_back(currentLine);
            }
            state = currentLineState;
        }

        if (nl == std::string_view::npos) break;
        segStart = nl + 1;
    }

    if (lines.empty()) lines.emplace_back();
    return lines;
}

std::optional<std::string> locateCoordinates(std::string_view message, std::string_view pattern, bool biome) {
    if (message.empty() || message.find_first_of("\r\n") != message.npos) return std::nullopt;
    std::string_view parts[6];
    int const count = biome ? 5 : 4;
    for (int i = 0; i < count; ++i) {
        auto pos = pattern.find(locateTokens[i]);
        if (pos == pattern.npos) return std::nullopt;
        parts[i] = pattern.substr(0, pos);
        pattern.remove_prefix(pos + locateTokens[i].size());
    }
    parts[count] = pattern;
    if (!message.starts_with(parts[0]) || parts[1].empty()) return std::nullopt;
    message.remove_prefix(parts[0].size());
    auto endName = message.find(parts[1]);
    if (endName == message.npos || endName == 0) return std::nullopt;
    message.remove_prefix(endName + parts[1].size());

    std::string result;
    for (int i = 2; i <= count; ++i) {
        int number{};
        auto const [end, error] = std::from_chars(message.data(), message.data() + message.size(), number);
        if (error != std::errc{}) return std::nullopt;
        if (i == count) {
            if (number < 0) return std::nullopt;
        } else {
            if (i > 2) result += biome ? " " : " ~ ";
            result += std::to_string(number);
        }
        message.remove_prefix(static_cast<size_t>(end - message.data()));
        if (!message.starts_with(parts[i])) return std::nullopt;
        message.remove_prefix(parts[i].size());
    }
    if (!message.empty()) return std::nullopt;
    return result;
}

} // namespace aetherium::java_chat
