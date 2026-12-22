/// @file
/// The tree's dialogs: context menu, F2 / Delete / Enter keys and the questions they ask.
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"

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
        return;
    }
    QPointer<CollectionSession> guard(session);
    const auto answer = QMessageBox::question(
        this, "Delete", QString("Delete %1? Its files are deleted.").arg(what));
    if (answer == QMessageBox::Yes && !guard.isNull() && rootFor(session) != nullptr) {
        deleteItem(session, path);
    }
}

void CollectionTree::showMenu(const QPoint& pos) {
    const QTreeWidgetItem* item = itemAt(pos);
    if (item == nullptr) {
        return;
    }
    // Copy what the item says now: a reload may rebuild the tree while the menu is open.
    CollectionSession* session = sessionOf(item);
    const core::ItemPath path = pathOf(item);
    const Kind kind = kindOf(item);
    const core::ItemPath folder =
        kind == Kind::Request ? core::ItemPath(path.begin(), path.end() - 1) : path;

    QMenu menu(this);
    QAction* newRequestAction = menu.addAction("New &Request...");
    QAction* newFolderAction = menu.addAction("New &Folder...");
    menu.addSeparator();
    QAction* renameAction = menu.addAction("Re&name...");
    QAction* duplicateAction = menu.addAction("D&uplicate");
    QAction* deleteAction = menu.addAction("&Delete...");
    renameAction->setEnabled(kind != Kind::Root);
    duplicateAction->setEnabled(kind == Kind::Request);
    deleteAction->setEnabled(kind != Kind::Root);
    QAction* closeAction = nullptr;
    if (kind == Kind::Root) {
        menu.addSeparator();
        closeAction = menu.addAction("&Close Collection");
    }

    QPointer<CollectionSession> guard(session);
    QAction* chosen = menu.exec(viewport()->mapToGlobal(pos));
    if (chosen == nullptr || guard.isNull() || rootFor(session) == nullptr) {
        return;
    }
    if (chosen == newRequestAction) {
        askNew(session, folder, false);
    } else if (chosen == newFolderAction) {
        askNew(session, folder, true);
    } else if (chosen == renameAction) {
        askRename(session, path);
    } else if (chosen == duplicateAction) {
        duplicateItem(session, path);
    } else if (chosen == deleteAction) {
        askDelete(session, path);
    } else if (chosen == closeAction) {
        emit closeRequested(session);
    }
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
