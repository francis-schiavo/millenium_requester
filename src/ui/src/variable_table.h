/// @file
/// The editable variable table shared by the Environment editor and the Globals dialog.
#pragma once

#include "mr/core/environment.h"

#include <QString>
#include <QTableWidget>
#include <vector>

namespace mr::ui {

/// A table of variables with the columns `Name`, `Stored value`, `Current value` and `Secret`,
/// and always one empty trailing row. A secret row has no stored value (its cell is disabled and
/// empty) and shows its current value as `••••••` unless values are shown (everywhere, or for that
/// row through its context menu). An empty current cell means "not set"; the context menu sets it
/// to the empty string or resets it. A current value that differs from the stored one is bold.
class VariableTable : public QTableWidget {
    Q_OBJECT
  public:
    /// The columns, in order.
    enum Column : int { Name = 0, Stored = 1, Current = 2, Secret = 3 };

    /// Builds an empty table (one blank row).
    explicit VariableTable(QWidget* parent = nullptr);

    /// Replaces the content: `variables` and their current values. A current value whose name no
    /// variable declares becomes a local-only row (name in italics, tooltip "Set on this machine
    /// only (not declared in the collection)"); `variables()` leaves those rows out and
    /// `currentValues()` includes them.
    void load(const std::vector<core::Variable>& variables, const core::LocalValues& current);

    /// Names the scope the table edits in the local-only tooltip ("the collection" by default,
    /// "Globals" for the globals dialog). Set before `load`.
    void setScopeName(const QString& name);

    /// True when `row` is a local-only row (a current value with no declaration).
    [[nodiscard]] bool isLocalOnly(int row) const;

    /// Declares the local-only row `row`: a non-secret variable with an empty stored value; its
    /// current value stays. Does nothing for other rows.
    void declare(int row);

    /// The declared variables (rows with a name; secrets have an empty stored value).
    [[nodiscard]] std::vector<core::Variable> variables() const;

    /// The current values that are set (an empty string counts as set), by variable name.
    [[nodiscard]] core::LocalValues currentValues() const;

    /// Why the table cannot be saved (a duplicate name, a value without a name,
    /// then a name that is not snake_case: `Variable "<name>": <rule>`; local-only rows count);
    /// empty if it can.
    [[nodiscard]] QString problem() const;

    /// Shows secret values in clear text (true) or masked.
    void setShowSecrets(bool show);

    /// Marks row `row` secret or not. Marking moves the value into the current value; unmarking
    /// leaves the stored value empty.
    void setSecret(int row, bool secret);

    /// Sets the current value of `row` to the empty string ("set", not "unset").
    void setCurrentEmpty(int row);

    /// Clears the current value of `row` (unset).
    void resetCurrent(int row);

    /// Shows or hides the secret value of `row` only.
    void toggleReveal(int row);

    /// Removes `row` (the trailing blank row stays).
    void deleteRow(int row);

    /// The current value of `row` as displayed (masked for a secret).
    [[nodiscard]] QString shownCurrent(int row) const;

  signals:
    /// The user changed something.
    void edited();

  protected:
    /// Context menu: empty / reset current value, reveal, delete row.
    void contextMenuEvent(QContextMenuEvent* event) override;

  private:
    void makeRow(int row);
    void ensureTrailingRow();
    [[nodiscard]] bool rowBlank(int row) const;
    void onItemChanged(QTableWidgetItem* item);
    void applySecret(int row);
    void markLocalOnly(int row, bool localOnly);
    void refreshNameCell(int row);

    QString scopeName_ = "the collection";
    bool loading_ = false;
    bool busy_ = false;
};

} // namespace mr::ui
