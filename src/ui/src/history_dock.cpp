#include "mr/ui/history_dock.h"

#include "manual_window.h"
#include "method_colors.h"
#include "method_delegate.h"
#include "mr/core/history.h"
#include "mr/ui/history_store.h"

#include <QDateTime>
#include <QDockWidget>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>
#include <QWidget>
#include <cstddef>

namespace mr::ui {

HistoryDock::HistoryDock(HistoryStore* store, QWidget* parent)
    : QDockWidget("History", parent), store_(store) {
    setHelpTopic(this, QStringLiteral("09-history-and-cookies.md"));
    setObjectName("historyDock");
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(4, 4, 4, 4);
    filter_ = new QLineEdit;
    filter_->setObjectName("historyFilter");
    filter_->setPlaceholderText("Filter");
    filter_->setClearButtonEnabled(true);
    list_ = new QListWidget;
    list_->setObjectName("historyList");
    list_->setItemDelegate(new detail::MethodDelegate(list_));
    auto* clear = new QPushButton("Clear History");
    clear->setObjectName("clearHistoryButton");
    layout->addWidget(filter_);
    layout->addWidget(list_, 1);
    layout->addWidget(clear);
    setWidget(body);

    connect(filter_, &QLineEdit::textChanged, this, [this] { applyFilter(); });
    connect(list_, &QListWidget::itemDoubleClicked, this, &HistoryDock::onActivated);
    connect(clear, &QPushButton::clicked, this, [this] {
        store_->clear();
        emit statusMessage("History cleared");
    });
    const auto refreshIfShown = [this] {
        if (filled_) {
            refresh();
        }
    };
    connect(store_, &HistoryStore::entryAdded, this, refreshIfShown);
    connect(store_, &HistoryStore::cleared, this, refreshIfShown);
    connect(store_, &HistoryStore::loaded, this, refreshIfShown);
}

QString HistoryDock::rowText(const core::HistoryEntry& entry) {
    const QString time = QDateTime::fromMSecsSinceEpoch(entry.sentAtMs).toString("HH:mm:ss");
    const QString status =
        entry.response ? QString::number(entry.response->status) : QString::fromUtf8("\u2014");
    QString text = time + "  " + QString::fromStdString(entry.request.method) + "  " + status +
                   "  " + QString::fromStdString(entry.request.url);
    if (!entry.response && !entry.error.empty()) {
        text += "  (" + QString::fromStdString(entry.error) + ")";
    }
    return text;
}

void HistoryDock::showEvent(QShowEvent* event) {
    QDockWidget::showEvent(event);
    if (!filled_) {
        filled_ = true;
        store_->requestLoad(); // on the writer thread; `loaded` refreshes the list
        refresh();
    }
}

void HistoryDock::refresh() {
    list_->clear();
    if (!store_->isLoaded()) {
        auto* note = new QListWidgetItem("Loading\u2026");
        note->setFlags(Qt::NoItemFlags);
        list_->addItem(note);
        return;
    }
    const auto& entries = store_->entries();
    for (std::size_t i = entries.size(); i-- > 0;) { // newest first
        auto* item = new QListWidgetItem(rowText(entries[i]));
        item->setData(Qt::UserRole, static_cast<qulonglong>(i));
        item->setData(detail::kMethodRole, QString::fromStdString(entries[i].request.method));
        list_->addItem(item);
    }
    applyFilter();
}

void HistoryDock::applyFilter() {
    const QString needle = filter_->text().trimmed();
    for (int row = 0; row < list_->count(); ++row) {
        QListWidgetItem* item = list_->item(row);
        item->setHidden(!needle.isEmpty() && !item->text().contains(needle, Qt::CaseInsensitive));
    }
}

void HistoryDock::onActivated(QListWidgetItem* item) {
    if (!item->data(Qt::UserRole).isValid()) {
        return; // the "Loading…" note
    }
    const auto& entries = store_->entries();
    const auto index = static_cast<std::size_t>(item->data(Qt::UserRole).toULongLong());
    if (index < entries.size()) {
        emit openRequested(entries[index]);
    }
}

} // namespace mr::ui
