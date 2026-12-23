/// @file
/// Read/write text editor with a line-number gutter and optional syntax highlighting.
#pragma once

#include <QList>
#include <QPlainTextEdit>
#include <QString>
#include <cstddef>

namespace KSyntaxHighlighting {
class SyntaxHighlighter;
}

namespace mr::ui {

/// Plain-text editor with a grey line-number gutter, a monospace font and syntax highlighting
/// through KSyntaxHighlighting. Highlighting is switched off for content larger than
/// `mr::core::kMaxPrettyPrintBytes` so huge bodies stay responsive.
class CodeEditor : public QPlainTextEdit {
    Q_OBJECT
  public:
    /// Creates an empty editor with no language selected.
    explicit CodeEditor(QWidget* parent = nullptr);

    /// Selects the syntax definition by name (for example "JSON"). An unknown name leaves the
    /// editor without highlighting.
    void setLanguage(const QString& definitionName);

    /// Replaces the whole content. Highlighting is disabled while the UTF-8 size of `text`
    /// exceeds `mr::core::kMaxPrettyPrintBytes`, and enabled again for smaller content. With
    /// `forceHighlight` the size limit is ignored (the user asked for it).
    void setContent(const QString& text, bool forceHighlight = false);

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
    class LineNumberArea;
    void updateGutterWidth();
    void layoutGutter();
    void updateGutter(const QRect& rect, int dy);
    void paintGutter(QPaintEvent* event);
    void applyHighlighting(bool allowed);
    void updateTheme();

    LineNumberArea* gutter_;
    KSyntaxHighlighting::SyntaxHighlighter* highlighter_;
    bool hasDefinition_ = false;
    bool tooLarge_ = false;
    std::size_t limit_ = 0;
    bool hasLimit_ = false;
    QList<int> continuationBlocks_;
    int themeChanges_ = 0;
};

} // namespace mr::ui
