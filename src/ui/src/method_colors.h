/// @file
/// Method colours: the per-skin colours of the HTTP method words (private to mr_ui).
#pragma once

#include <QColor>
#include <QHash>
#include <QPalette>
#include <QString>
#include <cstdint>

namespace mr::ui::detail {

/// Item data role holding a request's method (`QString`) for the method-colouring delegate.
inline constexpr int kMethodRole = Qt::UserRole + 100;

/// The default method colours for `palette`: the light set when its `Base` has `lightnessF() >=
/// 0.5`, else the dark set. Keys are upper-case method names.
QHash<QString, QColor> defaultMethodColors(const QPalette& palette);

/// The colour of `method` in the active skin (the application property `mr.methodColors`, set by
/// `applySkin`). Matches without case; `DEL` is DELETE and `OPT` is OPTIONS. Invalid when there is
/// no application, no skin colours or no entry for the method. For the GUI thread only.
QColor methodColor(const QString& method);

/// The kinds of `{{...}}` placeholder that get their own colour.
enum class PlaceholderKind : std::uint8_t {
    Global,
    Collection,
    Environment,
    Local,
    Function,
    Unresolved
};

/// The default placeholder colours for `palette`: the light set when its `Base` has `lightnessF()
/// >= 0.5`, else the dark set. Keys: `global`, `collection`, `environment`, `local`, `function`,
/// `unresolved`.
QHash<QString, QColor> defaultPlaceholderColors(const QPalette& palette);

/// The colour of placeholders of `kind` in the active skin (the application property
/// `mr.placeholderColors`, set by `applySkin`). Without an application or an entry: the light
/// default. For the GUI thread only.
QColor placeholderColor(PlaceholderKind kind);

} // namespace mr::ui::detail
