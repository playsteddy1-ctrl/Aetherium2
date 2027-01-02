// JavaChat CommandSuggestions port - Brigadier command syntax highlighter +
// input editor (Ctrl+A / Ctrl+Backspace / delete-previous-word / ghost suffix).
//
// Adapted from sh-ayu/JavaChat/src/core/CommandSuggestions.{h,cpp} (MIT License, 2026).

#include "sdk/java_chat/command_suggestions.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace aetherium::java_chat {
namespace {

bool isAsciiWs(char c) noexcept {
    return c == ' ' || c == '\t';
}

char toLowerAsciiChar(char c) noexcept {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

std::string toLowerAsciiString(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(toLowerAsciiChar(c));
    }
    return out;
}

bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (toLowerAsciiChar(a[i]) != toLowerAsciiChar(b[i])) return false;
    }
    return true;
}

bool startsWithIgnoreCaseAscii(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) return false;
    return equalsIgnoreCaseAscii(text.substr(0, prefix.size()), prefix);
}

std::string_view trimAsciiWs(std::string_view sv) noexcept {
    while (!sv.empty() && isAsciiWs(sv.front())) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && isAsciiWs(sv.back())) {
        sv.remove_suffix(1);
    }
    return sv;
}

struct SplitSegment {
    size_t start = 0;
    size_t len   = 0;
    bool   isWs  = false;
};

std::vector<SplitSegment> splitCommandBody(std::string_view body) {
    std::vector<SplitSegment> segs;
    size_t                    pos = 0;
    while (pos < body.size()) {
        if (isAsciiWs(body[pos])) {
            size_t start = pos;
            while (pos < body.size() && isAsciiWs(body[pos])) {
                ++pos;
            }
            segs.push_back({start, pos - start, true});
        } else {
            size_t start    = pos;
            bool   inQuotes = false;
            while (pos < body.size()) {
                char c = body[pos];
                if (inQuotes) {
                    if (c == '\\' && pos + 1 < body.size()) {
                        pos += 2;
                        continue;
                    }
                    if (c == '"') {
                        inQuotes = false;
                    }
                    ++pos;
                } else {
                    if (isAsciiWs(c)) break;
                    if (c == '"') inQuotes = true;
                    ++pos;
                }
            }
            segs.push_back({start, pos - start, false});
        }
    }
    return segs;
}

std::string_view normalizeSuggestionForActiveSpan(
    ActiveTokenSpan const& span,
    std::string_view       suggestionToken
) noexcept {
    if (span.isSlashCommand && span.argIndex == 0 && span.startByte == 1 && suggestionToken.starts_with('/')) {
        suggestionToken.remove_prefix(1);
    }
    return suggestionToken;
}

enum class WordCharClass {
    Whitespace,
    AsciiWord,
    Hiragana,
    Katakana,
    Kanji,
    Punctuation,
    OtherWord
};

bool isProlongedSoundMark(uint32_t cp) noexcept {
    return cp == 0x30FC;
}

WordCharClass classifyWordCodepoint(uint32_t cp) noexcept {
    if (cp == ' ' || cp == '\t' || cp == 0x3000) {
        return WordCharClass::Whitespace;
    }
    if ((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '_') {
        return WordCharClass::AsciiWord;
    }
    if (cp >= 0x3040 && cp <= 0x309F) {
        return WordCharClass::Hiragana;
    }
    if (cp == 0x30A0 || cp == 0x30FB || (cp >= 0x3001 && cp <= 0x303F)) {
        return WordCharClass::Punctuation;
    }
    if (cp >= 0x30A0 && cp <= 0x30FF) {
        return WordCharClass::Katakana;
    }
    if ((cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF)) {
        return WordCharClass::Kanji;
    }
    if ((cp < 0x80) || (cp >= 0xFF01 && cp <= 0xFF0F) || (cp >= 0xFF1A && cp <= 0xFF20)
        || (cp >= 0xFF3B && cp <= 0xFF40) || (cp >= 0xFF5B && cp <= 0xFF65)) {
        return WordCharClass::Punctuation;
    }
    return WordCharClass::OtherWord;
}

bool matchesWordTargetClass(WordCharClass target, uint32_t cp) noexcept {
    if ((target == WordCharClass::Hiragana || target == WordCharClass::Katakana) && isProlongedSoundMark(cp)) {
        return true;
    }
    return classifyWordCodepoint(cp) == target;
}

} // namespace

float chatInputHeight(float guiScale) noexcept {
    return std::max(8.0f, kInputBarHeight * guiScale);
}

float chatInputTextScale(float barHeight, float clipHeight) noexcept {
    const float kTargetTextHeight = 9.0f;
    const float scale = clipHeight > 0.0f ? barHeight / clipHeight : 1.0f;
    return std::clamp(scale * kTargetTextHeight / kInputBarHeight, 0.5f, 2.0f);
}

std::string extractSuggestionToken(std::string_view rawBedrockText) {
    std::string stripped = stripFormatting(rawBedrockText);
    for (char& c : stripped) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    std::string_view sv = trimAsciiWs(stripped);
    if (sv.empty()) return {};

    bool inQuotes = false;
    for (size_t i = 0; i < sv.size(); ++i) {
        char c = sv[i];
        if (inQuotes) {
            if (c == '\\' && i + 1 < sv.size()) {
                ++i;
                continue;
            }
            if (c == '"') {
                inQuotes = false;
            }
        } else {
            if (c == '"') {
                inQuotes = true;
            } else if (i + 3 <= sv.size() && sv.substr(i, 3) == " - ") {
                sv = sv.substr(0, i);
                break;
            }
        }
    }

    sv = trimAsciiWs(sv);
    if (sv.empty() || sv == "...") return {};
    return std::string(sv);
}

ActiveTokenSpan findActiveTokenSpan(std::string_view input) noexcept {
    if (input.empty()) return {};

    if (input.front() == '/') {
        size_t pos          = 1;
        int    argIndex     = 0;
        size_t lastTokStart = 1;
        int    lastArgIdx   = 0;
        bool   hasTok       = false;

        while (pos < input.size()) {
            while (pos < input.size() && isAsciiWs(input[pos])) {
                ++pos;
            }
            if (pos >= input.size()) {
                return ActiveTokenSpan{input.size(), input.size(), argIndex, true};
            }
            lastTokStart  = pos;
            lastArgIdx    = argIndex;
            hasTok        = true;
            bool inQuotes = false;
            while (pos < input.size()) {
                char c = input[pos];
                if (inQuotes) {
                    if (c == '\\' && pos + 1 < input.size()) {
                        pos += 2;
                        continue;
                    }
                    if (c == '"') inQuotes = false;
                    ++pos;
                } else {
                    if (isAsciiWs(c)) break;
                    if (c == '"') inQuotes = true;
                    ++pos;
                }
            }
            ++argIndex;
        }

        if (!hasTok) {
            return ActiveTokenSpan{1, 1, 0, true};
        }
        return ActiveTokenSpan{lastTokStart, input.size(), lastArgIdx, true};
    }

    // Plain message (e.g. @player mention): span starts after the last space/tab.
    size_t lastSpace = input.find_last_of(" \t");
    size_t start     = (lastSpace == std::string_view::npos) ? 0 : (lastSpace + 1);
    return ActiveTokenSpan{start, input.size(), 0, false};
}

size_t findSubTokenStart(
    std::string_view       input,
    ActiveTokenSpan const& span,
    std::string_view       suggestionToken
) noexcept {
    if (span.startByte >= span.endByte || span.endByte > input.size()) {
        return span.startByte;
    }
    std::string_view cur = input.substr(span.startByte, span.endByte - span.startByte);

    // Bedrock suggests a bare player name for "@name" in a plain message; keep the typed "@".
    if (!span.isSlashCommand && cur.starts_with('@') && !suggestionToken.starts_with('@')) {
        return span.startByte + 1;
    }

    auto hasSelectorDelim = [](std::string_view s) noexcept {
        return s.find_first_of("[{,=") != std::string_view::npos;
    };

    size_t lastSelectorPos = std::string_view::npos;
    size_t lastColonPos    = std::string_view::npos;
    bool   inQuotes        = false;
    for (size_t i = 0; i < cur.size(); ++i) {
        char const c = cur[i];
        if (inQuotes) {
            if (c == '\\' && i + 1 < cur.size()) {
                ++i;
                continue;
            }
            if (c == '"') {
                inQuotes = false;
            }
        } else {
            if (c == '"') {
                inQuotes = true;
            } else if (c == '[' || c == '{' || c == ',' || c == '=') {
                lastSelectorPos = i;
            } else if (c == ':') {
                lastColonPos = i;
            }
        }
    }

    if (lastSelectorPos != std::string_view::npos && !hasSelectorDelim(suggestionToken)) {
        return span.startByte + lastSelectorPos + 1;
    }

    if (lastColonPos != std::string_view::npos && suggestionToken.find(':') == std::string_view::npos) {
        return span.startByte + lastColonPos + 1;
    }

    return span.startByte;
}

std::string applySuggestionToInput(std::string_view input, std::string_view suggestionToken) {
    ActiveTokenSpan  span     = findActiveTokenSpan(input);
    std::string_view tok      = normalizeSuggestionForActiveSpan(span, suggestionToken);
    size_t           repStart = findSubTokenStart(input, span, tok);

    std::string out;
    out.reserve(repStart + tok.size() + (input.size() - span.endByte));
    out.append(input.substr(0, repStart));
    out.append(tok);
    out.append(input.substr(span.endByte));
    return out;
}

std::optional<std::string>
extractInsertedTextAfterSelectAll(std::string_view selectedBefore, std::string_view currentAfter) {
    if (selectedBefore.empty() || currentAfter.size() <= selectedBefore.size()) {
        return std::nullopt;
    }

    size_t posBefore = 0;
    size_t posAfter  = 0;
    while (posBefore < selectedBefore.size() && posAfter < currentAfter.size()) {
        size_t         nextBefore = posBefore;
        size_t         nextAfter  = posAfter;
        uint32_t const cpBefore   = nextUtf8Codepoint(selectedBefore, nextBefore);
        uint32_t const cpAfter    = nextUtf8Codepoint(currentAfter, nextAfter);
        if (cpBefore != cpAfter) {
            break;
        }
        if (selectedBefore.substr(posBefore, nextBefore - posBefore)
            != currentAfter.substr(posAfter, nextAfter - posAfter)) {
            break;
        }
        posBefore = nextBefore;
        posAfter  = nextAfter;
    }

    size_t const prefix = posBefore;
    size_t const delta  = currentAfter.size() - selectedBefore.size();
    if (prefix + delta > currentAfter.size()) {
        return std::nullopt;
    }
    if (currentAfter.substr(prefix + delta) != selectedBefore.substr(prefix)) {
        return std::nullopt;
    }
    return std::string(currentAfter.substr(prefix, delta));
}

WordDeleteResult deletePreviousWordUtf8(std::string_view text, int caretCodepoint) {
    struct CpSpan {
        size_t   byteStart;
        size_t   byteEnd;
        uint32_t cp;
    };
    std::vector<CpSpan> cps;
    cps.reserve(text.size());
    size_t pos = 0;
    while (pos < text.size()) {
        size_t const   start = pos;
        uint32_t const cp    = nextUtf8Codepoint(text, pos);
        cps.push_back({start, pos, cp});
    }

    size_t const caret = (caretCodepoint < 0 || static_cast<size_t>(caretCodepoint) >= cps.size())
                           ? cps.size()
                           : static_cast<size_t>(caretCodepoint);
    if (caret == 0) {
        return {std::string(text), 0, false};
    }

    size_t delStart = caret;
    while (delStart > 0 && classifyWordCodepoint(cps[delStart - 1].cp) == WordCharClass::Whitespace) {
        --delStart;
    }
    if (delStart > 0) {
        size_t probe = delStart;
        while (probe > 1 && isProlongedSoundMark(cps[probe - 1].cp)) {
            --probe;
        }
        WordCharClass targetClass = classifyWordCodepoint(cps[delStart - 1].cp);
        if (probe < delStart) {
            WordCharClass const probedClass = classifyWordCodepoint(cps[probe - 1].cp);
            if (probedClass == WordCharClass::Hiragana || probedClass == WordCharClass::Katakana) {
                targetClass = probedClass;
            }
        }
        while (delStart > 0 && matchesWordTargetClass(targetClass, cps[delStart - 1].cp)) {
            --delStart;
        }
        if (delStart == caret && delStart > 0) {
            --delStart;
        }
    }

    size_t const cutByte = (delStart < cps.size()) ? cps[delStart].byteStart : text.size();
    size_t const remByte = (caret < cps.size()) ? cps[caret].byteStart : text.size();

    std::string out;
    out.reserve(cutByte + (text.size() - remByte));
    out.append(text.substr(0, cutByte));
    if (remByte < text.size()) {
        out.append(text.substr(remByte));
    }
    return {std::move(out), static_cast<int>(delStart), true};
}

std::string sanitizeClipboardForChat(std::string_view raw, size_t maxCodepoints) {
    while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n')) {
        raw.remove_suffix(1);
    }

    std::string out;
    out.reserve(std::min<size_t>(raw.size(), maxCodepoints * 4));
    size_t pos        = 0;
    size_t emittedCps = 0;
    while (pos < raw.size() && emittedCps < maxCodepoints) {
        size_t const   start = pos;
        uint32_t const cp    = nextUtf8Codepoint(raw, pos);
        if (cp == '\r') {
            if (pos < raw.size() && raw[pos] == '\n') {
                ++pos;
            }
            out.push_back(' ');
            ++emittedCps;
        } else if (cp == '\n' || cp == '\t') {
            out.push_back(' ');
            ++emittedCps;
        } else if (cp < 0x20 || cp == 0x7F) {
            continue;
        } else if (cp == 0xFFFD && raw.substr(start, pos - start) != "\xEF\xBF\xBD") {
            continue;
        } else {
            out.append(raw.substr(start, pos - start));
            ++emittedCps;
        }
    }
    return out;
}

std::string computeInlineGhostSuffix(std::string_view input, std::string_view selectedToken) {
    if (input.empty() || selectedToken.empty()) return {};

    ActiveTokenSpan  span     = findActiveTokenSpan(input);
    std::string_view tok      = normalizeSuggestionForActiveSpan(span, selectedToken);
    if (tok.empty()) return {};

    size_t           repStart = findSubTokenStart(input, span, tok);
    std::string_view prefix   = input.substr(repStart, span.endByte - repStart);
    if (prefix.empty()) {
        return std::string(tok);
    }
    if (tok.size() > prefix.size() && startsWithIgnoreCaseAscii(tok, prefix)) {
        return std::string(tok.substr(prefix.size()));
    }
    return {};
}

std::string formatJavaCommandSyntax(
    std::string_view                input,
    std::vector<std::string> const& suggestionTokens,
    bool                            hasIntellisenseUsage,
    bool                            knownCommandValid
) {
    if (input.empty() || input.front() != '/' || input.find("\xC2\xA7") != std::string_view::npos) {
        return std::string(input);
    }

    std::string out;
    out.reserve(input.size() + 32);
    out.append("\xC2\xA7" "7/");

    std::string_view body = input.substr(1);
    if (body.empty()) {
        return out;
    }

    auto segs = splitCommandBody(body);
    int  cmdSegIdx = -1;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (!segs[i].isWs) {
            cmdSegIdx = static_cast<int>(i);
            break;
        }
    }
    if (cmdSegIdx < 0) {
        out.append(body);
        return out;
    }

    std::string_view cmdName = body.substr(segs[cmdSegIdx].start, segs[cmdSegIdx].len);
    bool const       hasArgsOrTrailingSpace = (static_cast<size_t>(cmdSegIdx + 1) < segs.size());

    bool cmdValid = false;
    if (!hasArgsOrTrailingSpace) {
        if (!suggestionTokens.empty()) {
            for (std::string const& s : suggestionTokens) {
                std::string_view sv = s;
                if (sv.starts_with('/')) sv.remove_prefix(1);
                if (equalsIgnoreCaseAscii(cmdName, sv)) {
                    cmdValid = true;
                    break;
                }
            }
        }
        if (!cmdValid) {
            if (knownCommandValid) {
                cmdValid = true;
            } else if (suggestionTokens.empty()) {
                cmdValid = hasIntellisenseUsage;
            }
        }
    } else {
        cmdValid = hasIntellisenseUsage || !suggestionTokens.empty() || knownCommandValid;
    }

    if (!cmdValid) {
        for (int i = 0; i < cmdSegIdx; ++i) {
            out.append(body.substr(segs[i].start, segs[i].len));
        }
        out.append("\xC2\xA7" "c");
        out.append(body.substr(segs[cmdSegIdx].start));
        return out;
    }

    static constexpr std::array<char, 5> kArgColors{'b', 'e', 'a', 'd', '6'};
    int                                  argOrdinal = 0;
    for (size_t i = 0; i < segs.size(); ++i) {
        std::string_view segSv = body.substr(segs[i].start, segs[i].len);
        if (segs[i].isWs || static_cast<int>(i) <= cmdSegIdx) {
            out.append(segSv);
        } else {
            char code = kArgColors[static_cast<size_t>(argOrdinal++) % kArgColors.size()];
            out.append("\xC2\xA7");
            out.push_back(code);
            out.append(segSv);
        }
    }
    return out;
}

void CommandSuggestionState::reset() noexcept {
    mLastInput.clear();
    mItems.clear();
    mSelectedIndex = 0;
    mScrollOffset  = 0;
    mLastRawItems.clear();
    mLastRawPrefix.clear();
    mLastRawArgIndex   = -1;
    mLastRawTokenStart = 0;
    mLastRawIsSlash    = false;
    mTabCycling        = false;
    mTabCycleBaseInput.clear();
    mTabCycleItems.clear();
    mTabCycleIndex = 0;
    mLastTabAppliedInput.clear();
}

void CommandSuggestionState::clearKnownCommands() noexcept {
    mKnownCommands.clear();
}

bool CommandSuggestionState::isKnownCommand(std::string_view input) const noexcept {
    if (input.empty() || input.front() != '/' || mKnownCommands.empty()) {
        return false;
    }
    try {
        std::string_view body = input.substr(1);
        auto             segs = splitCommandBody(body);
        for (auto const& seg : segs) {
            if (!seg.isWs) {
                std::string_view cmdName = body.substr(seg.start, seg.len);
                return mKnownCommands.contains(toLowerAsciiString(cmdName));
            }
        }
    } catch (...) {
    }
    return false;
}

void CommandSuggestionState::syncFromBedrock(
    std::string_view                currentInput,
    std::vector<std::string> const& rawAutoCompleteTexts,
    bool                            intellisensePending
) {
    if (mTabCycling && currentInput == mLastTabAppliedInput && !mTabCycleItems.empty()) {
        return;
    }

    mTabCycling = false;
    mTabCycleBaseInput.clear();
    mTabCycleItems.clear();
    mTabCycleIndex = 0;
    mLastTabAppliedInput.clear();

    std::vector<std::string> rawItems;
    if (!currentInput.empty() && !rawAutoCompleteTexts.empty()) {
        rawItems.reserve(rawAutoCompleteTexts.size());
        std::unordered_set<std::string> seen;
        seen.reserve(rawAutoCompleteTexts.size());
        for (std::string const& raw : rawAutoCompleteTexts) {
            std::string tok = extractSuggestionToken(raw);
            if (tok.empty()) continue;
            if (seen.insert(tok).second) {
                rawItems.push_back(std::move(tok));
            }
        }
    }

    ActiveTokenSpan const    curSpan        = findActiveTokenSpan(currentInput);
    bool const               rawChanged     = (rawItems != mLastRawItems);
    bool const               isStalePending = intellisensePending && !rawChanged && !mLastRawItems.empty();
    std::vector<std::string> newItems;

    if (!isStalePending) {
        mLastRawItems      = rawItems;
        mLastRawPrefix.assign(currentInput.substr(0, curSpan.startByte));
        mLastRawArgIndex   = curSpan.argIndex;
        mLastRawTokenStart = curSpan.startByte;
        mLastRawIsSlash    = curSpan.isSlashCommand;

        if (curSpan.isSlashCommand && curSpan.argIndex == 0 && mKnownCommands.size() < 2048) {
            for (std::string const& tok : mLastRawItems) {
                if (mKnownCommands.size() >= 2048) break;
                std::string_view sv = tok;
                if (sv.starts_with('/')) sv.remove_prefix(1);
                if (!sv.empty()) {
                    mKnownCommands.insert(toLowerAsciiString(sv));
                }
            }
        }

        newItems = std::move(rawItems);
    } else {
        bool const sameSlot = (curSpan.isSlashCommand == mLastRawIsSlash)
                           && (curSpan.argIndex == mLastRawArgIndex)
                           && (curSpan.startByte == mLastRawTokenStart)
                           && (currentInput.substr(0, curSpan.startByte) == mLastRawPrefix);
        if (sameSlot) {
            newItems.reserve(mLastRawItems.size());
            for (std::string const& item : mLastRawItems) {
                std::string_view norm     = normalizeSuggestionForActiveSpan(curSpan, item);
                size_t const     repStart = findSubTokenStart(currentInput, curSpan, norm);
                std::string_view prefix   = currentInput.substr(repStart, curSpan.endByte - repStart);
                if (prefix.empty() || startsWithIgnoreCaseAscii(norm, prefix)) {
                    newItems.push_back(item);
                }
            }
        }
    }

    bool const sameInput = (currentInput == mLastInput);
    if (!sameInput || newItems != mItems) {
        std::string prevSelected;
        if (mSelectedIndex >= 0 && mSelectedIndex < static_cast<int>(mItems.size())) {
            prevSelected = mItems[static_cast<size_t>(mSelectedIndex)];
        }

        mLastInput.assign(currentInput);
        mItems = std::move(newItems);

        if (mItems.empty()) {
            mSelectedIndex = 0;
            mScrollOffset  = 0;
        } else if (!prevSelected.empty()) {
            int found = 0;
            for (size_t i = 0; i < mItems.size(); ++i) {
                if (mItems[i] == prevSelected) {
                    found = static_cast<int>(i);
                    break;
                }
            }
            mSelectedIndex = found;
            clampState();
            ensureSelectedVisible();
        } else {
            mSelectedIndex = 0;
            mScrollOffset  = 0;
        }
    } else {
        clampState();
    }
}

std::string_view CommandSuggestionState::selectedToken() const noexcept {
    if (mSelectedIndex < 0 || mSelectedIndex >= static_cast<int>(mItems.size())) return {};
    return mItems[static_cast<size_t>(mSelectedIndex)];
}

void CommandSuggestionState::ensureSelectedVisible() noexcept {
    if (mItems.empty()) {
        mScrollOffset = 0;
        return;
    }
    int const count    = static_cast<int>(mItems.size());
    int const visCount = std::min(count, kMaxVisibleSuggestions);
    int const maxOff   = std::max(0, count - visCount);
    if (mSelectedIndex < mScrollOffset) {
        mScrollOffset = mSelectedIndex;
    } else if (mSelectedIndex >= mScrollOffset + visCount) {
        mScrollOffset = mSelectedIndex - visCount + 1;
    }
    mScrollOffset = std::clamp(mScrollOffset, 0, maxOff);
}

void CommandSuggestionState::clampState() noexcept {
    if (mItems.empty()) {
        mSelectedIndex = 0;
        mScrollOffset  = 0;
        return;
    }
    mSelectedIndex = std::clamp(mSelectedIndex, 0, static_cast<int>(mItems.size()) - 1);
    ensureSelectedVisible();
}

void CommandSuggestionState::moveSelection(int delta) noexcept {
    if (mItems.empty()) return;
    mSelectedIndex = std::clamp(mSelectedIndex + delta, 0, static_cast<int>(mItems.size()) - 1);
    ensureSelectedVisible();
}

bool CommandSuggestionState::setSelectedIndex(int idx) noexcept {
    if (mItems.empty()) return false;
    mSelectedIndex = std::clamp(idx, 0, static_cast<int>(mItems.size()) - 1);
    ensureSelectedVisible();
    return true;
}

void CommandSuggestionState::scrollByRows(int deltaRows) noexcept {
    if (mItems.empty()) return;
    mSelectedIndex = std::clamp(mSelectedIndex + deltaRows * kMaxVisibleSuggestions, 0,
                                static_cast<int>(mItems.size()) - 1);
    ensureSelectedVisible();
}

std::optional<SuggestionApplyResult> CommandSuggestionState::applyByTab(int direction) {
    if (mItems.empty()) return std::nullopt;

    int next = mSelectedIndex + direction;
    if (next < 0 || next >= static_cast<int>(mItems.size())) return std::nullopt;
    setSelectedIndex(next);

    std::string current = mLastInput;
    current = applySuggestionToInput(current, mItems[static_cast<size_t>(mSelectedIndex)]);
    mLastTabAppliedInput = current;
    mTabCycling          = true;
    mTabCycleBaseInput   = current;
    mTabCycleItems       = mItems;
    mTabCycleIndex       = mSelectedIndex;

    return SuggestionApplyResult{std::move(current), true};
}

std::optional<SuggestionApplyResult> CommandSuggestionState::applyByClick(int itemIndex) {
    if (mItems.empty() || itemIndex < 0 || itemIndex >= static_cast<int>(mItems.size())) {
        return std::nullopt;
    }
    setSelectedIndex(itemIndex);

    std::string current = mLastInput;
    current = applySuggestionToInput(current, mItems[static_cast<size_t>(itemIndex)]);
    return SuggestionApplyResult{std::move(current), true};
}

SuggestionPopupLayout CommandSuggestionState::buildLayout(
    float                screenW,
    float                screenH,
    float                inputTextOriginX,
    float                fontScale,
    TextMeasureFn const& measure,
    float                inputBarHeight
) const {
    SuggestionPopupLayout layout;
    if (mItems.empty()) return layout;

    int const count    = static_cast<int>(mItems.size());
    int const visCount = std::min(count, kMaxVisibleSuggestions);
    int const maxOff   = std::max(0, count - visCount);
    int off            = std::clamp(mScrollOffset, 0, maxOff);

    float const rowH  = kSuggestionRowHeight * fontScale;
    float const maxW  = std::min(320.0f * fontScale, screenW - inputTextOriginX - kPopupPadLeft - kPopupPadRight);
    float   popupW    = 0.0f;
    float   popupH    = rowH * static_cast<float>(visCount);
    layout.rows.clear();
    layout.rows.reserve(static_cast<size_t>(visCount));

    for (int i = off; i < off + visCount; ++i) {
        std::string const& item = mItems[static_cast<size_t>(i)];
        float const        tw   = measure ? measure(item) : estimateTextWidth(item, fontScale);
        popupW = std::max(popupW, tw + kPopupPadLeft + kPopupPadRight);
        SuggestionPopupRow row;
        row.itemIndex = i;
        row.text      = item;
        row.selected  = (i == mSelectedIndex);
        layout.rows.push_back(row);
    }
    popupW = std::min(popupW, maxW);

    float const popupX = inputTextOriginX - kPopupPadLeft;
    float const popupY = screenH - inputBarHeight - kInputBarBottomMargin - kPopupGapAboveInput - popupH;

    layout.popupRect = Rect{popupX, popupY, popupX + popupW, popupY + popupH};
    layout.visible   = true;
    for (size_t i = 0; i < layout.rows.size(); ++i) {
        float const y0 = popupY + static_cast<float>(i) * rowH;
        layout.rows[i].rect = Rect{popupX, y0, popupX + popupW, y0 + rowH};
    }
    layout.hasMoreAbove = off > 0;
    layout.hasMoreBelow = off + visCount < count;
    return layout;
}

std::optional<int> CommandSuggestionState::hitTestRow(SuggestionPopupLayout const& layout, float mx,
                                                       float my) noexcept {
    for (auto const& row : layout.rows) {
        if (row.rect.contains(mx, my)) {
            return row.itemIndex;
        }
    }
    return std::nullopt;
}

} // namespace aetherium::java_chat
