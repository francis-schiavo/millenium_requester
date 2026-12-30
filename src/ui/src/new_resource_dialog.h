/// @file
/// Internal: the New Resource dialog of the collection tree.
#pragma once

#include "mr/core/resource.h"

#include <QDialog>
#include <QString>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace mr::ui::detail {

/// A modal dialog (title `New Resource`, object name `newResourceDialog`) that asks for a REST
/// resource path (`resourcePath`) and fills the folder name (`resourceFolderName`) and the ID
/// variable (`resourceVariable`) from it with `core::guessResource`, until the user edits that
/// field. `resourceVersion` (checked whenever a new version appears, hidden when the path has
/// none) puts the requests in a version folder; `resourceIdField` (default `id`) names the
/// response member that holds the id. `resourceReason` shows `core::resourceRefusal` and
/// `resourceCreateButton` (`Create`) is enabled only while there is none; `resourceNote` shows a
/// note about the variable (hidden when empty).
class NewResourceDialog : public QDialog {
    Q_OBJECT
  public:
    /// Builds the dialog with every field empty but the id field.
    explicit NewResourceDialog(QWidget* parent = nullptr);

    /// The choices as typed.
    [[nodiscard]] core::ResourceOptions options() const;

    /// Shows `note` under the fields; an empty note hides it.
    void setVariableNote(const QString& note);

  private:
    /// Takes the suggestions for the current path into the fields the user has not edited.
    void followPath();
    /// Shows the refusal (or hides it) and enables Create.
    void refresh();

    QLineEdit* path_ = nullptr;
    QCheckBox* version_ = nullptr;
    QLineEdit* folder_ = nullptr;
    QLineEdit* variable_ = nullptr;
    QLineEdit* idField_ = nullptr;
    QLabel* reason_ = nullptr;
    QLabel* note_ = nullptr;
    QPushButton* create_ = nullptr;
    QString lastVersion_;
    bool folderEdited_ = false;
    bool variableEdited_ = false;
};

} // namespace mr::ui::detail
