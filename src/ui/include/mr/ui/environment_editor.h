/// @file
/// The Environment editor (collection variables and environments) and the Globals dialog.
#pragma once

#include "mr/core/environment.h"

#include <QDialog>
#include <QHash>
#include <QPointer>
#include <QString>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

class QLabel;
class QListWidget;

namespace mr::ui {

class CollectionSession;
class VariableTable;

/// Edits the collection variables and the environments of a collection. The left list has
/// `Collection variables` first, then the environments; the right table edits the selected one.
/// Edits are kept in drafts and written by `apply` through the session (declarations by
/// `updateEnvironmentVariables` / `updateCollectionVariables`, current values by
/// `setCurrentValue`). When the session reports a change (an external edit), every list whose
/// content on disk changed is replaced as a whole, so a stale draft never overwrites it; drafts of
/// lists that did not change are kept.
class EnvironmentEditor : public QDialog {
    Q_OBJECT
  public:
    /// Opens the editor for `session` (which must outlive it).
    explicit EnvironmentEditor(CollectionSession* session, QWidget* parent = nullptr);

    /// Destroys the editor.
    ~EnvironmentEditor() override;

    /// Writes every edited list. False (the dialog stays open, the reason is shown in the dialog
    /// and reported by the session) if something cannot be saved.
    bool apply();

    /// Applies, then closes the dialog when that worked.
    void accept() override;

    /// Adds an environment named `name` and selects it; false if the session refuses.
    bool addEnvironment(const QString& name);
    /// Renames the selected environment; false if none is selected or the session refuses.
    bool renameSelected(const QString& name);
    /// Duplicates the selected environment and selects the copy.
    bool duplicateSelected();
    /// Deletes the selected environment (its files; the caller asks for confirmation).
    bool deleteSelected();

  private:
    struct Draft {
        std::vector<core::Variable> variables;
        core::LocalValues current;
        std::vector<core::Variable> baseVariables;
        core::LocalValues baseCurrent;
    };

    void onSessionChanged();
    void onSelectionChanged();
    /// Merges the unsaved edits of `old` into `fresh`, a draft just read from the session whose\n
    /// /// base differs from `old`'s. Declared variables edited on both sides cannot merge:
    /// returns\n    /// false and `fresh` is left as the disk has it.\n    static bool
    /// mergeInto(Draft& fresh, const Draft& old); Merges the unsaved edits of `old` into `fresh`, a
    /// draft just read from the session whose base differs from `old`'s. Declared variables edited
    /// on both sides cannot merge: returns false and `fresh` is left as the disk has it.
    static bool mergeInto(Draft& fresh, const Draft& old);
    void refresh();
    void commitShown();
    void showDraft();
    void select(const std::string& key);
    [[nodiscard]] QString listName(const std::string& key) const;
    void updateButtons();
    void setError(const QString& text);
    void askNew();
    void askRename();
    void askDelete();
    [[nodiscard]] Draft sessionDraft(const std::string& key) const;
    [[nodiscard]] std::vector<std::string> keys() const;
    [[nodiscard]] bool applyList(const std::string& key, const Draft& draft);

    QPointer<CollectionSession> session_;
    QListWidget* list_;
    VariableTable* table_;
    QLabel* error_;
    /// By list: "" is the collection variables, else the environment slug.
    std::map<std::string, Draft> drafts_;
    std::string shown_;
    bool refreshing_ = false;
    bool applying_ = false;
    /// A rename or delete started here is under way: the environment that goes away is not an
    /// outside deletion.
    bool ownChange_ = false;
    /// Display name of each environment slug as the list showed it last (for a message about one
    /// that is gone).
    QHash<QString, QString> shownNames_;
};

/// Edits the app-level global variables and saves them to `globals.yaml`.
class GlobalsDialog : public QDialog {
    Q_OBJECT
  public:
    /// Shows `globals`; `file` is where `apply` writes them. `live`, when given, returns the
    /// globals as they are now: `apply` merges only the rows the user changed (against the
    /// globals shown when the dialog opened, or when it last applied) into them, so values a
    /// script set meanwhile survive.
    GlobalsDialog(const core::Globals& globals, std::filesystem::path file,
                  QWidget* parent = nullptr, std::function<core::Globals()> live = {});

    /// Destroys the dialog.
    ~GlobalsDialog() override;

    /// Saves the edited globals (creating the directory if needed). False, with the reason shown
    /// in the dialog, if they cannot be written.
    bool apply();

    /// Applies, then closes the dialog when that worked.
    void accept() override;

  signals:
    /// The globals were written; emitted by `apply` with the saved content.
    void saved(mr::core::Globals globals);

  private:
    std::filesystem::path file_;
    core::Globals original_;
    std::function<core::Globals()> live_;
    VariableTable* table_;
    QLabel* error_;
};

} // namespace mr::ui
