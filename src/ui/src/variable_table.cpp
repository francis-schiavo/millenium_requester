#include "variable_table.h"

#include "mr/core/environment.h"
#include "mr/core/variables.h"

#include <QAbstractItemView>
#include <QBrush>
#include <QColor>
#include <QContextMenuEvent>
#include <QFont>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QModelIndex>
#include <QObject>
#include <QSet>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTableWidgetItem>
#include <QWidget>
#include <algorithm>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

/// What the Current column shows for a secret.
const QString kMask = QString::fromUtf8("\u2022\u2022\u2022\u2022\u2022\u2022");

/// Role used only to make the table repaint a cell (bold depends on the stored cell).
constexpr int kRefreshRole = Qt::UserRole + 9;

/// Role on a Name cell that marks a local-only row (a current value with no declaration).
constexpr int kLocalOnlyRole = Qt::UserRole + 10;

/// The Current column's cell: remembers whether a value is set (so `""` differs from unset).
class CurrentItem : public QTableWidgetItem {
  public:
    CurrentItem(const VariableTable* owner) : owner_(owner) {
        setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
    }

    [[nodiscard]] bool isSet() const { return set_; }
    [[nodiscard]] const QString& value() const { return value_; }
    [[nodiscard]] bool revealed() const { return revealed_; }

    /// Sets (or, with `isSet` false, clears) the value.
    void assign(const QString& value, bool isSet) {
        value_ = isSet ? value : QString();
        set_ = isSet;
        QTableWidgetItem::setData(Qt::EditRole, value_); // notifies the table
    }

    void setRevealed(bool revealed) {
        revealed_ = revealed;
        refresh();
    }

    void refresh() { QTableWidgetItem::setData(kRefreshRole, ++counter_); }

    [[nodiscard]] QVariant data(int role) const override {
        switch (role) {
        case Qt::DisplayRole:
            return masked() ? kMask : value_;
        case Qt::EditRole:
            return value_;
        case Qt::FontRole: {
            QFont f = tableWidget() != nullptr ? tableWidget()->font() : QFont();
            f.setBold(set_ && differsFromStored());
            return f;
        }
        case Qt::ToolTipRole:
            return set_ && value_.isEmpty() ? QVariant(QString("Set to an empty value"))
                                            : QVariant();
        default:
            return QTableWidgetItem::data(role);
        }
    }

    void setData(int role, const QVariant& v) override {
        if (role == Qt::EditRole || role == Qt::DisplayRole) {
            // Typing text sets the value; clearing the cell means "not set".
            assign(v.toString(), !v.toString().isEmpty());
            return;
        }
        QTableWidgetItem::setData(role, v);
    }

  private:
    [[nodiscard]] bool isSecret() const {
        const QTableWidgetItem* box =
            tableWidget() != nullptr ? tableWidget()->item(row(), VariableTable::Secret) : nullptr;
        return box != nullptr && box->checkState() == Qt::Checked;
    }
    [[nodiscard]] bool masked() const {
        return set_ && !value_.isEmpty() && isSecret() && !revealed_ &&
               !owner_->property("showSecrets").toBool();
    }
    [[nodiscard]] bool differsFromStored() const {
        const QTableWidgetItem* stored =
            tableWidget() != nullptr ? tableWidget()->item(row(), VariableTable::Stored) : nullptr;
        return stored == nullptr || stored->text() != value_;
    }

    const VariableTable* owner_;
    QString value_;
    bool set_ = false;
    bool revealed_ = false;
    int counter_ = 0;
};

/// Edits a masked value with password echo.
class CurrentDelegate : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                          const QModelIndex& index) const override {
        QWidget* editor = QStyledItemDelegate::createEditor(parent, option, index);
        if (auto* line = qobject_cast<QLineEdit*>(editor);
            line != nullptr && index.data(Qt::DisplayRole).toString() == kMask) {
            line->setEchoMode(QLineEdit::Password);
        }
        return editor;
    }
};

} // namespace

VariableTable::VariableTable(QWidget* parent) : QTableWidget(0, 4, parent) {
    setHorizontalHeaderLabels({"Name", "Stored value", "Current value", "Secret"});
    horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    horizontalHeader()->setSectionResizeMode(Secret, QHeaderView::ResizeToContents);
    verticalHeader()->setVisible(false);
    setSelectionBehavior(QAbstractItemView::SelectItems);
    setItemDelegateForColumn(Current, new CurrentDelegate(this));
    setProperty("showSecrets", false);
    // Values (masked ones included) never leave the table as dragged mime data.
    setDragEnabled(false);
    setAcceptDrops(false);
    connect(this, &QTableWidget::itemChanged, this, &VariableTable::onItemChanged);
    ensureTrailingRow();
}

void VariableTable::makeRow(int row) {
    const bool was = loading_;
    loading_ = true;
    insertRow(row);
    setItem(row, Name, new QTableWidgetItem);
    setItem(row, Stored, new QTableWidgetItem);
    setItem(row, Current, new CurrentItem(this));
    auto* box = new QTableWidgetItem;
    box->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    box->setCheckState(Qt::Unchecked);
    setItem(row, Secret, box);
    loading_ = was;
}

bool VariableTable::rowBlank(int row) const {
    const auto* cur = static_cast<const CurrentItem*>(item(row, Current));
    return item(row, Name)->text().isEmpty() && item(row, Stored)->text().isEmpty() &&
           !cur->isSet() && item(row, Secret)->checkState() != Qt::Checked;
}

void VariableTable::ensureTrailingRow() {
    if (rowCount() == 0 || !rowBlank(rowCount() - 1)) {
        makeRow(rowCount());
    }
}

void VariableTable::load(const std::vector<core::Variable>& variables,
                         const core::LocalValues& current) {
    loading_ = true;
    setRowCount(0);
    for (const core::Variable& v : variables) {
        const int row = rowCount();
        makeRow(row);
        item(row, Name)->setText(QString::fromStdString(v.name));
        item(row, Stored)->setText(QString::fromStdString(v.value));
        item(row, Secret)->setCheckState(v.secret ? Qt::Checked : Qt::Unchecked);
        const auto it = current.find(v.name);
        if (it != current.end()) {
            static_cast<CurrentItem*>(item(row, Current))
                ->assign(QString::fromStdString(it->second), true);
        }
        if (v.secret) {
            item(row, Stored)->setText({});
            item(row, Stored)->setFlags(Qt::ItemIsSelectable);
        }
    }
    // Current values of names nothing declares: shown as local-only rows so they can be seen,
    // declared or deleted.
    for (const auto& [name, value] : current) {
        const bool declared = std::ranges::any_of(
            variables, [&name](const core::Variable& v) { return v.name == name; });
        if (declared) {
            continue;
        }
        const int row = rowCount();
        makeRow(row);
        item(row, Name)->setText(QString::fromStdString(name));
        static_cast<CurrentItem*>(item(row, Current))->assign(QString::fromStdString(value), true);
        markLocalOnly(row, true);
    }
    loading_ = false;
    ensureTrailingRow();
    for (int row = 0; row < rowCount(); ++row) {
        refreshNameCell(row);
    }
}

std::vector<core::Variable> VariableTable::variables() const {
    std::vector<core::Variable> out;
    for (int row = 0; row < rowCount(); ++row) {
        const QString name = item(row, Name)->text();
        if (name.isEmpty() || isLocalOnly(row)) {
            continue;
        }
        const bool secret = item(row, Secret)->checkState() == Qt::Checked;
        out.push_back(core::Variable{.name = name.toStdString(),
                                     .value = secret ? std::string()
                                                     : item(row, Stored)->text().toStdString(),
                                     .secret = secret});
    }
    return out;
}

core::LocalValues VariableTable::currentValues() const {
    core::LocalValues out;
    for (int row = 0; row < rowCount(); ++row) {
        const QString name = item(row, Name)->text();
        const auto* cur = static_cast<const CurrentItem*>(item(row, Current));
        if (!name.isEmpty() && cur->isSet()) {
            out[name.toStdString()] = cur->value().toStdString();
        }
    }
    return out;
}

void VariableTable::setScopeName(const QString& name) { scopeName_ = name; }

bool VariableTable::isLocalOnly(int row) const {
    return row >= 0 && row < rowCount() && item(row, Name)->data(kLocalOnlyRole).toBool();
}

void VariableTable::markLocalOnly(int row, bool localOnly) {
    QTableWidgetItem* name = item(row, Name);
    const bool was = loading_;
    loading_ = true;
    QFont font = name->font();
    font.setItalic(localOnly);
    name->setFont(font);
    name->setToolTip(localOnly ? "Set on this machine only (not declared in " + scopeName_ + ")"
                               : QString());
    // Nothing but the current value counts on an undeclared row, until it is declared.
    item(row, Stored)
        ->setFlags(localOnly ? Qt::ItemIsSelectable
                             : Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
    item(row, Secret)
        ->setFlags(localOnly ? Qt::ItemIsSelectable
                             : Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    name->setData(kLocalOnlyRole, localOnly);
    loading_ = was;
    refreshNameCell(row);
}

void VariableTable::refreshNameCell(int row) {
    QTableWidgetItem* name = item(row, Name);
    const bool was = loading_;
    loading_ = true;
    const QString text = name->text();
    const bool bad = !text.isEmpty() && !core::isValidVariableName(text.toStdString());
    name->setForeground(bad ? QBrush(QColor(Qt::red)) : QBrush());
    if (bad) {
        name->setToolTip(QString::fromUtf8(core::kVariableNameRule.data(),
                                           static_cast<qsizetype>(core::kVariableNameRule.size())));
    } else {
        name->setToolTip(isLocalOnly(row)
                             ? "Set on this machine only (not declared in " + scopeName_ + ")"
                             : QString());
    }
    loading_ = was;
}

void VariableTable::declare(int row) {
    if (isLocalOnly(row)) {
        markLocalOnly(row, false);
        emit edited();
    }
}

QString VariableTable::problem() const {
    QSet<QString> seen;
    for (int row = 0; row < rowCount(); ++row) {
        const QString name = item(row, Name)->text();
        if (name.isEmpty()) {
            if (!rowBlank(row)) {
                return "A variable has a value but no name";
            }
            continue;
        }
        if (seen.contains(name)) {
            return "The variable \"" + name + "\" is listed twice";
        }
        seen.insert(name);
    }
    for (int row = 0; row < rowCount(); ++row) {
        const QString name = item(row, Name)->text();
        if (!name.isEmpty() && !core::isValidVariableName(name.toStdString())) {
            return "Variable \"" + name + "\": " +
                   QString::fromUtf8(core::kVariableNameRule.data(),
                                     static_cast<qsizetype>(core::kVariableNameRule.size()));
        }
    }
    return {};
}

void VariableTable::setShowSecrets(bool show) {
    setProperty("showSecrets", show);
    for (int row = 0; row < rowCount(); ++row) {
        static_cast<CurrentItem*>(item(row, Current))->refresh();
    }
}

void VariableTable::setSecret(int row, bool secret) {
    if (row >= 0 && row < rowCount()) {
        item(row, Secret)->setCheckState(secret ? Qt::Checked : Qt::Unchecked);
    }
}

void VariableTable::setCurrentEmpty(int row) {
    if (row >= 0 && row < rowCount()) {
        static_cast<CurrentItem*>(item(row, Current))->assign({}, true);
    }
}

void VariableTable::resetCurrent(int row) {
    if (row >= 0 && row < rowCount()) {
        static_cast<CurrentItem*>(item(row, Current))->assign({}, false);
    }
}

void VariableTable::toggleReveal(int row) {
    if (row >= 0 && row < rowCount()) {
        auto* cur = static_cast<CurrentItem*>(item(row, Current));
        cur->setRevealed(!cur->revealed());
    }
}

void VariableTable::deleteRow(int row) {
    if (row >= 0 && row < rowCount()) {
        removeRow(row);
        ensureTrailingRow();
        emit edited();
    }
}

QString VariableTable::shownCurrent(int row) const {
    return row >= 0 && row < rowCount() ? item(row, Current)->data(Qt::DisplayRole).toString()
                                        : QString();
}

void VariableTable::applySecret(int row) {
    auto* cur = static_cast<CurrentItem*>(item(row, Current));
    QTableWidgetItem* stored = item(row, Stored);
    if (item(row, Secret)->checkState() == Qt::Checked) {
        // The value is never lost and never stays in the tracked file: the current value (else
        // the stored one) becomes the current value.
        if (cur->isSet() || !stored->text().isEmpty()) {
            cur->assign(cur->isSet() ? cur->value() : stored->text(), true);
        }
        stored->setText({});
        stored->setFlags(Qt::ItemIsSelectable);
    } else {
        stored->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
    }
    cur->refresh();
}

void VariableTable::onItemChanged(QTableWidgetItem* changed) {
    if (loading_ || busy_) {
        return;
    }
    busy_ = true;
    const int row = changed->row();
    if (changed->column() == Name) {
        refreshNameCell(row);
    }
    if (changed->column() == Secret) {
        applySecret(row);
    } else if (changed->column() == Stored) {
        static_cast<CurrentItem*>(item(row, Current))->refresh();
    }
    ensureTrailingRow();
    busy_ = false;
    emit edited();
}

void VariableTable::contextMenuEvent(QContextMenuEvent* event) {
    const int row = rowAt(event->pos().y());
    if (row < 0) {
        return;
    }
    QMenu menu(this);
    QAction* empty = menu.addAction("Set current value to empty");
    QAction* reset = menu.addAction("Reset current value");
    QAction* reveal = nullptr;
    if (item(row, Secret)->checkState() == Qt::Checked) {
        const bool shown = static_cast<CurrentItem*>(item(row, Current))->revealed();
        reveal = menu.addAction(shown ? "Hide value" : "Reveal value");
    }
    QAction* declareAction = isLocalOnly(row) ? menu.addAction("Declare") : nullptr;
    menu.addSeparator();
    QAction* remove = menu.addAction(isLocalOnly(row) ? "Delete (clear the value)" : "Delete row");
    QAction* chosen = menu.exec(event->globalPos());
    if (chosen == nullptr) {
        return;
    }
    if (chosen == empty) {
        setCurrentEmpty(row);
    } else if (chosen == reset) {
        resetCurrent(row);
    } else if (chosen == reveal) {
        toggleReveal(row);
    } else if (chosen == declareAction) {
        declare(row);
    } else if (chosen == remove) {
        deleteRow(row);
    }
}

} // namespace mr::ui
