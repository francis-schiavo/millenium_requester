/// @file
/// The Windows 2000 look: classic widget style, palette and font.
#pragma once

class QApplication;

namespace mr::ui {

/// Applies the Windows 2000 skin to `app`: the "Windows" widget style, the classic grey palette
/// (base `#d4d0c8`, highlight `#0a246a`) and a 9 pt Tahoma/Verdana/DejaVu Sans font.
void applyWin2000Skin(QApplication& app);

} // namespace mr::ui
