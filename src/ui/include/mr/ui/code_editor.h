/// @file
/// Read/write text editor with a line-number gutter and optional syntax highlighting.
#pragma once

#include <QList>
#include <QPlainTextEdit>
#include <QString>
#include <atomic>
#include <cstddef>
#include <memory>

class QTextDocument;
class QThread;

namespace KSyntaxHighlighting {
class SyntaxHighlighter;
}

namespace mr::ui {

/// A plain-text document built off the UI thread for `CodeEditor::setPreparedContent`: building
/// the blocks of a text with many lines costs about 0.2 s per 100,000 lines. Dropped without
/// being taken, the document is deleted on its target thread.
class PreparedDocument {
  public:
    /// Builds a document holding `text` on the calling thread and moves it to `target` (the
    /// thread of the editor that will show it). `utf8Bytes` is what counts toward the highlight
    /// limit: the size of the text without display-only breaks.
    PreparedDocument(const QString& text, std::size_t utf8Bytes, QThread* target);
    /// Deletes the document unless it was taken.
    ~PreparedDocument();
    PreparedDocument(const PreparedDocument&) = delete;
    PreparedDocument& operator=(const PreparedDocument&) = delete;
    PreparedDocument(PreparedDocument&&) = delete;
    PreparedDocument& operator=(PreparedDocument&&) = delete;

    /// The document, now the caller's; null when it was taken already.
    [[nodiscard]] QTextDocument* take();

    /// The size given at construction, for the highlight limit.
    [[nodiscard]] std::size_t utf8Bytes() const;

  private:
    std::atomic<QTextDocument*> document_;
    std::size_t bytes_;
};

/// Plain-text editor with a grey line-number gutter, a monospace font and syntax highlighting
/// through KSyntaxHighlighting. Highlighting is switched off for content larger than
/// `mr::core::kMaxPrettyPrintBytes` so huge bodies stay responsive.
class CodeEditor : public QPlainTextEdit {
    Q_OBJECT
  public:
    /// Creates an empty editor with no language selected.
    explicit CodeEditor(QWidget* parent = nullptr);

    /// Stops any highlighting slice.
    ~CodeEditor() override;
    CodeEditor(const CodeEditor&) = delete;
    CodeEditor& operator=(const CodeEditor&) = delete;
    CodeEditor(CodeEditor&&) = delete;
    CodeEditor& operator=(CodeEditor&&) = delete;

    /// Selects the syntax definition by name (for example "JSON"). An unknown name leaves the
    /// editor without highlighting.
    void setLanguage(const QString& definitionName);

    /// Replaces the whole content. Highlighting is disabled while the UTF-8 size of `text`
    /// exceeds `mr::core::kMaxPrettyPrintBytes`, and enabled again for smaller content. With
    /// `forceHighlight` the size limit is ignored (the user asked for it).
    void setContent(const QString& text, bool forceHighlight = false);

    /// Like `setContent`, with `utf8Bytes` counted toward the limit instead of the size of
    /// `text` (which may hold display-only breaks).
    void setContent(const QString& text, std::size_t utf8Bytes, bool forceHighlight);

    /// Like `setContent`, with the text of `prepared` (built on a worker): only attaching the
    /// document runs here. Does nothing when `prepared` was taken already.
    void setPreparedContent(PreparedDocument& prepared, bool forceHighlight = false);

    /// Declares that the text blocks with these indices (ascending) start at a newline inserted
    /// for display only (see `detail::wrapLongLines`): copying a selection leaves those newlines
    /// out. Reset by the next `setContent`.
    void markBreaksInserted(const QList<int>& continuationBlocks);

    /// Sets the size in bytes above which `setContent` skips highlighting. Without a call the
    /// limit is `currentHighlightLimit()` (the Preferences value, else
    /// `mr::core::kMaxPrettyPrintBytes`).
    void setHighlightLimit(std::size_t bytes);

    /// How many times the syntax theme was replaced (a re-theme rehighlights the whole document).
    [[nodiscard]] int themeChangeCount() const;

    /// True when a highlighter with a valid syntax definition is currently active.
    [[nodiscard]] bool isHighlighting() const;

    /// False while a large document is still being highlighted. A read-only editor highlights a
    /// text above 256 KB in slices on the UI thread (10 to 100 ms each, queued as posted events),
    /// so the app stays responsive; smaller or editable texts are highlighted in one pass.
    [[nodiscard]] bool isHighlightDone() const;

    /// Width in pixels the line-number gutter needs for the current line count.
    [[nodiscard]] int lineNumberAreaWidth() const;

    /// Current width in pixels of the gutter widget itself (equals `lineNumberAreaWidth()` once
    /// laid out).
    [[nodiscard]] int gutterWidth() const;

  protected:
    /// Copies the selection; when display-only breaks were inserted they are left out.
    [[nodiscard]] QMimeData* createMimeDataFromSelection() const override;

    /// Re-picks the syntax theme when the palette (the skin) changes; a no-op when the chosen
    /// theme is the one already set.
    void changeEvent(QEvent* event) override;

    /// Keeps the gutter aligned with the viewport.
    void resizeEvent(QResizeEvent* event) override;

  private:
    /// Runs one queued highlighting slice (posted by `SliceHighlighter`).
    Q_INVOKABLE void runHighlightSlice(quint64 generation);

    class LineNumberArea;
    class SliceHighlighter;
    void updateGutterWidth();
    void layoutGutter();
    void updateGutter(const QRect& rect, int dy);
    void paintGutter(QPaintEvent* event);
    void applyHighlighting(bool allowed);
    void startContent(std::size_t utf8Bytes, bool forceHighlight);
    void updateTheme();

    LineNumberArea* gutter_;
    KSyntaxHighlighting::SyntaxHighlighter* highlighter_;
    bool hasDefinition_ = false;
    bool tooLarge_ = false;
    std::size_t limit_ = 0;
    bool hasLimit_ = false;
    QList<int> continuationBlocks_;
    /// The last document `setPreparedContent` attached (a child of the editor), else null.
    QTextDocument* prepared_ = nullptr;
    int themeChanges_ = 0;
    /// UTF-8 size of the content for the highlight limit and the choice of slices.
    std::size_t contentBytes_ = 0;
    std::unique_ptr<SliceHighlighter> slices_;
};

} // namespace mr::ui
