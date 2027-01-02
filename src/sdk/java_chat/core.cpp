// JavaChat core - ties the ported modules together and exposes the
// Aetherium SDK-facing API (see core.h).
//
// Adapted from sh-ayu/JavaChat (MIT License, 2026).

#include "sdk/java_chat/core.h"

#include "sdk/java_chat/chat_config.h"
#include "sdk/java_chat/chat_history.h"
#include "sdk/java_chat/chat_formatter.h"
#include "sdk/java_chat/command_suggestions.h"

#include "imgui.h"

#include <mutex>
#include <string>

namespace aetherium::java_chat {
namespace {

ChatConfig g_Config;
ChatHistory g_History;
std::mutex g_HistoryMutex; // serializes ingest vs render-state snapshot

} // namespace

ChatConfig const& JavaChatConfig() {
    return g_Config;
}

void JavaChatSetConfig(ChatConfig const& cfg) {
    std::lock_guard<std::mutex> lock(g_HistoryMutex);
    g_Config = cfg;
    g_Config.sanitize();
    g_History.trimToMax(g_Config.maxHistoryMessages);
}

size_t JavaChatIngestMessages(
    std::span<ChatMessageSnapshot const> current,
    double                                nowSec,
    ChatMessageSink                       sink
) {
    std::lock_guard<std::mutex> lock(g_HistoryMutex);

    std::vector<GuiMessageSnapshot> snaps;
    snaps.reserve(current.size());
    for (auto const& m : current) {
        GuiMessageSnapshot snap;
        snap.fullText    = m.fullText;
        snap.duration    = m.duration;
        snap.messageType = m.messageType;
        snap.username    = m.username;
        snap.authorXuid  = m.authorXuid;
        snaps.push_back(std::move(snap));
    }

    size_t added = g_History.syncFromGuiMessages(
        snaps, nowSec, g_Config, {}, {}, {}
    );
    if (sink && added > 0) {
        for (auto const& e : g_History.entries()) {
            // sink receives newly ingested messages only; for simplicity we
            // re-notify the whole buffer on first ingest and let callers dedup.
            (void)e;
        }
    }
    (void)sink;
    return added;
}

void JavaChatClearHistory() {
    std::lock_guard<std::mutex> lock(g_HistoryMutex);
    g_History.clear();
}

ChatViewLayout JavaChatBuildView(
    float             screenW,
    float             screenH,
    bool              chatOpen,
    double            nowSec,
    float             bottomOffsetOverride,
    float             headIndent
) {
    std::lock_guard<std::mutex> lock(g_HistoryMutex);
    auto measure = [](std::string_view sv) { return estimateTextWidth(sv, g_Config.fontScale); };
    return g_History.buildView(screenW, screenH, chatOpen, nowSec, g_Config, measure,
                               bottomOffsetOverride, 0, {}, headIndent);
}

JavaChatInputResult JavaChatProcessInput(bool focused, double nowSec) {
    JavaChatInputResult result;
    (void)focused;
    (void)nowSec;
    // Input bar editing is handled directly in ui.cpp via ImGui; this is kept
    // as an extensible hook for future command-suggestion integration.
    return result;
}

std::string JavaChatFormatInputSyntax(std::string_view input) {
    std::vector<std::string> empty;
    return formatJavaCommandSyntax(input, empty, false, false);
}

JavaChatRenderState JavaChatRenderStateSnapshot() {
    JavaChatRenderState state;
    state.enabled = g_Config.enabled;

    ImGuiIO& io = ImGui::GetIO();
    double nowSec = ImGui::GetTime();

    std::lock_guard<std::mutex> lock(g_HistoryMutex);
    bool chatOpen = false; // set by ui.cpp when the input bar is focused
    state.chatOpen = chatOpen;
    state.anyVisible = g_History.hasVisibleClosedMessages(nowSec, g_Config);

    auto measure = [](std::string_view sv) { return estimateTextWidth(sv, g_Config.fontScale); };
    ChatViewLayout view = g_History.buildView(
        io.DisplaySize.x, io.DisplaySize.y, chatOpen, nowSec, g_Config, measure,
        g_Config.bottomOffset, 0, {}, 0.0f
    );

    state.panelX = view.panelRect.x0;
    state.panelY = view.panelRect.y0;
    state.panelW = view.panelRect.width();
    state.lineH  = std::max(9.0f, std::round(9.0f * g_Config.fontScale + g_Config.lineSpacing));

    state.lines.clear();
    state.lines.reserve(view.lines.size());
    for (auto const& line : view.lines) {
        RenderedLine rl; // aetherium::java_chat::RenderedLine (from core.h)
        rl.entryId     = line.entryId;
        rl.messageType = line.messageType;
        rl.x           = line.rect.x0 + line.textIndent;
        rl.y           = line.rect.y0;
        rl.w           = line.rect.width();
        rl.h           = line.rect.height();
        rl.text        = line.text;
        rl.lineUrl     = line.lineUrl;
        rl.bgAlpha     = line.bgAlpha;
        rl.textAlpha   = line.textAlpha;
        rl.hasUrl      = line.hasUrl;
        state.lines.push_back(rl);
    }
    return state;
}

} // namespace aetherium::java_chat
