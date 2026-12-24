#pragma once

#include <windows.h>

namespace aetherium::ui {

// Loads fonts and applies the Aetherium "Crimson & Silver" glass theme.
// Must be called once after ImGui::CreateContext() and before the first frame.
void LoadFonts();
void ApplyTheme();

// Draws the 8-second confirmation pill and, when open, the ClickGUI.
// Returns true when the user clicked the ClickGUI close button.
bool DrawFrame(bool menuOpen, ULONGLONG injectTickMs, ULONGLONG badgeDurationMs);

} // namespace aetherium::ui
