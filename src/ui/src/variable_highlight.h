/// @file
/// Internal: colours `{{variable}}` and `{{Function}}` placeholders in the URL field and the body
/// editor by kind (skin colours) and explains them in tooltips.
#pragma once

#include "method_colors.h"
#include "mr/core/environment.h"

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

class QLineEdit;
class QPlainTextEdit;
class QPoint;
class QTextCharFormat;
class QTimer;

namespace mr::ui {

/// Finds the value (and scope) a variable resolves to; empty result means it is not defined.
using VariableLookup = std::function<std::optional<core::VariableSource>(std::string_view)>;

/// Lists every variable in scope (see `core::listVariables`); secrets come without their value.
using VariableLister = std::function<std::vector<core::NamedVariable>()>;

/// The answer of a `VariableLookup` for a secret declared in a scope that applies but without a
/// value on this machine (secret, no scope): it does not resolve.
inline bool isMissingSecret(const core::VariableSource& source) {
    return source.secret && source.scope.empty();
}

/// The kind of a variable that `source` describes (a `VariableLookup` answer): `Local` for a
/// current value no scope declares (`" (local only)"`), else the scope `describeVariable` names
/// (`Globals`, `Collection`, `Environment: <name>`); a missing secret is `Unresolved`.
detail::PlaceholderKind placeholderKind(const core::VariableSource& source);
/// Whether a field takes functions. In a field that refuses them (the OAuth 2.0 fields) every
/// function placeholder is `Unresolved` and its tooltip is the refusal Send gives
/// (`detail::oauth2FunctionsRefusal`).
enum class FunctionUse { Allowed, Refused };

/// Placeholders beyond this many in one text are not coloured (bounds the work on huge bodies).
inline constexpr int kMaxHighlightedPlaceholders = 5000;

/// One placeholder in `QString` (UTF-16) offsets, braces included.
struct VariableSpan {
    int start;
    int length;
    /// True when the placeholder resolves (`kind` is not `Unresolved`).
    bool resolved;
    /// What the placeholder is: a variable of a scope, a function, or unresolved (an undefined
    /// variable, a missing secret, or a function call that can never work).
    detail::PlaceholderKind kind;
    bool operator==(const VariableSpan&) const = default;
};

/// The placeholders of `text` with their kind (at most `kMaxHighlightedPlaceholders`). Variables
/// are looked up with `lookup`; function calls (`core::isFunctionName`) are `Function` when
/// `core::checkFunctionCall` finds nothing wrong, else `Unresolved`.
std::vector<VariableSpan> variableSpans(const QString& text, const VariableLookup& lookup);

/// Like `variableSpans` for text already converted to UTF-8.
std::vector<VariableSpan> variableSpans(const QByteArray& utf8, const VariableLookup& lookup);

/// Like `variableSpans`; with `FunctionUse::Refused` every function placeholder is `Unresolved`.
std::vector<VariableSpan> variableSpans(const QByteArray& utf8, const VariableLookup& lookup,
                                        FunctionUse functions);

/// The index of the character under the point `x` of a text widget, given `boundaryAt` (the
/// character boundary nearest to a horizontal pixel position, like `cursorPositionAt`) and the
/// advance in pixels of character `c`. A pointer in the left half of a character gives that
/// character, not the next boundary.
int characterUnder(int x, const std::function<int(int)>& boundaryAt,
                   const std::function<int(int)>& advanceOf);

/// The tooltip for the placeholder of `text` containing character index `index`, or an empty
/// string when `index` is not inside one. Plain text: `base = https://x (Environment: Dev)`;
/// secrets show `••••••` and ", secret"; a secret without value gives `name: secret, no value on
/// this machine`; an unknown name gives `name: not defined`. Values are cut at the first line and
/// 200 characters ("…"). A function call gives `<signature>: <description> (function)`, or the
/// reason of `core::checkFunctionCall` when it can never work.
QString variableTooltip(const QString& text, int index, const VariableLookup& lookup);

/// Like `variableTooltip`; with `maskValues` every value shows as `••••••` (a masked field), while
/// a secret without value still says `no value on this machine`.
QString variableTooltip(const QString& text, int index, const VariableLookup& lookup,
                        bool maskValues);

/// Like `variableTooltip`; with `FunctionUse::Refused` a function placeholder gives
/// `OAuth 2.0 fields cannot use functions: {{<text>}}` (`detail::oauth2FunctionsRefusal`).
QString variableTooltip(const QString& text, int index, const VariableLookup& lookup,
                        bool maskValues, FunctionUse functions);

/// Shows the tooltip of the placeholder of `text` at character `index` at `globalPos` (see
/// `variableTooltip`) and returns true; hides any tooltip and returns false when there is none.
bool showVariableTooltip(const QString& text, int index, const VariableLookup& lookup,
                         bool maskValues, FunctionUse functions, const QPoint& globalPos);

/// The text format of a placeholder of `kind`: `detail::placeholderColor(kind)` (the active
/// skin's colour), underlined for `Unresolved` (which includes function calls that can never
/// work).
QTextCharFormat variableFormat(detail::PlaceholderKind kind);

/// Colours the placeholders of a line edit through input-method text formats (again after a skin
/// switch) and shows the tooltips. Child of the line edit.
class UrlVariableHighlighter : public QObject {
    Q_OBJECT
  public:
    /// Attaches to `edit` (which owns this object) using `lookup` (called on every refresh).
    UrlVariableHighlighter(QLineEdit* edit, VariableLookup lookup);

    /// Recomputes the colours now (after the variables changed). Does not touch the text.
    void refresh();

    /// The spans currently applied.
    [[nodiscard]] const std::vector<VariableSpan>& spans() const { return spans_; }

    /// While `masked` returns true, the tooltips show every value as `••••••`.
    void setMaskValues(std::function<bool()> masked);

    /// Sets whether the field takes functions (see `FunctionUse`) and recolours.
    void setFunctionUse(FunctionUse functions);

  protected:
    /// Shows the tooltip of the placeholder under the pointer; recolours after a skin switch.
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    QLineEdit* edit_;
    VariableLookup lookup_;
    std::function<bool()> masked_;
    FunctionUse functions_ = FunctionUse::Allowed;
    std::vector<VariableSpan> spans_;
    bool applying_ = false;
};

/// Colours the placeholders of a text editor through extra selections (recomputed at most every
/// 150 ms while typing and after a skin switch, skipped for text above the highlight limit) and
/// shows the tooltips. Child of the editor.
class BodyVariableHighlighter : public QObject {
    Q_OBJECT
  public:
    /// Attaches to `editor` (which owns this object) using `lookup`.
    BodyVariableHighlighter(QPlainTextEdit* editor, VariableLookup lookup);

    /// Recomputes the colours now.
    void refresh();

  protected:
    /// Shows the tooltip of the placeholder under the pointer; recolours after a skin switch.
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    QPlainTextEdit* editor_;
    VariableLookup lookup_;
    QTimer* timer_;
};

} // namespace mr::ui
