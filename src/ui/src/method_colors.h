/// @file
/// Method colours: the per-skin colours of the HTTP method words (private to mr_ui).
#pragma once

#include <QColor>
#include <QHash>
#include <QPalette>
#include <QString>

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

} // namespace mr::ui::detail
