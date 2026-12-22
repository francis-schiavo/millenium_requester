#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>
#include <QFontDatabase>
#include <QPaintEvent>
#include <QPainter>
#include <QTextBlock>
#include <mr/core/json_format.h>
#include <mr/ui/code_editor.h>

namespace mr::ui {

namespace {

KSyntaxHighlighting::Repository& repository() {
    static KSyntaxHighlighting::Repository repo;
    return repo;
}

} // namespace

/// Narrow widget left of the text that paints the line numbers on behalf of the editor.
class CodeEditor::LineNumberArea : public QWidget {
  public:
    /// Creates the gutter as a child of `editor`.
    explicit LineNumberArea(CodeEditor* editor) : QWidget(editor), editor_(editor) {}

    /// Preferred size: the width the editor computed for its line count.
    [[nodiscard]] QSize sizeHint() const override { return {editor_->lineNumberAreaWidth(), 0}; }

  protected:
    /// Delegates painting to the editor, which knows the visible blocks.
    void paintEvent(QPaintEvent* event) override { editor_->paintGutter(event); }

  private:
    CodeEditor* editor_;
};

CodeEditor::CodeEditor(QWidget* parent)
    : QPlainTextEdit(parent), gutter_(new LineNumberArea(this)),
      highlighter_(new KSyntaxHighlighting::SyntaxHighlighter(this)) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setLineWrapMode(NoWrap);
    highlighter_->setTheme(repository().defaultTheme(KSyntaxHighlighting::Repository::LightTheme));
    highlighter_->setDocument(nullptr);

    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::updateGutterWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateGutter);
    updateGutterWidth();
}

void CodeEditor::setLanguage(const QString& definitionName) {
    const auto definition = repository().definitionForName(definitionName);
    hasDefinition_ = definition.isValid();
    highlighter_->setDefinition(definition);
    applyHighlighting(!tooLarge_);
}

void CodeEditor::setContent(const QString& text, bool forceHighlight) {
    // Detach first so a huge document is never highlighted while loading.
    tooLarge_ = !forceHighlight &&
                static_cast<std::size_t>(text.toUtf8().size()) > mr::core::kMaxPrettyPrintBytes;
    applyHighlighting(false);
    setPlainText(text);
    applyHighlighting(!tooLarge_);
}

bool CodeEditor::isHighlighting() const {
    return hasDefinition_ && highlighter_->document() != nullptr;
}

void CodeEditor::applyHighlighting(bool allowed) {
    QTextDocument* target = (allowed && hasDefinition_) ? document() : nullptr;
    if (highlighter_->document() != target) {
        highlighter_->setDocument(target);
    }
}

int CodeEditor::lineNumberAreaWidth() const {
    int digits = 1;
    for (int max = qMax(1, blockCount()); max >= 10; max /= 10) {
        ++digits;
    }
    return 6 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

void CodeEditor::updateGutterWidth() {
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
    layoutGutter();
}

int CodeEditor::gutterWidth() const { return gutter_->width(); }

void CodeEditor::layoutGutter() {
    const QRect cr = contentsRect();
    gutter_->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
}

void CodeEditor::updateGutter(const QRect& rect, int dy) {
    if (dy != 0) {
        gutter_->scroll(0, dy);
    } else {
        gutter_->update(0, rect.y(), gutter_->width(), rect.height());
    }
    if (rect.contains(viewport()->rect())) {
        updateGutterWidth();
    }
}

void CodeEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    layoutGutter();
}

void CodeEditor::paintGutter(QPaintEvent* event) {
    QPainter painter(gutter_);
    painter.fillRect(event->rect(), palette().color(QPalette::Window));
    painter.setPen(QColor("#808080"));

    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            painter.drawText(0, top, gutter_->width() - 3, fontMetrics().height(), Qt::AlignRight,
                             QString::number(number + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++number;
    }
}

} // namespace mr::ui
