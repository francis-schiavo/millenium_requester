/// @file
/// Appearance preferences: the saved skin, the font override and the highlight limit; the app
/// icon.
#pragma once

#include <QString>
#include <cstddef>
#include <vector>

class QApplication;
class QIcon;
class QSettings;

namespace mr::ui {

struct Skin;

/// Settings key of the skin id (default "win2000").
inline constexpr auto kSkinKey = "ui/skin";
/// Settings key of the font family override ("" = the skin's font).
inline constexpr auto kFontFamilyKey = "ui/fontFamily";
/// Settings key of the font point size override (0 = the skin's size; else 6 to 24).
inline constexpr auto kFontSizeKey = "ui/fontSize";
/// Settings key of the highlight limit in MB (1 to 8, default 2).
inline constexpr auto kHighlightLimitKey = "ui/highlightLimitMb";

/// The application icon (16 to 256 px, from `packaging/icons/png`), for every window.
QIcon appIcon();

/// Applies the saved skin (falling back to win2000) and then the saved font override to `app`,
/// and publishes the highlight limit (see `currentHighlightLimit`). Returns the skin id used.
QString applyAppearance(QApplication& app, QSettings& settings, const std::vector<Skin>& skins);

/// The highlight / pretty-print limit in bytes from settings (clamped 1..8 MB).
std::size_t highlightLimitBytes(const QSettings& settings);

/// Publishes `highlightLimitBytes(settings)` as the limit `currentHighlightLimit` returns.
void applyHighlightLimit(QApplication& app, const QSettings& settings);

/// The limit last published by `applyHighlightLimit`; `core::kMaxPrettyPrintBytes` before that.
std::size_t currentHighlightLimit();

} // namespace mr::ui
