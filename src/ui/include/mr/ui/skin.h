/// @file
/// Skins: a manifest (`skin.json`), an optional Qt stylesheet and an editor theme. Four skins are
/// built in; users add more as folders in the skins directory of their config directory.
#pragma once

#include <QColor>
#include <QHash>
#include <QPalette>
#include <QString>
#include <QStringList>
#include <filesystem>
#include <vector>

class QApplication;

namespace mr::ui {

struct AppPaths;

/// A loaded skin.
struct Skin {
    /// Folder name; built-ins: win2000, modern-light, modern-dark, high-contrast.
    QString id;
    /// Manifest "name".
    QString name;
    /// Manifest "style": a `QStyleFactory` key.
    QString baseStyle;
    /// Palette built from the manifest's "palette" (unset roles keep Qt's defaults).
    QPalette palette;
    /// Contents of the stylesheet file, or empty.
    QString styleSheet;
    /// KSyntaxHighlighting theme name, or empty = pick by palette lightness.
    QString editorTheme;
    /// Font families the skin asks for (first available wins); empty = the system font.
    QStringList fontFamilies;
    /// Point size the skin asks for; 0 = the system size.
    int fontPointSize = 0;
    /// Colours of the HTTP method words, upper-case method name to colour; empty = no colours.
    QHash<QString, QColor> methodColors;
    /// Colours of the `{{...}}` placeholders by kind: keys `global`, `collection`, `environment`,
    /// `local`, `function` and `unresolved`; always all six after loading.
    QHash<QString, QColor> placeholderColors;
    /// True for the skins shipped inside the application.
    bool builtIn = false;
};

/// The four built-in skins in order: win2000, modern-light, modern-dark, high-contrast. Warnings
/// about a built-in manifest or stylesheet are appended to `warnings` (may be null); the tests
/// expect none.
std::vector<Skin> builtInSkins(QStringList* warnings = nullptr);

/// Built-ins first, then the valid skins found in `userSkinsDir` sorted by id. A user skin whose
/// id equals a built-in id gets the id `user-<id>`. Broken skins are skipped and a message is
/// appended to `warnings` (may be null). A missing directory is not an error. A user stylesheet is
/// checked: a rule with a `url()` outside the skin's folder is dropped, more than 2,000 rules mean
/// no stylesheet, and a syntax error adds a warning.
std::vector<Skin> loadSkins(const std::filesystem::path& userSkinsDir, QStringList* warnings);

/// The skin with `id`, or nullptr if absent.
const Skin* findSkin(const std::vector<Skin>& skins, const QString& id);

/// Applies `skin` to `app`: style (Fusion if unavailable), palette, font, stylesheet (empty
/// clears it) and stores the editor theme name in the application property `mr.editorTheme` and the
/// method colours in `mr.methodColors` and the placeholder colours in `mr.placeholderColors`.
void applySkin(QApplication& app, const Skin& skin);

/// Where user skins live: `paths.configDir / "skins"`.
std::filesystem::path userSkinsDir(const AppPaths& paths);

} // namespace mr::ui
