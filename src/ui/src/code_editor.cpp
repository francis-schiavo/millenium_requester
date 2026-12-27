#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/State>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>
#include <QApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QLatin1Char>
#include <QList>
#include <QMetaObject>
#include <QMimeData>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextDocumentLayout>
#include <QSize>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QThread>
#include <QWidget>
#include <algorithm>
#include <cstddef>
#include <memory>
#include <mr/ui/appearance.h>
#include <mr/ui/code_editor.h>
#include <unordered_map>
#include <utility>

namespace mr::ui {

namespace {

KSyntaxHighlighting::Repository& repository() {
    static KSyntaxHighlighting::Repository repo;
    return repo;
}

/// A read-only text above this many bytes is highlighted in slices.
constexpr std::size_t kSlicedHighlightBytes = std::size_t{256} * 1024;

/// The least time one slice of highlighting works on the UI thread.
constexpr qint64 kSliceMs = 10;

/// The most time one slice works. A slice works as long as the rest of the event loop took since
/// the last slice (mostly painting, about 0.2 s for a screen of 16,384-character lines), within
/// these bounds: highlighting then gets about half the UI thread, however slow the painting.
constexpr qint64 kMaxSliceMs = 100;

} // namespace

/// Highlights a document a slice of blocks at a time from a zero timer, so one huge document
/// never blocks the UI thread in a single pass (which `QSyntaxHighlighter` does). With an invalid
/// definition a pass only clears earlier formats.
class CodeEditor::SliceHighlighter final : public KSyntaxHighlighting::AbstractHighlighter {
  public:
    /// Runs its slices in `editor`'s event loop.
    explicit SliceHighlighter(CodeEditor* editor) : editor_(editor) {}

    /// Starts a pass over `document` from its first block.
    void start(QTextDocument* document, const KSyntaxHighlighting::Definition& definition,
               const KSyntaxHighlighting::Theme& theme) {
        setDefinition(definition);
        setTheme(theme);
        formats_.clear();
        document_ = document;
        block_ = document->begin();
        state_ = {};
        running_ = true;
        sinceSlice_.invalidate();
        schedule();
    }

    /// Stops the pass and forgets the document (its content is about to change).
    void stop() {
        running_ = false;
        ++generation_; // a slice already queued finds itself stale
        document_ = nullptr;
        block_ = {};
    }

    /// True when the last pass ran (or runs) over `document` with `definition` and `theme`.
    [[nodiscard]] bool covers(const QTextDocument* document,
                              const KSyntaxHighlighting::Definition& definition,
                              const KSyntaxHighlighting::Theme& theme) const {
        return document_ != nullptr && document_ == document &&
               this->definition().name() == definition.name() &&
               this->definition().isValid() == definition.isValid() &&
               this->theme().name() == theme.name();
    }

    /// True when `document` is coloured (or being coloured) by this highlighter.
    [[nodiscard]] bool colours(const QTextDocument* document) const {
        return document_ != nullptr && document_ == document && definition().isValid();
    }

    /// The document of the last pass; null after `stop`.
    [[nodiscard]] const QTextDocument* document() const { return document_; }

    /// True while blocks are left.
    [[nodiscard]] bool running() const { return running_; }

  protected:
    /// Collects the format of a range of the current line.
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format& format) override {
        if (length == 0) {
            return;
        }
        ranges_.push_back({.start = offset, .length = length, .format = textFormat(format)});
    }

  private:
    /// The character format for `format` (the same rules as `KSyntaxHighlighting`'s own).
    const QTextCharFormat& textFormat(const KSyntaxHighlighting::Format& format) {
        const auto found = formats_.find(format.id());
        if (found != formats_.end()) {
            return found->second;
        }
        QTextCharFormat tf;
        const KSyntaxHighlighting::Theme& current = theme();
        tf.setForeground(format.textColor(current));
        if (format.hasBackgroundColor(current)) {
            tf.setBackground(format.backgroundColor(current));
        }
        if (format.isBold(current)) {
            tf.setFontWeight(QFont::Bold);
        }
        if (format.isItalic(current)) {
            tf.setFontItalic(true);
        }
        if (format.isUnderline(current)) {
            tf.setFontUnderline(true);
        }
        if (format.isStrikeThrough(current)) {
            tf.setFontStrikeOut(true);
        }
        return formats_.emplace(format.id(), tf).first->second;
    }

    /// Queues the next slice as a posted event: unlike a zero timer, it is not delayed by timer
    /// coalescing (macOS) or timer resolution (Windows), and input and paint events still run
    /// between two slices.
    void schedule() {
        QMetaObject::invokeMethod(editor_, "runHighlightSlice", Qt::QueuedConnection,
                                  Q_ARG(quint64, generation_));
    }

  public:
    /// Runs the queued slice of pass `generation`; a slice of a stopped or replaced pass does
    /// nothing.
    void run(quint64 generation) {
        if (generation == generation_ && running_) {
            step();
        }
    }

  private:
    void step() {
        const qint64 budget = sinceSlice_.isValid()
                                  ? std::clamp(sinceSlice_.elapsed(), kSliceMs, kMaxSliceMs)
                                  : kSliceMs;
        QElapsedTimer clock;
        clock.start();
        const bool colouring = definition().isValid();
        while (block_.isValid()) {
            ranges_.clear();
            if (colouring) {
                state_ = highlightLine(block_.text(), state_);
            }
            if (!ranges_.isEmpty() || !block_.layout()->formats().isEmpty()) {
                block_.layout()->setFormats(ranges_);
                document_->markContentsDirty(block_.position(), block_.length());
            }
            block_ = block_.next();
            if (clock.elapsed() >= budget) {
                sinceSlice_.start();
                schedule(); // the rest in a later slice
                return;
            }
        }
        running_ = false;
    }

    CodeEditor* editor_;
    bool running_ = false;
    quint64 generation_ = 0;
    QElapsedTimer sinceSlice_;
    QTextDocument* document_ = nullptr;
    QTextBlock block_;
    KSyntaxHighlighting::State state_;
    QList<QTextLayout::FormatRange> ranges_;
    std::unordered_map<int, QTextCharFormat> formats_;
};

PreparedDocument::PreparedDocument(const QString& text, std::size_t utf8Bytes, QThread* target)
    : document_(new QTextDocument), bytes_(utf8Bytes) {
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
      highlighter_(new KSyntaxHighlighting::SyntaxHighlighter(this)),
      slices_(std::make_unique<SliceHighlighter>(this)) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setLineWrapMode(NoWrap);
    updateTheme();
    highlighter_->setDocument(nullptr);

    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::updateGutterWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateGutter);
    updateGutterWidth();
}

CodeEditor::~CodeEditor() { slices_->stop(); }

void CodeEditor::setLanguage(const QString& definitionName) {
    const auto definition = repository().definitionForName(definitionName);
    hasDefinition_ = definition.isValid();
    highlighter_->setDefinition(definition);
    applyHighlighting(!tooLarge_);
}

void CodeEditor::startContent(std::size_t utf8Bytes, bool forceHighlight) {
    // Detach first so a huge document is never highlighted while loading; a running slice pass
    // belongs to the old content.
    slices_->stop();
    contentBytes_ = utf8Bytes;
    tooLarge_ = !forceHighlight && utf8Bytes > (hasLimit_ ? limit_ : currentHighlightLimit());
    continuationBlocks_.clear();
    applyHighlighting(false);
}

void CodeEditor::setContent(const QString& text, bool forceHighlight) {
    setContent(text, static_cast<std::size_t>(text.toUtf8().size()), forceHighlight);
}

void CodeEditor::setContent(const QString& text, std::size_t utf8Bytes, bool forceHighlight) {
    startContent(utf8Bytes, forceHighlight);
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
    // The previous prepared document is ours to delete; the editor's first document was deleted
    // by the text control on the first swap (its parent is the control).
    delete previous;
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
    if (slices_ != nullptr && slices_->document() != nullptr) {
        applyHighlighting(!tooLarge_); // a new pass with the new theme
    }
}

void CodeEditor::runHighlightSlice(quint64 generation) { slices_->run(generation); }

bool CodeEditor::isHighlightDone() const { return !slices_->running(); }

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
    return hasDefinition_ && (highlighter_->document() != nullptr || slices_->colours(document()));
}

void CodeEditor::applyHighlighting(bool allowed) {
    const bool on = allowed && hasDefinition_;
    // `QSyntaxHighlighter` highlights a whole document in one pass on the next event: for a large
    // read-only text, slices instead. Editable texts keep it (it follows the user's edits).
    const bool sliced = isReadOnly() && contentBytes_ > kSlicedHighlightBytes;
    QTextDocument* target = (on && !sliced) ? document() : nullptr;
    if (highlighter_->document() != target) {
        highlighter_->setDocument(target);
    }
    if (!sliced) {
        slices_->stop();
        return;
    }
    // Off: a pass with no definition clears what an earlier pass on this content coloured.
    const KSyntaxHighlighting::Definition definition =
        on ? highlighter_->definition() : KSyntaxHighlighting::Definition();
    if (!on && slices_->document() != document()) {
        return; // nothing coloured yet
    }
    if (!slices_->covers(document(), definition, highlighter_->theme())) {
        slices_->start(document(), definition, highlighter_->theme());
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
