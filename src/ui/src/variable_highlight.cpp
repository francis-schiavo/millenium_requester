#include "variable_highlight.h"

#include "mr/core/json_format.h"
#include "mr/core/variables.h"

#include <QCoreApplication>
#include <QHelpEvent>
#include <QInputMethodEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextCharFormat>
#include <QTextEdit>
#include <QTimer>
#include <QToolTip>

namespace mr::ui {

namespace {

constexpr int kDebounceMs = 150;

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

QTextCharFormat formatFor(bool resolved) {
    QTextCharFormat format;
    format.setForeground(QColor(resolved ? kResolvedColour : kUnresolvedColour));
    if (!resolved) {
        format.setFontUnderline(true);
    }
    return format;
}

QString describe(const core::Placeholder& placeholder, const VariableLookup& lookup) {
    const QString name = QString::fromStdString(placeholder.name);
    const std::optional<core::VariableSource> source = lookup(placeholder.name);
    if (!source) {
        return name + ": not defined";
    }
    const QString scope = QString::fromStdString(source->scope);
    if (source->secret) {
        return name + " = \u2022\u2022\u2022\u2022\u2022\u2022 (" + scope + ", secret)";
    }
    return name + " = " + QString::fromStdString(source->value) + " (" + scope + ")";
}

bool showTooltipAt(const QString& text, int index, const VariableLookup& lookup,
                   const QPoint& globalPos) {
    const QString tip = variableTooltip(text, index, lookup);
    if (tip.isEmpty()) {
        QToolTip::hideText();
        return false;
    }
    QToolTip::showText(globalPos, tip);
    return true;
}

} // namespace

std::vector<VariableSpan> variableSpans(const QString& text, const VariableLookup& lookup) {
    std::vector<VariableSpan> spans;
    const QByteArray utf8 = text.toUtf8();
    OffsetWalker walker(utf8);
    for (const core::Placeholder& p : core::findPlaceholders(
             std::string_view(utf8.constData(), static_cast<size_t>(utf8.size())))) {
        if (static_cast<int>(spans.size()) >= kMaxHighlightedPlaceholders) {
            break;
        }
        const int start = walker.at(p.begin);
        const int end = walker.at(p.end);
        spans.push_back({start, end - start, lookup(p.name).has_value()});
    }
    return spans;
}

QString variableTooltip(const QString& text, int index, const VariableLookup& lookup) {
    const QByteArray utf8 = text.toUtf8();
    OffsetWalker walker(utf8);
    for (const core::Placeholder& p : core::findPlaceholders(
             std::string_view(utf8.constData(), static_cast<size_t>(utf8.size())))) {
        const int start = walker.at(p.begin);
        const int end = walker.at(p.end);
        if (index >= start && index < end) {
            return describe(p, lookup);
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
    spans_ = variableSpans(edit_->text(), lookup_);
    // Attribute starts are relative to the cursor; the event carries no text to commit.
    const int cursor = edit_->cursorPosition();
    QList<QInputMethodEvent::Attribute> attributes;
    attributes.reserve(static_cast<qsizetype>(spans_.size()));
    for (const VariableSpan& span : spans_) {
        attributes.append(QInputMethodEvent::Attribute(QInputMethodEvent::TextFormat,
                                                       span.start - cursor, span.length,
                                                       formatFor(span.resolved)));
    }
    QInputMethodEvent event(QString(), attributes);
    QCoreApplication::sendEvent(edit_, &event);
    applying_ = false;
}

bool UrlVariableHighlighter::eventFilter(QObject* watched, QEvent* event) {
    if (watched == edit_ && event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        const int index = edit_->cursorPositionAt(help->pos());
        return showTooltipAt(edit_->text(), index, lookup_, help->globalPos());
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
    refresh();
}

void BodyVariableHighlighter::refresh() {
    timer_->stop();
    // Cheap size test first: the document counts UTF-16 units, a unit is 1 to 3 UTF-8 bytes.
    const qsizetype units = editor_->document()->characterCount();
    const auto limit = static_cast<qsizetype>(core::kMaxPrettyPrintBytes);
    const QString text = units > limit ? QString() : editor_->toPlainText();
    if (units > limit || (units * 3 > limit && text.toUtf8().size() > limit)) {
        editor_->setExtraSelections({});
        return;
    }
    QList<QTextEdit::ExtraSelection> selections;
    for (const VariableSpan& span : variableSpans(text, lookup_)) {
        QTextEdit::ExtraSelection selection;
        selection.cursor = QTextCursor(editor_->document());
        selection.cursor.setPosition(span.start);
        selection.cursor.setPosition(span.start + span.length, QTextCursor::KeepAnchor);
        selection.format = formatFor(span.resolved);
        selections.append(selection);
    }
    editor_->setExtraSelections(selections);
}

bool BodyVariableHighlighter::eventFilter(QObject* watched, QEvent* event) {
    if (watched == editor_->viewport() && event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        if (editor_->document()->characterCount() >
            static_cast<qsizetype>(core::kMaxPrettyPrintBytes)) {
            return QObject::eventFilter(watched, event);
        }
        const int index = editor_->cursorForPosition(help->pos()).position();
        return showTooltipAt(editor_->toPlainText(), index, lookup_, help->globalPos());
    }
    return QObject::eventFilter(watched, event);
}

} // namespace mr::ui
