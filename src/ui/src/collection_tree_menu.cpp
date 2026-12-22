/// @file
/// The tree's dialogs: context menu, F2 / Delete / Enter keys and the questions they ask.
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"

#include <QAction>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>

namespace mr::ui {

void CollectionTree::askNew(CollectionSession* session, const core::ItemPath& folder,
                            bool isFolder) {
    QPointer<CollectionSession> guard(session);
    bool ok = false;
    const QString name = QInputDialog::getText(this, isFolder ? "New Folder" : "New Request",
                                               "Name:", QLineEdit::Normal,
                                               isFolder ? "New folder" : "New request", &ok);
    if (!ok || guard.isNull() || rootFor(session) == nullptr) {
        return;
    }
    if (isFolder) {
        newFolder(session, folder, name);
    } else {
        newRequest(session, folder, name);
    }
}

void CollectionTree::askRename(CollectionSession* session, const core::ItemPath& path) {
    QString current;
    if (const auto* f = core::findFolder(session->collection(), path)) {
        current = QString::fromStdString(f->name);
    } else if (const auto* r = core::findRequest(session->collection(), path)) {
        current = QString::fromStdString(r->name);
    } else {
        emit statusMessage("Nothing selected"); // it vanished, e.g. deleted on disk
        return;
    }
    QPointer<CollectionSession> guard(session);
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, "Rename", "New name:", QLineEdit::Normal, current, &ok);
    if (ok && !guard.isNull() && rootFor(session) != nullptr && name != current) {
        renameItem(session, path, name);
    }
}

void CollectionTree::askDelete(CollectionSession* session, const core::ItemPath& path) {
    QString what;
    if (const auto* f = core::findFolder(session->collection(), path)) {
        what =
            QString("the folder \"%1\" and everything in it").arg(QString::fromStdString(f->name));
    } else if (const auto* r = core::findRequest(session->collection(), path)) {
        what = QString("\"%1\"").arg(QString::fromStdString(r->name));
    } else {
        emit statusMessage("Nothing selected"); // it vanished, e.g. deleted on disk
        return;
    }
    QPointer<CollectionSession> guard(session);
    const auto answer = QMessageBox::question(
        this, "Delete", QString("Delete %1? Its files are deleted.").arg(what));
    if (answer == QMessageBox::Yes && !guard.isNull() && rootFor(session) != nullptr) {
        deleteItem(session, path);
    }
}

void CollectionTree::createActions() {
    newRequestAction_ = new QAction("New &Request...", this);
    newFolderAction_ = new QAction("New &Folder...", this);
    // F2 and Del are only shown (after the tab): keyPressEvent handles them while the tree has
    // focus, so a registered shortcut would trigger a second time or act from other widgets.
    renameAction_ = new QAction("Re&name...\tF2", this);
    duplicateAction_ = new QAction("D&uplicate", this);
    deleteAction_ = new QAction("&Delete...\tDel", this);
    closeAction_ = new QAction("&Close Collection", this);

    // Each handler copies what the current item says before any dialog: a reload may rebuild
    // the tree while the dialog is open.
    const auto onCurrent = [this](QAction* action, auto handler) {
        connect(action, &QAction::triggered, this, [this, handler] {
            const QTreeWidgetItem* item = currentItem();
            CollectionSession* session = sessionOf(item);
            if (session == nullptr) {
                emit statusMessage("Nothing selected");
                return;
            }
            const core::ItemPath path = pathOf(item);
            const Kind kind = kindOf(item);
            const core::ItemPath folder =
                kind == Kind::Request ? core::ItemPath(path.begin(), path.end() - 1) : path;
            handler(session, path, folder);
        });
    };
    using Path = const core::ItemPath&;
    onCurrent(newRequestAction_,
              [this](CollectionSession* s, Path, Path folder) { askNew(s, folder, false); });
    onCurrent(newFolderAction_,
              [this](CollectionSession* s, Path, Path folder) { askNew(s, folder, true); });
    onCurrent(renameAction_, [this](CollectionSession* s, Path path, Path) { askRename(s, path); });
    onCurrent(duplicateAction_,
              [this](CollectionSession* s, Path path, Path) { duplicateItem(s, path); });
    onCurrent(deleteAction_, [this](CollectionSession* s, Path path, Path) { askDelete(s, path); });
    onCurrent(closeAction_, [this](CollectionSession* s, Path, Path) { emit closeRequested(s); });
    updateActions();
}

void CollectionTree::updateActions() {
    const QTreeWidgetItem* item = currentItem();
    const bool any = sessionOf(item) != nullptr;
    const Kind kind = kindOf(item);
    newRequestAction_->setEnabled(any);
    newFolderAction_->setEnabled(any);
    renameAction_->setEnabled(any && kind != Kind::Root);
    duplicateAction_->setEnabled(any && kind == Kind::Request);
    deleteAction_->setEnabled(any && kind != Kind::Root);
    closeAction_->setEnabled(any);
}

void CollectionTree::addCollectionActions(QMenu* menu) const {
    menu->addAction(newRequestAction_);
    menu->addAction(newFolderAction_);
    menu->addSeparator();
    menu->addAction(renameAction_);
    menu->addAction(duplicateAction_);
    menu->addAction(deleteAction_);
    menu->addSeparator();
    menu->addAction(closeAction_);
}

void CollectionTree::showMenu(const QPoint& pos) {
    QTreeWidgetItem* item = itemAt(pos);
    if (item == nullptr) {
        return;
    }
    setCurrentItem(item);
    QMenu menu(this);
    menu.addAction(newRequestAction_);
    menu.addAction(newFolderAction_);
    menu.addSeparator();
    menu.addAction(renameAction_);
    menu.addAction(duplicateAction_);
    menu.addAction(deleteAction_);
    if (kindOf(item) == Kind::Root) {
        menu.addSeparator();
        menu.addAction(closeAction_);
    }
    menu.exec(viewport()->mapToGlobal(pos));
}

void CollectionTree::keyPressEvent(QKeyEvent* event) {
    const QTreeWidgetItem* item = currentItem();
    if (item != nullptr) {
        CollectionSession* session = sessionOf(item);
        const core::ItemPath path = pathOf(item);
        const Kind kind = kindOf(item);
        switch (event->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (kind == Kind::Request) {
                emit requestActivated(session, path);
                return;
            }
            break;
        case Qt::Key_F2:
            if (kind != Kind::Root) {
                askRename(session, path);
                return;
            }
            break;
        case Qt::Key_Delete:
            if (kind != Kind::Root) {
                askDelete(session, path);
                return;
            }
            break;
        default:
            break;
        }
    }
    QTreeWidget::keyPressEvent(event);
}

} // namespace mr::ui
