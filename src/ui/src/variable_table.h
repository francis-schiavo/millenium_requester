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

    /// Replaces the content: `variables` and the current values of those names (other entries of
    /// `current` are ignored).
    void load(const std::vector<core::Variable>& variables, const core::LocalValues& current);

    /// The declared variables (rows with a name; secrets have an empty stored value).
    [[nodiscard]] std::vector<core::Variable> variables() const;

    /// The current values that are set (an empty string counts as set), by variable name.
    [[nodiscard]] core::LocalValues currentValues() const;

    /// Why the table cannot be saved (a duplicate name, a value without a name); empty if it can.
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

    bool loading_ = false;
    bool busy_ = false;
};

} // namespace mr::ui
