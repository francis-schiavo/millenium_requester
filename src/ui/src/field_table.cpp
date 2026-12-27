#include "field_table.h"

#include "mr/core/environment.h"
#include "variable_completer.h"
#include "variable_highlight.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QEvent>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLineEdit>
#include <QList>
#include <QModelIndex>
#include <QObject>
#include <QPainter>
#include <QPointF>
#include <QPointer>
#include <QPushButton>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextCharFormat>
#include <QTextLayout>
#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

/// Cells longer than this are drawn without colours (laying out the whole text would be slow).
constexpr int kMaxColouredCellChars = 10000;

} // namespace

/// Draws the placeholders of the cells with variable support in colour, explains them in
/// tooltips and gives their editors the completion popup.
class FieldTable::VariableDelegate : public QStyledItemDelegate {
  public:
    explicit VariableDelegate(FieldTable* table) : QStyledItemDelegate(table), table_(table) {}

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        const std::vector<VariableSpan> spans =
            opt.text.size() > kMaxColouredCellChars
                ? std::vector<VariableSpan>{}
                : table_->cellSpans(index.row(), index.column());
        if (spans.empty()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        const QWidget* widget = opt.widget;
        const QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
        const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget);
        const QString text = opt.text;
        opt.text.clear(); // the background, check box and focus frame only
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);

        QTextLayout layout(text, opt.font);
        QTextOption textOption;
        textOption.setWrapMode(QTextOption::NoWrap);
        layout.setTextOption(textOption);
        QList<QTextLayout::FormatRange> formats;
        formats.reserve(static_cast<qsizetype>(spans.size()));
        for (const VariableSpan& span : spans) {
            formats.append(QTextLayout::FormatRange{
                .start = span.start, .length = span.length, .format = variableFormat(span.kind)});
        }
        layout.setFormats(formats);
        layout.beginLayout();
        QTextLine line = layout.createLine();
        line.setLineWidth(1.0e7);
        layout.endLayout();

        const QPalette::ColorGroup group =
            !opt.state.testFlag(QStyle::State_Enabled) ? QPalette::Disabled
            : opt.state.testFlag(QStyle::State_Active) ? QPalette::Normal
                                                       : QPalette::Inactive;
        const QPalette::ColorRole role =
            opt.state.testFlag(QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text;
        painter->save();
        painter->setClipRect(textRect);
        painter->setPen(opt.palette.color(group, role));
        const QPointF origin = textOrigin(textRect, line, widget);
        layout.draw(painter, origin);
        painter->restore();
    }

    bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                   const QModelIndex& index) override {
        if (event->type() == QEvent::ToolTip && table_->hasVariableSupport(index.column())) {
            QStyleOptionViewItem opt(option);
            initStyleOption(&opt, index);
            const QWidget* widget = opt.widget;
            const QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
            const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget);
            QTextLayout layout(opt.text, opt.font);
            layout.beginLayout();
            QTextLine line = layout.createLine();
            line.setLineWidth(1.0e7);
            layout.endLayout();
            const QPointF origin = textOrigin(textRect, line, widget);
            const int character =
                line.xToCursor(event->pos().x() - origin.x(), QTextLine::CursorOnCharacter);
            if (showVariableTooltip(opt.text, character, lookup_, false, FunctionUse::Allowed,
                                    event->globalPos())) {
                return true;
            }
        }
        return QStyledItemDelegate::helpEvent(event, view, option, index);
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        QStyledItemDelegate::setEditorData(editor, index);
        // Attached after the view installed this delegate's event filter, so the completer sees
        // Enter, Tab and Esc first: while its popup is shown they are its own, otherwise they
        // commit or cancel the cell as usual.
        auto* edit = qobject_cast<QLineEdit*>(editor);
        if (edit == nullptr || !table_->hasVariableSupport(index.column()) ||
            edit->findChild<VariableCompleter*>(QString(), Qt::FindDirectChildrenOnly) != nullptr) {
            return;
        }
        const QPointer<const VariableDelegate> self(this);
        attachVariableSupport(
            edit,
            [self](std::string_view name) {
                return self != nullptr && self->lookup_ ? self->lookup_(name)
                                                        : std::optional<core::VariableSource>();
            },
            [self] {
                return self != nullptr && self->lister_ ? self->lister_()
                                                        : std::vector<core::NamedVariable>();
            });
    }

    /// Uses `lookup` and `lister` for every cell with variable support.
    void setSupport(VariableLookup lookup, VariableLister lister) {
        lookup_ = std::move(lookup);
        lister_ = std::move(lister);
    }

    /// The colours of `text`.
    [[nodiscard]] std::vector<VariableSpan> spansOf(const QString& text) const {
        return lookup_ ? variableSpans(text, lookup_) : std::vector<VariableSpan>{};
    }

  private:
    /// Where the text of a cell starts: inside `textRect` after the style's text margin,
    /// vertically centred.
    static QPointF textOrigin(const QRect& textRect, const QTextLine& line, const QWidget* widget) {
        const QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
        const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, widget) + 1;
        return {static_cast<qreal>(textRect.left() + margin),
                textRect.top() + ((textRect.height() - line.height()) / 2.0)};
    }

    FieldTable* table_;
    VariableLookup lookup_;
    VariableLister lister_;
};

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

void FieldTable::setVariableSupport(VariableLookup lookup, VariableLister lister, int columns) {
    variableColumns_ = columns < 0 ? textColumns_ : std::min(columns, textColumns_);
    if (delegate_ == nullptr) {
        delegate_ = new VariableDelegate(this);
        setItemDelegate(delegate_);
    }
    delegate_->setSupport(std::move(lookup), std::move(lister));
    refreshVariables();
}

void FieldTable::refreshVariables() {
    for (UrlVariableHighlighter* highlighter :
         viewport()->findChildren<UrlVariableHighlighter*>()) {
        highlighter->refresh();
    }
    viewport()->update();
}

bool FieldTable::hasVariableSupport(int column) const {
    return column >= 0 && column < variableColumns_;
}

std::vector<VariableSpan> FieldTable::cellSpans(int row, int column) const {
    const QTableWidgetItem* cell = item(row, column);
    if (delegate_ == nullptr || cell == nullptr || !hasVariableSupport(column)) {
        return {};
    }
    return delegate_->spansOf(cell->text());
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
