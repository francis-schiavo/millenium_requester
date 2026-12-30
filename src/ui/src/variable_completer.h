/// @file
/// Internal: the `{{` completion popup of fields that resolve `{{variable}}` placeholders.
#pragma once

#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "variable_highlight.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
#include <optional>
#include <vector>

class QKeyEvent;
class QLineEdit;
class QPlainTextEdit;
class QRect;
class QTreeWidget;
class QTreeWidgetItem;
class QWidget;

namespace mr::ui {

/// The text of the popup's single row when no variable is in scope.
inline constexpr const char* kNoVariablesText = "No variables defined — add some in Environments";
/// The value preview of a secret (with a value) and of every value in a masked field.
inline constexpr const char* kMaskedPreview = "••••••";
/// The value preview of a declared secret without a value on this machine.
inline constexpr const char* kNoValuePreview = "no value on this machine";
/// Value previews longer than this many characters are cut (with "…").
inline constexpr int kMaxPreviewChars = 60;

/// The Scope column of a function row in the popup.
inline constexpr const char* kFunctionScopeText = "Function";

/// The index right after the last `{{` of `textBeforeCursor` when the text after it is
/// `[A-Za-z0-9_:]*` (an unclosed variable name or function name being typed); nullopt otherwise.
std::optional<int> completionStart(const QString& textBeforeCursor);

/// The variables of `all` whose name starts with `typed`, then those whose name contains it, each
/// group in alphabetical order (case-insensitive).
std::vector<core::NamedVariable> filterCompletions(const std::vector<core::NamedVariable>& all,
                                                   const QString& typed);

/// The functions of `core::functionList()` offered for `typed`: all of them when `typed` is
/// empty, none when it starts with anything but `A`–`Z` (a variable name), else those whose name
/// starts with `typed`, then those containing it (case-insensitive), in list order.
std::vector<core::FunctionInfo> filterFunctionCompletions(const QString& typed);

/// What accepting `name` inserts: `name + "}}"`, or `name` alone when `textAfterCursor` already
/// starts with `}}`.
QString completionInsertion(const QString& name, const QString& textAfterCursor);

/// The value column of a popup row: `••••••` for a secret with a value or when `masked`;
/// `no value on this machine` for a secret without one; else the first line of the value, at most
/// `kMaxPreviewChars` characters, ending in `…` when cut.
QString completionPreview(const core::VariableSource& source, bool masked);

/// Shows the variables in scope, then the functions (`filterFunctionCompletions`; Name is the
/// signature, Scope `Function`, Value the description), in a popup (a `QTreeWidget` named
/// `variableCompletions`, columns Name, Scope and Value; accepting a function that takes arguments
/// inserts `Name(` with the cursor after `(`) when the user types `{{` in a field, or presses
/// Ctrl+Space inside an unclosed `{{`. The popup never takes the focus: the field keeps the
/// keyboard and forwards Up/Down (move), Enter/Tab (accept), Esc (close), all without modifiers,
/// while it is shown (Ctrl+Return, Ctrl+Tab and Shift+Tab keep their usual meaning and close it).
/// Typing narrows the list; a character that cannot be in a name, focus loss or hiding the field
/// closes it; in a text editor it follows the caret when the view scrolls and closes when the caret
/// scrolls out of view. Accepting is one undo step. Text set by the program or pasted never opens
/// it. Child of the field.
class VariableCompleter : public QObject {
    Q_OBJECT
  public:
    /// Attaches to `edit` (which owns this object). `lister` is called each time the popup
    /// opens; when `masked` returns true every value preview shows `••••••`.
    VariableCompleter(QLineEdit* edit, VariableLister lister, std::function<bool()> masked = {});

    /// Attaches to `edit` (which owns this object); only the current line before the cursor is
    /// looked at, so huge texts stay fast.
    VariableCompleter(QPlainTextEdit* edit, VariableLister lister);

    /// Destroys the popup.
    ~VariableCompleter() override;

    VariableCompleter(const VariableCompleter&) = delete;
    VariableCompleter& operator=(const VariableCompleter&) = delete;
    VariableCompleter(VariableCompleter&&) = delete;
    VariableCompleter& operator=(VariableCompleter&&) = delete;

    /// The popup (hidden when closed).
    [[nodiscard]] QTreeWidget* popup() const { return popup_; }

    /// True while the popup is shown.
    [[nodiscard]] bool isOpen() const;

    /// Closes the popup (nothing is inserted).
    void close();

  protected:
    /// Watches the field's keys, focus and visibility, and the window's moves.
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    VariableCompleter(QWidget* field, VariableLister lister, std::function<bool()> masked);
    [[nodiscard]] QString textBeforeCursor() const;
    [[nodiscard]] QString textAfterCursor() const;
    void onTextChanged();
    void open();
    void update();
    /// Moves the (sized) popup under `caret`, given in the coordinates the text is drawn in.
    void place(const QRect& caret);
    void move(int step);
    void accept(const QTreeWidgetItem* item);
    bool handleKey(QKeyEvent* key);

    QWidget* field_;
    QLineEdit* line_ = nullptr;
    QPlainTextEdit* text_ = nullptr;
    VariableLister lister_;
    std::function<bool()> masked_;
    QTreeWidget* popup_;
    QPointer<QWidget> window_;
    std::vector<core::NamedVariable> all_;
    /// True from a key press that types printable text until the next text change, key release,
    /// mouse press, context menu, drop or focus loss: only such text changes may open the popup.
    bool typing_ = false;
    /// True from opening until closing, even while no name matches (the popup is then hidden).
    bool active_ = false;
    bool inserting_ = false;
};

/// Colours, explains (tooltips) and completes the placeholders of `edit` with `lookup` and
/// `lister`, replacing support attached before. Every value preview and tooltip value shows
/// `••••••` while the echo mode of `edit` is not Normal (a masked field). Returns the highlighter
/// (a child of `edit`, like the completer).
UrlVariableHighlighter* attachVariableSupport(QLineEdit* edit, VariableLookup lookup,
                                              VariableLister lister);

} // namespace mr::ui
