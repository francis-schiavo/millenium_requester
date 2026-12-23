#pragma once

#include "variable_highlight.h"

#include <QStringList>
#include <QTableWidget>
#include <vector>

class QPushButton;

namespace mr::ui {

/// Editable table of rows with an enable checkbox in the first cell and an always-present empty
/// trailing row (typing in it adds a row). With a file toggle, a last column holds a checkable
/// "File…" button per row.
class FieldTable : public QTableWidget {
    Q_OBJECT
  public:
    /// One row: the checkbox state, one text per text column and the file toggle.
    struct Row {
        bool enabled = true;
        QStringList cells;
        bool isFile = false;
    };

    /// Builds a table with one text column per label and, with `fileToggle`, a file column.
    explicit FieldTable(const QStringList& labels, bool fileToggle = false,
                        QWidget* parent = nullptr);

    /// Replaces all rows (and adds the empty trailing row). Does not emit `changed`.
    void setRows(const std::vector<Row>& rows);

    /// The non-empty rows in order (the empty trailing row is left out).
    [[nodiscard]] std::vector<Row> rows() const;

    /// Sets the text of one cell as a user edit would (emits `changed`).
    void setCellText(int row, int column, const QString& text);

    /// The file toggle button of `row`, or null without file toggle.
    [[nodiscard]] QPushButton* fileButton(int row) const;

    /// Marks rows that have content but no name (red name cell, tooltip) because `rows()`
    /// owners drop them when saving; `nameHint` is emitted while there are such rows.
    void setWarnNamelessRows(bool on);

    /// The text of the tooltip and status hint for a row without a name.
    [[nodiscard]] static QString namelessHint();

    /// Colours the `{{variables}}` of the first `columns` text columns (every text column when
    /// negative) while shown and while edited (`kResolvedColour`, `kUnresolvedColour` underlined),
    /// explains them in tooltips and gives their cell editors the `{{` completion popup. The
    /// file toggle column and the columns after `columns` are left alone. `lookup` and `lister`
    /// are called each time they are needed.
    void setVariableSupport(VariableLookup lookup, VariableLister lister, int columns = -1);

    /// Recomputes the colours of the cells and of an open cell editor (after the variables
    /// changed).
    void refreshVariables();

    /// The placeholders of cell (`row`, `column`) as they are coloured; empty for a cell without
    /// variable support.
    [[nodiscard]] std::vector<VariableSpan> cellSpans(int row, int column) const;

    /// True when the text cells of `column` have variable support.
    [[nodiscard]] bool hasVariableSupport(int column) const;

  signals:
    /// The user changed a cell, a checkbox or a file toggle.
    void changed();
    /// The user clicked a file toggle that is now on; the owner may offer a file dialog.
    void fileBrowseRequested(int row);
    /// After a change, at least one row has content but no name; `message` says they are not
    /// saved.
    void nameHint(const QString& message);

  private:
    class VariableDelegate;

    [[nodiscard]] bool isEmptyRow(int row) const;
    void appendRow(const Row& row);
    void ensureTrailingRow();
    void onItemChanged();
    void markNamelessRows();

    int textColumns_;
    bool fileToggle_;
    VariableLookup lookup_;
    VariableLister lister_;
    int variableColumns_ = 0;
    VariableDelegate* delegate_ = nullptr;
    bool populating_ = false;
    bool warnNameless_ = false;
};

} // namespace mr::ui
