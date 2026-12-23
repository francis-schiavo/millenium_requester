/// @file
/// Internal: colours `{{variable}}` placeholders in the URL field and the body editor and explains
/// them in tooltips.
#pragma once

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

/// Colour of a placeholder that resolves.
inline constexpr const char* kResolvedColour = "#000080";
/// Colour (and underline) of a placeholder that does not resolve.
inline constexpr const char* kUnresolvedColour = "#c00000";
/// Placeholders beyond this many in one text are not coloured (bounds the work on huge bodies).
inline constexpr int kMaxHighlightedPlaceholders = 5000;

/// One placeholder in `QString` (UTF-16) offsets, braces included.
struct VariableSpan {
    int start;
    int length;
    bool resolved;
    bool operator==(const VariableSpan&) const = default;
};

/// The placeholders of `text` and whether `lookup` defines each (at most
/// `kMaxHighlightedPlaceholders`).
std::vector<VariableSpan> variableSpans(const QString& text, const VariableLookup& lookup);

/// Like `variableSpans` for text already converted to UTF-8.
std::vector<VariableSpan> variableSpans(const QByteArray& utf8, const VariableLookup& lookup);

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
/// 200 characters ("…").
QString variableTooltip(const QString& text, int index, const VariableLookup& lookup);

/// Colours the placeholders of a line edit through input-method text formats and shows the
/// tooltips. Child of the line edit.
class UrlVariableHighlighter : public QObject {
    Q_OBJECT
  public:
    /// Attaches to `edit` (which owns this object) using `lookup` (called on every refresh).
    UrlVariableHighlighter(QLineEdit* edit, VariableLookup lookup);

    /// Recomputes the colours now (after the variables changed). Does not touch the text.
    void refresh();

    /// The spans currently applied.
    [[nodiscard]] const std::vector<VariableSpan>& spans() const { return spans_; }

  protected:
    /// Shows the tooltip of the placeholder under the pointer.
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    QLineEdit* edit_;
    VariableLookup lookup_;
    std::vector<VariableSpan> spans_;
    bool applying_ = false;
};

/// Colours the placeholders of a text editor through extra selections (recomputed at most every
/// 150 ms while typing, skipped for text above `core::kMaxPrettyPrintBytes`) and shows the
/// tooltips. Child of the editor.
class BodyVariableHighlighter : public QObject {
    Q_OBJECT
  public:
    /// Attaches to `editor` (which owns this object) using `lookup`.
    BodyVariableHighlighter(QPlainTextEdit* editor, VariableLookup lookup);

    /// Recomputes the colours now.
    void refresh();

  protected:
    /// Shows the tooltip of the placeholder under the pointer.
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    QPlainTextEdit* editor_;
    VariableLookup lookup_;
    QTimer* timer_;
};

} // namespace mr::ui
