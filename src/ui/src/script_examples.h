/// @file
/// The Insert example button of the script editors and the snippet table behind it.
#pragma once

#include <QString>
#include <cstdint>
#include <vector>

class QToolButton;
class QWidget;

namespace mr::ui {

class CodeEditor;

namespace detail {

/// Which script editor an example belongs to.
enum class ScriptKind : std::uint8_t { PreRequest, Test };

/// One Insert example entry: its menu title, its editor kind and the code it inserts.
struct ScriptExample {
    /// The menu title (verbatim in the manual).
    QString title;
    /// The editors whose menu lists it.
    ScriptKind kind;
    /// The snippet: a one-line comment, then at most a few lines of code; ends with a newline.
    QString code;
};

/// Every example: the pre-request ones, then the test ones, in menu order.
const std::vector<ScriptExample>& scriptExamples();

/// Adds a `QToolButton` named `insertExample` ("Insert example") with a menu of the `kind`
/// examples above `editor`, which must already sit in a box layout of its parent widget (the
/// button goes into that layout, just before the editor). Choosing an item calls `insertExample`;
/// nothing runs. Returns the button, or nullptr (and creates nothing) when `editor` is not in a
/// box layout of its parent.
QToolButton* addInsertExampleButton(CodeEditor* editor, ScriptKind kind);

/// A page holding an Insert example button for `kind` above `editor` (margins 0), for a tab.
/// `editor` keeps its object name; it becomes a child of the page.
QWidget* scriptEditorPage(CodeEditor* editor, ScriptKind kind);

/// Inserts `example.code` at the cursor of `editor` as one undo step: the selection is replaced;
/// when the cursor is not at a line start a newline goes first; the snippet ends with a newline.
/// The cursor ends after the snippet. Emits the editor's `textChanged` like typing does.
void insertExample(CodeEditor* editor, const ScriptExample& example);

} // namespace detail

} // namespace mr::ui
