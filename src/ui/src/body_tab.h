#pragma once

#include "mr/core/model.h"
#include "variable_highlight.h"

#include <QWidget>
#include <functional>
#include <string>

class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QStackedWidget;

namespace mr::ui {

class CodeEditor;
class VariableCompleter;
class FieldTable;

/// The path to store for `absolute`: relative to `collectionDir` (with `/`) when the file is
/// inside it, else the absolute path with `/` separators.
QString storedFilePath(const QString& absolute, const QString& collectionDir);

/// The Body tab of the request editor: a kind selector and one page per body kind.
class BodyTab : public QWidget {
    Q_OBJECT
  public:
    /// `collectionDir` is asked whenever a chosen file path is stored; empty means no collection.
    explicit BodyTab(std::function<QString()> collectionDir, QWidget* parent = nullptr);

    /// Shows `body`. Emits `changed` like a user edit would; callers silence it while loading.
    void setBody(const core::Body& body);

    /// Colours the `{{variables}}` of the text editor, the file path and the form and multipart
    /// tables (names and values; not the multipart content types) with `lookup`, explains them in
    /// tooltips and offers the variables of `lister` in a completion popup when `{{` is typed
    /// (see `VariableCompleter`).
    void setVariableSupport(VariableLookup lookup, VariableLister lister);

    /// Recomputes the variable colours now (after the variables changed).
    void refreshVariables();

    /// The body as edited. Only the fields of the chosen kind are filled (the content type of
    /// None, JSON, Form and Multipart is carried through from `setBody`); form and multipart
    /// rows without a name are dropped. The text is the one `setBody` showed, byte for byte, while
    /// the editor shows it unchanged; an edited text uses the line end most of that text's line
    /// ends used (`\n` when it had none, or on a tie).
    [[nodiscard]] core::Body body() const;

    /// Uses `absolutePath` (from a file dialog) as the body file.
    void chooseBodyFile(const QString& absolutePath);

    /// Uses `absolutePath` as the file of multipart row `row` and turns the row into a file part.
    void chooseMultipartFile(int row, const QString& absolutePath);

    /// Ends the "File…" dialog of multipart row `row`: a chosen `absolutePath` becomes the row's
    /// file; an empty one (cancelled) turns the row back into a text part.
    void finishMultipartBrowse(int row, const QString& absolutePath);

  signals:
    /// The user changed the kind or any content of the body.
    void changed();
    /// A hint for the status bar (rows without a name are not saved).
    void hint(const QString& message);

  private:
    void showKind();
    [[nodiscard]] std::string editorText() const;
    void onKindToggled();
    void onBodyTextChanged();
    void browseBodyFile();
    void browseMultipartFile(int row);
    [[nodiscard]] core::BodyKind kind() const;

    std::function<QString()> collectionDir_;
    core::Body stored_;
    QButtonGroup* kinds_;
    QStackedWidget* pages_;
    CodeEditor* editor_;
    QWidget* rawRow_;
    QComboBox* rawContentType_;
    FieldTable* formTable_;
    FieldTable* multipartTable_;
    QLineEdit* filePath_;
    QComboBox* fileContentType_;
    QString lastText_;
    /// The text `setBody` showed, and how the editor shows it (every line end a `\n`).
    std::string loadedText_;
    QString loadedShown_;
    /// The line end an edited text gets.
    std::string lineEnd_ = "\n";
    BodyVariableHighlighter* variables_ = nullptr;
    VariableCompleter* completer_ = nullptr;
};

} // namespace mr::ui
