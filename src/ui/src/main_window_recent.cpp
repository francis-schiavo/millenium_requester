#include "collection_wiring.h"
#include "mr/ui/app_state.h"
#include "mr/ui/main_window.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <utility>

namespace mr::ui {

namespace {

/// Menu text for `dir`: `&` doubled so that paths do not get mnemonics.
QString menuText(const QString& dir) {
    QString text = dir;
    text.replace('&', "&&");
    return text;
}

} // namespace

void MainWindow::buildRecentMenu(QMenu* file) {
    recentMenu_ = file->addMenu("Recent &Collections");
    recentMenu_->setObjectName("recentCollectionsMenu");
    // The fixed items live as long as the menu: an entry or command may be what is being
    // triggered while the list is rebuilt.
    recentSeparator_ = recentMenu_->addSeparator();
    forgetMissingAction_ = recentMenu_->addAction("Forget Missing Collections");
    forgetMissingAction_->setObjectName("forgetMissingAction");
    connect(forgetMissingAction_, &QAction::triggered, this,
            [this] { forgetMissingCollections(); });
    QAction* clear = recentMenu_->addAction("Clear Recent List");
    clear->setObjectName("clearRecentAction");
    connect(clear, &QAction::triggered, this, [this] {
        if (settings_ != nullptr) {
            AppState(*settings_).clearRecentCollections();
        }
        rebuildRecentMenu();
    });
    connect(recentMenu_, &QMenu::aboutToShow, this, [this] { rebuildRecentMenu(); });
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    for (QAction* entry : std::as_const(recentEntries_)) {
        recentMenu_->removeAction(entry);
        entry->deleteLater(); // it may be the action being triggered right now
    }
    recentEntries_.clear();
    QStringList dirs;
    if (settings_ != nullptr) {
        dirs = AppState(*settings_).recentCollections();
    }
    // Collections remembered as open but missing at start are listed too, after the recent ones.
    QStringList keys;
    for (const QString& dir : std::as_const(dirs)) {
        keys << CollectionWiring::key(dir);
    }
    for (const QString& dir : std::as_const(unopened_)) {
        if (!keys.contains(CollectionWiring::key(dir))) {
            keys << CollectionWiring::key(dir);
            dirs << dir;
        }
    }
    bool anyMissing = false;
    for (const QString& dir : std::as_const(dirs)) {
        const bool found = QFileInfo(dir).isDir();
        anyMissing = anyMissing || !found;
        auto* entry =
            new QAction(menuText(found ? dir : dir + QStringLiteral(" (not found)")), recentMenu_);
        entry->setEnabled(found);
        entry->setData(dir);
        connect(entry, &QAction::triggered, this, [this, dir] { openCollection(dir); });
        recentMenu_->insertAction(recentSeparator_, entry);
        recentEntries_ << entry;
    }
    recentSeparator_->setVisible(!dirs.isEmpty());
    forgetMissingAction_->setEnabled(anyMissing);
}

void MainWindow::rememberRecent(const QString& dir) {
    if (settings_ != nullptr) {
        AppState(*settings_).addRecentCollection(dir);
    }
    rebuildRecentMenu();
}

void MainWindow::forgetMissingCollections() {
    QStringList missing;
    if (settings_ != nullptr) {
        for (const QString& dir : AppState(*settings_).recentCollections()) {
            if (!QFileInfo(dir).isDir()) {
                missing << dir;
            }
        }
    }
    QStringList stillThere;
    for (const QString& dir : std::as_const(unopened_)) {
        if (QFileInfo(dir).isDir()) {
            stillThere << dir; // back since the start: keep it until it is opened
        } else {
            missing << dir;
        }
    }
    unopened_ = stillThere;
    if (settings_ != nullptr) {
        AppState(*settings_).forgetRecentCollections(missing);
    }
    saveCollections();
    rebuildRecentMenu();
    statusMessage_->setText(missing.isEmpty() ? "No missing collections"
                                              : "Forgot " + QString::number(missing.size()) +
                                                    " missing collection(s)");
}

} // namespace mr::ui
