/// @file
/// The Properties dialog of a folder or of the collection: its auth and option defaults.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"

#include <QDialog>
#include <QLabel>
#include <QPointer>
#include <QString>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace mr::ui {

class AuthEditor;
class CodeEditor;
class CollectionSession;
class OptionsEditor;
struct SendContext;
class VariableTable;

/// Edits the auth, the option defaults and the pre-request and test scripts (tabs `Pre-request
/// Script` and `Tests`, editors `propertiesPreScript` and `propertiesTestScript`) of the folder at
/// `path`, or of the collection when `path` is empty (the collection has no Inherit choice). A
/// folder also gets a `Variables` tab (table `propertiesVariables`, problem line
/// `propertiesVariablesProblem`): its declared variables go to `folder.yaml`, their current values
/// to `folder.local.yaml`; the collection's variables stay in Environment › Manage Environments.
/// The name is shown read-only: renaming stays in the tree. OK saves through the session at once.
/// Changes made on disk while the dialog is open are taken in first; a script the user did not
/// touch is not written, so it never undoes such a change. The dialog closes (as Cancel) when its
/// session is destroyed.
class PropertiesDialog : public QDialog {
    Q_OBJECT
  public:
    /// Opens the dialog for `session` (which must outlive it) and the item at `path`.
    PropertiesDialog(CollectionSession* session, core::ItemPath path, QWidget* parent = nullptr);

    /// The folder this dialog edits (`{}`: the collection).
    [[nodiscard]] const core::ItemPath& path() const { return path_; }

    /// Destroys the dialog.
    ~PropertiesDialog() override;

    /// Saves the edited auth, options and scripts through the session: the settings are saved
    /// first, then the scripts. If the scripts fail, the settings stay saved and the dialog stays
    /// open. False when the folder vanished or a save failed (the session reports why through its
    /// `problem` signal).
    bool apply();

    /// Applies, then closes the dialog when that worked.
    void accept() override;

    /// Colours, explains and completes the `{{variables}}` of the auth and options fields with
    /// `lookup` (what a name resolves to) and `lister` (every variable in scope), as in the
    /// request editor. Neither is called once the session is gone.
    void
    setVariableSupport(std::function<std::optional<core::VariableSource>(std::string_view)> lookup,
                       std::function<std::vector<core::NamedVariable>()> lister);

    /// Shows the OAuth 2.0 token line (own or inherited auth) acting on the session's tokens:
    /// `provider` gives the variables (`scopeValues`, `secretNames`) Get New Access Token resolves
    /// the dialog's current values with, read when it is pressed; the token request uses the
    /// dialog's current options over the inherited ones. Not called once the session is gone.
    void setTokenContext(std::function<SendContext()> provider);

  private:
    QPointer<CollectionSession> session_;
    core::ItemPath path_;
    core::Auth storedAuth_;
    core::Auth shownAuth_;
    /// The user picked something in the auth combo or edited a field (even to the shown value).
    bool authTouched_ = false;
    AuthEditor* auth_;
    OptionsEditor* options_;
    CodeEditor* preScript_;
    CodeEditor* testScript_;
    QString shownPre_;
    QString shownTest_;
    /// The folder's Variables table (null for the collection) and what it was loaded with.
    VariableTable* variables_ = nullptr;
    QLabel* variablesProblem_ = nullptr;
    std::vector<core::Variable> shownVariables_;
    core::LocalValues shownCurrent_;
    /// Saves the Variables tab (nothing when untouched); false after a refusal or failed save.
    bool applyVariables();
};

} // namespace mr::ui
