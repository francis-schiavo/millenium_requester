#include "mr/ui/cookies_dialog.h"

#include "manual_window.h"
#include "mr/core/cookies.h"
#include "mr/ui/cookie_jars.h"

#include <QAbstractItemView>
#include <QDateTime>
#include <QDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QModelIndex>
#include <QPushButton>
#include <QString>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <array>
#include <functional>
#include <set>
#include <utility>

namespace mr::ui {

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): collection key then environment
CookiesDialog::CookiesDialog(CookieJars* jars, QString collectionKey, QString envSlug,
                             const QString& scopeLabel, QWidget* parent)
    : QDialog(parent), jars_(jars), collectionKey_(std::move(collectionKey)),
      envSlug_(std::move(envSlug)) {
    setHelpTopic(this, QStringLiteral("09-history-and-cookies.md"));
    setWindowTitle("Cookies - " + scopeLabel);
    resize(640, 360);
    auto* layout = new QVBoxLayout(this);
    table_ = new QTableWidget(0, 6);
    table_->setObjectName("cookieTable");
    table_->setHorizontalHeaderLabels({"Domain", "Path", "Name", "Value", "Expires", "Secure"});
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->setVisible(false);
    table_->horizontalHeader()->setStretchLastSection(false);
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    layout->addWidget(table_);

    auto* buttons = new QHBoxLayout;
    auto* del = new QPushButton("&Delete");
    del->setObjectName("deleteButton");
    auto* all = new QPushButton("Clear &All");
    all->setObjectName("clearAllButton");
    auto* close = new QPushButton("Close");
    close->setObjectName("closeButton");
    close->setDefault(true);
    buttons->addWidget(del);
    buttons->addWidget(all);
    buttons->addStretch(1);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(del, &QPushButton::clicked, this, &CookiesDialog::deleteSelected);
    connect(all, &QPushButton::clicked, this, &CookiesDialog::clearAll);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(jars_, &CookieJars::changed, this, [this](const QString& key, const QString& env) {
        if (key == collectionKey_ && env == envSlug_) {
            refresh();
        }
    });
    refresh();
}

void CookiesDialog::refresh() {
    const auto& cookies = jars_->jarFor(collectionKey_, envSlug_);
    table_->setRowCount(static_cast<int>(cookies.size()));
    int row = 0;
    for (const core::Cookie& c : cookies) {
        const QString expires =
            c.expires == 0 ? QString("Session")
                           : QDateTime::fromSecsSinceEpoch(c.expires).toString(Qt::ISODate);
        const std::array<QString, 6> cells = {QString::fromStdString(c.domain),
                                              QString::fromStdString(c.path),
                                              QString::fromStdString(c.name),
                                              QString::fromStdString(c.value),
                                              expires,
                                              c.secure ? "Yes" : "No"};
        for (int col = 0; col < 6; ++col) {
            table_->setItem(row, col, new QTableWidgetItem(cells[col]));
        }
        ++row;
    }
    table_->resizeColumnsToContents();
}

void CookiesDialog::deleteSelected() {
    std::set<int, std::greater<>> rows; // from the bottom, so indices stay valid
    for (const QModelIndex& index : table_->selectionModel()->selectedRows()) {
        rows.insert(index.row());
    }
    for (const int row : rows) {
        jars_->removeAt(collectionKey_, envSlug_, row);
    }
}

void CookiesDialog::clearAll() { jars_->clear(collectionKey_, envSlug_); }

} // namespace mr::ui
