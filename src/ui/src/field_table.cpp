#include "field_table.h"

#include <QBrush>
#include <QColor>
#include <QHeaderView>
#include <QPushButton>

namespace mr::ui {

FieldTable::FieldTable(const QStringList& labels, bool fileToggle, QWidget* parent)
    : QTableWidget(0, static_cast<int>(labels.size()) + (fileToggle ? 1 : 0), parent),
      textColumns_(static_cast<int>(labels.size())), fileToggle_(fileToggle) {
    QStringList all = labels;
    if (fileToggle) {
        all << "File";
    }
    setHorizontalHeaderLabels(all);
    verticalHeader()->hide();
    if (fileToggle) {
        horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    } else {
        horizontalHeader()->setStretchLastSection(true);
    }
    connect(this, &QTableWidget::itemChanged, this, [this] { onItemChanged(); });
    setRows({});
}

bool FieldTable::isEmptyRow(int row) const {
    for (int c = 0; c < textColumns_; ++c) {
        const QTableWidgetItem* cell = item(row, c);
        if (cell != nullptr && !cell->text().isEmpty()) {
            return false;
        }
    }
    const QPushButton* button = fileButton(row);
    return button == nullptr || !button->isChecked();
}

QPushButton* FieldTable::fileButton(int row) const {
    return fileToggle_ ? qobject_cast<QPushButton*>(cellWidget(row, textColumns_)) : nullptr;
}

void FieldTable::appendRow(const Row& row) {
    const bool wasPopulating = populating_;
    populating_ = true;
    const int index = rowCount();
    setRowCount(index + 1);
    for (int c = 0; c < textColumns_; ++c) {
        auto* cell = new QTableWidgetItem(c < row.cells.size() ? row.cells.at(c) : QString());
        if (c == 0) {
            cell->setFlags(cell->flags() | Qt::ItemIsUserCheckable);
            cell->setCheckState(row.enabled ? Qt::Checked : Qt::Unchecked);
        }
        setItem(index, c, cell);
    }
    if (fileToggle_) {
        auto* button = new QPushButton("File…");
        button->setObjectName("fileToggle");
        button->setCheckable(true);
        button->setChecked(row.isFile);
        setCellWidget(index, textColumns_, button);
        connect(button, &QPushButton::toggled, this, [this] {
            if (!populating_) {
                markNamelessRows();
                emit changed();
            }
        });
        connect(button, &QPushButton::clicked, this, [this, button](bool checked) {
            if (!checked) {
                return;
            }
            for (int r = 0; r < rowCount(); ++r) {
                if (cellWidget(r, textColumns_) == button) {
                    emit fileBrowseRequested(r);
                    return;
                }
            }
        });
    }
    populating_ = wasPopulating;
}

void FieldTable::setRows(const std::vector<Row>& rows) {
    populating_ = true;
    setRowCount(0);
    for (const Row& row : rows) {
        appendRow(row);
    }
    appendRow({});
    populating_ = false;
    markNamelessRows();
}

std::vector<FieldTable::Row> FieldTable::rows() const {
    std::vector<Row> result;
    for (int r = 0; r < rowCount(); ++r) {
        if (isEmptyRow(r)) {
            continue;
        }
        Row row;
        row.enabled = item(r, 0) == nullptr || item(r, 0)->checkState() == Qt::Checked;
        for (int c = 0; c < textColumns_; ++c) {
            row.cells << (item(r, c) != nullptr ? item(r, c)->text() : QString());
        }
        const QPushButton* button = fileButton(r);
        row.isFile = button != nullptr && button->isChecked();
        result.push_back(row);
    }
    return result;
}

void FieldTable::setCellText(int row, int column, const QString& text) {
    if (item(row, column) != nullptr) {
        item(row, column)->setText(text);
    }
}

void FieldTable::ensureTrailingRow() {
    if (rowCount() == 0 || !isEmptyRow(rowCount() - 1)) {
        appendRow({});
    }
}

void FieldTable::onItemChanged() {
    if (populating_) {
        return;
    }
    ensureTrailingRow();
    markNamelessRows();
    emit changed();
}

QString FieldTable::namelessHint() { return "Rows without a name are not saved"; }

void FieldTable::setWarnNamelessRows(bool on) {
    warnNameless_ = on;
    markNamelessRows();
}

void FieldTable::markNamelessRows() {
    if (!warnNameless_) {
        return;
    }
    const bool wasPopulating = populating_;
    populating_ = true; // painting a cell is not an edit
    bool any = false;
    for (int r = 0; r < rowCount(); ++r) {
        QTableWidgetItem* name = item(r, 0);
        if (name == nullptr) {
            continue;
        }
        const bool nameless = !isEmptyRow(r) && name->text().trimmed().isEmpty();
        any = any || nameless;
        name->setBackground(nameless ? QBrush(QColor(255, 160, 160)) : QBrush());
        name->setToolTip(nameless ? namelessHint() : QString());
    }
    populating_ = wasPopulating;
    if (any && !populating_) {
        emit nameHint(namelessHint());
    }
}

} // namespace mr::ui
