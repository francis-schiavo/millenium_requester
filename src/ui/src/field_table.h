#pragma once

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

  signals:
    /// The user changed a cell, a checkbox or a file toggle.
    void changed();
    /// The user clicked a file toggle that is now on; the owner may offer a file dialog.
    void fileBrowseRequested(int row);

  private:
    [[nodiscard]] bool isEmptyRow(int row) const;
    void appendRow(const Row& row);
    void ensureTrailingRow();
    void onItemChanged();

    int textColumns_;
    bool fileToggle_;
    bool populating_ = false;
};

} // namespace mr::ui
