#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>
#include <QApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QMimeData>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextDocumentLayout>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QThread>
#include <algorithm>
#include <mr/ui/appearance.h>
#include <mr/ui/code_editor.h>
#include <utility>

namespace mr::ui {

namespace {

KSyntaxHighlighting::Repository& repository() {
    static KSyntaxHighlighting::Repository repo;
    return repo;
}

} // namespace

PreparedDocument::PreparedDocument(const QString& text, QThread* target)
    : document_(new QTextDocument), bytes_(static_cast<std::size_t>(text.toUtf8().size())) {
    QTextDocument* document = document_.load();
    document->setUndoRedoEnabled(false);
    document->setPlainText(text);
    document->moveToThread(target);
}

PreparedDocument::~PreparedDocument() {
    if (QTextDocument* document = take(); document != nullptr) {
        document->deleteLater(); // on its target thread, whichever thread drops this
    }
}

QTextDocument* PreparedDocument::take() { return document_.exchange(nullptr); }

std::size_t PreparedDocument::utf8Bytes() const { return bytes_; }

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
    updateTheme();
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

void CodeEditor::startContent(std::size_t utf8Bytes, bool forceHighlight) {
    // Detach first so a huge document is never highlighted while loading.
    tooLarge_ = !forceHighlight && utf8Bytes > (hasLimit_ ? limit_ : currentHighlightLimit());
    continuationBlocks_.clear();
    applyHighlighting(false);
}

void CodeEditor::setContent(const QString& text, bool forceHighlight) {
    startContent(static_cast<std::size_t>(text.toUtf8().size()), forceHighlight);
    setPlainText(text);
    applyHighlighting(!tooLarge_);
}

void CodeEditor::setPreparedContent(PreparedDocument& prepared, bool forceHighlight) {
    QTextDocument* document = prepared.take();
    if (document == nullptr) {
        return;
    }
    startContent(prepared.utf8Bytes(), forceHighlight);
    // Font and text options before the layout exists: nothing is laid out twice.
    document->setDefaultFont(font());
    document->setDefaultTextOption(this->document()->defaultTextOption());
    document->setDocumentLayout(new QPlainTextDocumentLayout(document));
    document->setParent(this);
    QTextDocument* previous = std::exchange(prepared_, document);
    setDocument(document);
    delete previous; // the editor's own first document stays (its control owns it)
    updateGutterWidth();
    applyHighlighting(!tooLarge_);
}

void CodeEditor::markBreaksInserted(const QList<int>& continuationBlocks) {
    continuationBlocks_ = continuationBlocks;
}

QMimeData* CodeEditor::createMimeDataFromSelection() const {
    if (continuationBlocks_.isEmpty()) {
        return QPlainTextEdit::createMimeDataFromSelection();
    }
    const QTextCursor cursor = textCursor();
    const QStringList parts = cursor.selectedText().split(QChar::ParagraphSeparator);
    int block = document()->findBlock(cursor.selectionStart()).blockNumber();
    QString text;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            ++block;
            if (!std::ranges::binary_search(continuationBlocks_, block)) {
                text += '\n';
            }
        }
        text += parts[i];
    }
    auto* mime = new QMimeData;
    mime->setText(text);
    return mime;
}

void CodeEditor::setHighlightLimit(std::size_t bytes) {
    limit_ = bytes;
    hasLimit_ = true;
}

void CodeEditor::updateTheme() {
    const QString name = qApp != nullptr ? qApp->property("mr.editorTheme").toString() : QString();
    auto theme = name.isEmpty() ? KSyntaxHighlighting::Theme() : repository().theme(name);
    if (!theme.isValid()) {
        const bool dark = palette().color(QPalette::Base).lightness() < 128;
        theme = repository().defaultTheme(dark ? KSyntaxHighlighting::Repository::DarkTheme
                                               : KSyntaxHighlighting::Repository::LightTheme);
    }
    if (theme.name() == highlighter_->theme().name()) {
        return;
    }
    highlighter_->setTheme(theme); // rehighlights by itself
    ++themeChanges_;
}

int CodeEditor::themeChangeCount() const { return themeChanges_; }

void CodeEditor::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    // Qt delivers PaletteChange to every widget on a skin switch; a repeat or a widget-level
    // palette change finds the same theme name and does nothing.
    if (event->type() == QEvent::ApplicationPaletteChange ||
        event->type() == QEvent::PaletteChange) {
        updateTheme();
    }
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
