#include "variable_highlight.h"

#include "method_colors.h"
#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/core/variables.h"
#include "mr/ui/appearance.h"
#include "send_pipeline.h"

#include <QCoreApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QInputMethodEvent>
#include <QLatin1Char>
#include <QLineEdit>
#include <QList>
#include <QObject>
#include <QPlainTextEdit>
#include <QTextCharFormat>
#include <QTextEdit>
#include <QTimer>
#include <QToolTip>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

constexpr int kDebounceMs = 150;
constexpr int kMaxTooltipValue = 200;

/// Converts increasing UTF-8 byte offsets of `utf8` to UTF-16 offsets.
class OffsetWalker {
  public:
    explicit OffsetWalker(const QByteArray& utf8) : utf8_(utf8) {}

    /// UTF-16 offset of byte `offset`; calls must not go backwards.
    int at(std::size_t offset) {
        for (; byte_ < offset; ++byte_) {
            const auto b = static_cast<unsigned char>(utf8_.at(static_cast<qsizetype>(byte_)));
            if ((b & 0xC0U) != 0x80U) {
                index_ += b >= 0xF0U ? 2 : 1;
            }
        }
        return index_;
    }

  private:
    const QByteArray& utf8_;
    std::size_t byte_ = 0;
    int index_ = 0;
};

/// The tooltip of a function call: its signature and description, or why it can never work.
QString describeFunction(const std::string& text) {
    const std::string reason = core::checkFunctionCall(text);
    if (!reason.empty()) {
        return QString::fromStdString(reason);
    }
    const std::optional<core::FunctionCall> call = core::parseFunctionCall(text);
    for (const core::FunctionInfo& info : core::functionList()) {
        if (call && call->name == info.name) {
            return QString::fromStdString(info.signature) + ": " +
                   QString::fromStdString(info.description) + " (function)";
        }
    }
    return QString::fromStdString(core::shownFunctionText(text)) + " (function)";
}

QString describe(const core::Placeholder& placeholder, const VariableLookup& lookup,
                 bool maskValues, FunctionUse functions) {
    if (core::isFunctionName(placeholder.name)) {
        return functions == FunctionUse::Refused ? detail::oauth2FunctionsRefusal(placeholder.name)
                                                 : describeFunction(placeholder.name);
    }
    const QString name = QString::fromStdString(placeholder.name);
    const std::optional<core::VariableSource> source = lookup(placeholder.name);
    if (!source) {
        return name + ": not defined";
    }
    if (isMissingSecret(*source)) {
        return name + ": secret, no value on this machine";
    }
    const QString scope = QString::fromStdString(source->scope);
    if (source->secret) {
        return name + " = \u2022\u2022\u2022\u2022\u2022\u2022 (" + scope + ", secret)";
    }
    if (maskValues) {
        return name + " = \u2022\u2022\u2022\u2022\u2022\u2022 (" + scope + ")";
    }
    QString value = QString::fromStdString(source->value);
    // The first line only; `\r` alone is a line break too.
    qsizetype lineEnd = 0;
    while (lineEnd < value.size() && value.at(lineEnd) != QLatin1Char('\n') &&
           value.at(lineEnd) != QLatin1Char('\r')) {
        ++lineEnd;
    }
    bool cut = false;
    if (lineEnd < value.size()) {
        value.truncate(lineEnd);
        cut = true;
    }
    // At most kMaxTooltipValue characters; a surrogate pair is never split.
    qsizetype end = 0;
    for (int shown = 0; end < value.size(); ++shown) {
        if (shown == kMaxTooltipValue) {
            value.truncate(end);
            cut = true;
            break;
        }
        end += QChar::isHighSurrogate(value.at(end).unicode()) && end + 1 < value.size() &&
                       QChar::isLowSurrogate(value.at(end + 1).unicode())
                   ? 2
                   : 1;
    }
    return name + " = " + value + (cut ? QString::fromUtf8("\u2026") : QString()) + " (" + scope +
           ")";
}

} // namespace

detail::PlaceholderKind placeholderKind(const core::VariableSource& source) {
    using detail::PlaceholderKind;
    if (isMissingSecret(source)) {
        return PlaceholderKind::Unresolved;
    }
    const std::string_view scope = source.scope;
    if (scope.ends_with(" (local only)")) {
        return PlaceholderKind::Local;
    }
    if (scope == "Globals") {
        return PlaceholderKind::Global;
    }
    if (scope == "Collection") {
        return PlaceholderKind::Collection;
    }
    // `Environment: <name>`; every other scope label is an environment too (as in `scopeValues`).
    return PlaceholderKind::Environment;
}

QTextCharFormat variableFormat(detail::PlaceholderKind kind) {
    QTextCharFormat format;
    format.setForeground(detail::placeholderColor(kind));
    if (kind == detail::PlaceholderKind::Unresolved) {
        format.setFontUnderline(true);
    }
    return format;
}

bool showVariableTooltip(const QString& text, int index, const VariableLookup& lookup,
                         bool maskValues, FunctionUse functions, const QPoint& globalPos) {
    const QString tip = variableTooltip(text, index, lookup, maskValues, functions);
    if (tip.isEmpty()) {
        QToolTip::hideText();
        return false;
    }
    // Rich text with everything escaped: shown literally, never interpreted as markup.
    QToolTip::showText(globalPos, "<p style='white-space:pre'>" + tip.toHtmlEscaped() + "</p>");
    return true;
}

std::vector<VariableSpan> variableSpans(const QString& text, const VariableLookup& lookup) {
    return variableSpans(text.toUtf8(), lookup);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the two callbacks differ in name only
int characterUnder(int x, const std::function<int(int)>& boundaryAt,
                   const std::function<int(int)>& advanceOf) {
    constexpr int kScan = 64;
    const int index = boundaryAt(x);
    if (index <= 0) {
        return index;
    }
    // Walk left to where the nearest boundary changes: the middle of character index - 1. The
    // boundary `index` itself lies half a character further right.
    for (int step = 1; step <= kScan; ++step) {
        if (boundaryAt(x - step) != index) {
            const int boundaryX = x - step + 1 + advanceOf(index - 1) / 2;
            return x < boundaryX ? index - 1 : index;
        }
    }
    return index;
}

std::vector<VariableSpan> variableSpans(const QByteArray& utf8, const VariableLookup& lookup) {
    return variableSpans(utf8, lookup, FunctionUse::Allowed);
}

std::vector<VariableSpan> variableSpans(const QByteArray& utf8, const VariableLookup& lookup,
                                        FunctionUse functions) {
    std::vector<VariableSpan> spans;
    OffsetWalker walker(utf8);
    for (const core::Placeholder& p : core::findPlaceholders(
             std::string_view(utf8.constData(), static_cast<size_t>(utf8.size())))) {
        if (static_cast<int>(spans.size()) >= kMaxHighlightedPlaceholders) {
            break;
        }
        const int start = walker.at(p.begin);
        const int end = walker.at(p.end);
        detail::PlaceholderKind kind = detail::PlaceholderKind::Unresolved;
        if (core::isFunctionName(p.name)) {
            if (functions == FunctionUse::Allowed && core::checkFunctionCall(p.name).empty()) {
                kind = detail::PlaceholderKind::Function;
            }
        } else if (const std::optional<core::VariableSource> source = lookup(p.name)) {
            kind = placeholderKind(*source);
        }
        spans.push_back({.start = start,
                         .length = end - start,
                         .resolved = kind != detail::PlaceholderKind::Unresolved,
                         .kind = kind});
    }
    return spans;
}

QString variableTooltip(const QString& text, int index, const VariableLookup& lookup) {
    return variableTooltip(text, index, lookup, false);
}

QString variableTooltip(const QString& text, int index, const VariableLookup& lookup,
                        bool maskValues) {
    return variableTooltip(text, index, lookup, maskValues, FunctionUse::Allowed);
}

QString variableTooltip(const QString& text, int index, const VariableLookup& lookup,
                        bool maskValues, FunctionUse functions) {
    const QByteArray utf8 = text.toUtf8();
    OffsetWalker walker(utf8);
    for (const core::Placeholder& p : core::findPlaceholders(
             std::string_view(utf8.constData(), static_cast<size_t>(utf8.size())))) {
        const int start = walker.at(p.begin);
        const int end = walker.at(p.end);
        if (index >= start && index < end) {
            return describe(p, lookup, maskValues, functions);
        }
        if (start > index) {
            break;
        }
    }
    return {};
}

UrlVariableHighlighter::UrlVariableHighlighter(QLineEdit* edit, VariableLookup lookup)
    : QObject(edit), edit_(edit), lookup_(std::move(lookup)) {
    edit_->installEventFilter(this);
    connect(edit_, &QLineEdit::textChanged, this, [this] { refresh(); });
    refresh();
}

void UrlVariableHighlighter::refresh() {
    if (applying_) {
        return;
    }
    applying_ = true;
    spans_ = variableSpans(edit_->text().toUtf8(), lookup_, functions_);
    // Attribute starts are relative to the cursor; the event carries no text to commit.
    const int cursor = edit_->cursorPosition();
    QList<QInputMethodEvent::Attribute> attributes;
    attributes.reserve(static_cast<qsizetype>(spans_.size()));
    for (const VariableSpan& span : spans_) {
        attributes.append(QInputMethodEvent::Attribute(QInputMethodEvent::TextFormat,
                                                       span.start - cursor, span.length,
                                                       variableFormat(span.kind)));
    }
    QInputMethodEvent event(QString(), attributes);
    QCoreApplication::sendEvent(edit_, &event);
    applying_ = false;
}

void UrlVariableHighlighter::setMaskValues(std::function<bool()> masked) {
    masked_ = std::move(masked);
}

void UrlVariableHighlighter::setFunctionUse(FunctionUse functions) {
    functions_ = functions;
    refresh();
}

namespace {

/// True for the events a skin switch sends: the placeholder colours may have changed.
bool isPaletteChange(const QEvent* event) {
    return event->type() == QEvent::PaletteChange ||
           event->type() == QEvent::ApplicationPaletteChange;
}

} // namespace

bool UrlVariableHighlighter::eventFilter(QObject* watched, QEvent* event) {
    if (watched == edit_ && isPaletteChange(event)) {
        refresh();
    }
    if (watched == edit_ && event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        const QString text = edit_->text();
        const QFontMetrics metrics = edit_->fontMetrics();
        const int y = help->pos().y();
        const int index = characterUnder(
            help->pos().x(), [&](int x) { return edit_->cursorPositionAt(QPoint(x, y)); },
            [&](int c) { return metrics.horizontalAdvance(text.at(c)); });
        return showVariableTooltip(text, index, lookup_, masked_ && masked_(), functions_,
                                   help->globalPos());
    }
    return QObject::eventFilter(watched, event);
}

BodyVariableHighlighter::BodyVariableHighlighter(QPlainTextEdit* editor, VariableLookup lookup)
    : QObject(editor), editor_(editor), lookup_(std::move(lookup)), timer_(new QTimer(this)) {
    timer_->setSingleShot(true);
    timer_->setInterval(kDebounceMs);
    connect(timer_, &QTimer::timeout, this, [this] { refresh(); });
    connect(editor_, &QPlainTextEdit::textChanged, timer_, qOverload<>(&QTimer::start));
    editor_->viewport()->installEventFilter(this);
    editor_->installEventFilter(this); // skin switches
    refresh();
}

void BodyVariableHighlighter::refresh() {
    timer_->stop();
    // Cheap size test first: the document counts UTF-16 units, a unit is 1 to 3 UTF-8 bytes.
    const qsizetype units = editor_->document()->characterCount();
    const auto limit = static_cast<qsizetype>(currentHighlightLimit());
    if (units > limit) {
        editor_->setExtraSelections({});
        return;
    }
    const QString text = editor_->toPlainText();
    const QByteArray utf8 = text.toUtf8(); // converted once; the scan reuses it
    if (utf8.size() > limit) {
        editor_->setExtraSelections({});
        return;
    }
    QList<QTextEdit::ExtraSelection> selections;
    for (const VariableSpan& span : variableSpans(utf8, lookup_)) {
        QTextEdit::ExtraSelection selection;
        selection.cursor = QTextCursor(editor_->document());
        selection.cursor.setPosition(span.start);
        selection.cursor.setPosition(span.start + span.length, QTextCursor::KeepAnchor);
        selection.format = variableFormat(span.kind);
        selections.append(selection);
    }
    editor_->setExtraSelections(selections);
}

bool BodyVariableHighlighter::eventFilter(QObject* watched, QEvent* event) {
    if (watched == editor_ && isPaletteChange(event)) {
        timer_->start(); // recoloured with the new skin's colours
    }
    if (watched == editor_->viewport() && event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        if (editor_->document()->characterCount() >
            static_cast<qsizetype>(currentHighlightLimit())) {
            return QObject::eventFilter(watched, event);
        }
        const QString text = editor_->toPlainText();
        const QFontMetrics metrics = editor_->fontMetrics();
        const int y = help->pos().y();
        const int index = characterUnder(
            help->pos().x(),
            [&](int x) { return editor_->cursorForPosition(QPoint(x, y)).position(); },
            [&](int c) { return metrics.horizontalAdvance(text.at(c)); });
        return showVariableTooltip(text, index, lookup_, false, FunctionUse::Allowed,
                                   help->globalPos());
    }
    return QObject::eventFilter(watched, event);
}

} // namespace mr::ui
