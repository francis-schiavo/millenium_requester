/// @file
/// Internal: colours `{{variable}}` placeholders in the URL field and the body editor and explains
/// them in tooltips.
#pragma once

#include "mr/core/environment.h"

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

/// The tooltip for the placeholder of `text` containing character index `index`, or an empty
/// string when `index` is not inside one. `base = https://x (Environment: Dev)`; secrets show
/// `••••••` and ", secret"; an unknown name gives `name: not defined`.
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
