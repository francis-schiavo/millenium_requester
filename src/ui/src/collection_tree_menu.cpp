/// @file
/// The tree's dialogs: context menu, F2 / Delete / Enter keys and the questions they ask.
#include "move_to_folder_dialog.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/resource.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/properties_dialog.h"
#include "new_resource_dialog.h"

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <algorithm>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>

namespace mr::ui {

namespace {

/// What a dialog was asked about: the kind and the name of the item at a path.
struct Subject {
    bool isFolder = false;
    QString name;
    bool operator==(const Subject&) const = default;
};

/// The item at `path` in `session`, or nullopt if there is none.
std::optional<Subject> subjectAt(const CollectionSession& session, const core::ItemPath& path) {
    if (const auto* f = core::findFolder(session.collection(), path)) {
        return Subject{.isFolder = true, .name = QString::fromStdString(f->name)};
    }
    if (const auto* r = core::findRequest(session.collection(), path)) {
        return Subject{.isFolder = false, .name = QString::fromStdString(r->name)};
    }
    return std::nullopt;
}

constexpr auto kChangedMeanwhile = "The item changed while the dialog was open";

} // namespace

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

namespace {

/// True when an environment of `c` declares `name` (it then wins over a collection variable).
bool environmentDeclares(const core::Collection& c, const std::string& name) {
    return std::ranges::any_of(c.environments, [&](const core::Environment& env) {
        return std::ranges::any_of(env.variables,
                                   [&](const core::Variable& v) { return v.name == name; });
    });
}

QString environmentNote(const std::string& name) {
    return QString(R"("%1" is declared by an environment, which wins over the collection; the )"
                   "requests use that one")
        .arg(QString::fromStdString(name));
}

} // namespace

void CollectionTree::askNewResource(CollectionSession* session, const core::ItemPath& folder) {
    QPointer<CollectionSession> guard(session);
    detail::NewResourceDialog dialog(this);
    // A version folder declares the variable itself, which wins over an environment: the note is
    // only for a collection variable.
    const auto updateNote = [&dialog, guard] {
        const core::ResourceOptions o = dialog.options();
        const bool onFolder = o.useVersionFolder && core::guessResource(o.path).version.has_value();
        const bool clash =
            !onFolder && !guard.isNull() && environmentDeclares(guard->collection(), o.variable);
        dialog.setVariableNote(clash ? environmentNote(o.variable) : QString());
    };
    connect(dialog.findChild<QLineEdit*>("resourceVariable"), &QLineEdit::textChanged, &dialog,
            updateNote);
    connect(dialog.findChild<QCheckBox*>("resourceVersion"), &QCheckBox::toggled, &dialog,
            updateNote);
    connect(dialog.findChild<QLineEdit*>("resourcePath"), &QLineEdit::textChanged, &dialog,
            updateNote);
    if (dialog.exec() != QDialog::Accepted || guard.isNull() || rootFor(session) == nullptr) {
        return;
    }
    const core::ResourceOptions options = dialog.options();
    if (!core::resourceRefusal(options).empty()) {
        return;
    }
    newResource(session, folder, core::makeResource(options));
}

void CollectionTree::askRename(CollectionSession* session, const core::ItemPath& path) {
    const auto subject = subjectAt(*session, path);
    if (!subject) {
        emit statusMessage("Nothing selected"); // it vanished, e.g. deleted on disk
        return;
    }
    QPointer<CollectionSession> guard(session);
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, "Rename", "New name:", QLineEdit::Normal, subject->name, &ok);
    if (!ok || guard.isNull() || rootFor(session) == nullptr) {
        return;
    }
    // A reload or another edit may have changed the item while the dialog was open.
    if (subjectAt(*session, path) != subject) {
        emit statusMessage(kChangedMeanwhile);
        return;
    }
    if (name != subject->name) {
        renameItem(session, path, name);
    }
}

void CollectionTree::askDelete(CollectionSession* session, const core::ItemPath& path) {
    const auto subject = subjectAt(*session, path);
    if (!subject) {
        emit statusMessage("Nothing selected"); // it vanished, e.g. deleted on disk
        return;
    }
    const QString what = subject->isFolder
                             ? QString("the folder \"%1\" and everything in it").arg(subject->name)
                             : QString("\"%1\"").arg(subject->name);
    QPointer<CollectionSession> guard(session);
    const auto answer = QMessageBox::question(
        this, "Delete", QString("Delete %1? Its files are deleted.").arg(what));
    if (answer != QMessageBox::Yes || guard.isNull() || rootFor(session) == nullptr) {
        return;
    }
    if (subjectAt(*session, path) != subject) {
        emit statusMessage(kChangedMeanwhile);
        return;
    }
    deleteItem(session, path);
}

void CollectionTree::askMoveToFolder(CollectionSession* session, const core::ItemPath& path) {
    const auto subject = subjectAt(*session, path);
    if (!subject) {
        emit statusMessage("Nothing selected"); // it vanished, e.g. deleted on disk
        return;
    }
    QPointer<CollectionSession> guard(session);
    detail::MoveToFolderDialog dialog(*session, path, this);
    if (dialog.exec() != QDialog::Accepted || guard.isNull() || rootFor(session) == nullptr) {
        return;
    }
    const core::ItemPath target = dialog.chosen();
    if (subjectAt(*session, path) != subject || !session->canMoveInto(path, target)) {
        emit statusMessage(kChangedMeanwhile);
        return;
    }
    moveItem(session, path, target, std::numeric_limits<std::size_t>::max());
}

void CollectionTree::moveBy(CollectionSession* session, const core::ItemPath& path, int delta) {
    QTreeWidgetItem* item = itemFor(session, path);
    const QTreeWidgetItem* parent = item == nullptr ? nullptr : item->parent();
    if (parent == nullptr) {
        return;
    }
    // The place among the siblings with the item left out: one up is row - 1, one down row + 1.
    const int index = parent->indexOfChild(item) + delta;
    if (index < 0 || index >= parent->childCount()) {
        return;
    }
    moveItem(session, path, pathOf(parent), static_cast<std::size_t>(index));
}

void CollectionTree::askProperties(CollectionSession* session, const core::ItemPath& path) {
    if (!path.empty() && core::findFolder(session->collection(), path) == nullptr) {
        emit statusMessage("Nothing selected"); // it vanished, e.g. deleted on disk
        return;
    }
    PropertiesDialog dialog(session, path, this);
    emit propertiesDialogOpening(&dialog, session);
    dialog.exec();
}

void CollectionTree::createActions() {
    newRequestAction_ = new QAction("New &Request...", this);
    newFolderAction_ = new QAction("New &Folder...", this);
    newResourceAction_ = new QAction("New Re&source...", this);
    newResourceAction_->setObjectName("newResourceAction");
    // F2 and Del are only shown (after the tab): keyPressEvent handles them while the tree has
    // focus, so a registered shortcut would trigger a second time or act from other widgets.
    renameAction_ = new QAction("Re&name...\tF2", this);
    duplicateAction_ = new QAction("D&uplicate", this);
    // Alt+Up / Alt+Down are handled by keyPressEvent too (shown after the tab, see F2).
    moveUpAction_ = new QAction("&Move Up\tAlt+Up", this);
    moveUpAction_->setObjectName("moveUpAction");
    moveDownAction_ = new QAction("Move Do&wn\tAlt+Down", this);
    moveDownAction_->setObjectName("moveDownAction");
    moveToFolderAction_ = new QAction("Move to Fo&lder...", this);
    moveToFolderAction_->setObjectName("moveToFolderAction");
    deleteAction_ = new QAction("&Delete...\tDel", this);
    propertiesAction_ = new QAction("&Properties...", this);
    runFolderAction_ = new QAction("Run Fol&der...", this);
    runFolderAction_->setObjectName("runFolderAction");
    runCollectionAction_ = new QAction("Run Collec&tion...", this);
    runCollectionAction_->setObjectName("runCollectionAction");
    closeAction_ = new QAction("&Close Collection", this);
    exportAction_ = new QAction("&Export…", this);
    exportAction_->setObjectName("treeExportAction");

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
    onCurrent(newResourceAction_,
              [this](CollectionSession* s, Path, Path folder) { askNewResource(s, folder); });
    onCurrent(renameAction_, [this](CollectionSession* s, Path path, Path) { askRename(s, path); });
    onCurrent(duplicateAction_,
              [this](CollectionSession* s, Path path, Path) { duplicateItem(s, path); });
    onCurrent(moveUpAction_,
              [this](CollectionSession* s, Path path, Path) { moveBy(s, path, -1); });
    onCurrent(moveDownAction_,
              [this](CollectionSession* s, Path path, Path) { moveBy(s, path, 1); });
    onCurrent(moveToFolderAction_,
              [this](CollectionSession* s, Path path, Path) { askMoveToFolder(s, path); });
    onCurrent(deleteAction_, [this](CollectionSession* s, Path path, Path) { askDelete(s, path); });
    onCurrent(propertiesAction_,
              [this](CollectionSession* s, Path path, Path) { askProperties(s, path); });
    onCurrent(runFolderAction_,
              [this](CollectionSession* s, Path path, Path) { emit runRequested(s, path); });
    onCurrent(runCollectionAction_,
              [this](CollectionSession* s, Path, Path) { emit runRequested(s, {}); });
    onCurrent(closeAction_, [this](CollectionSession* s, Path, Path) { emit closeRequested(s); });
    onCurrent(exportAction_,
              [this](CollectionSession* s, Path path, Path) { emit exportRequested(s, path); });
    updateActions();
}

void CollectionTree::updateActions() {
    QTreeWidgetItem* item = currentItem();
    const bool any = sessionOf(item) != nullptr;
    const Kind kind = kindOf(item);
    newRequestAction_->setEnabled(any);
    newFolderAction_->setEnabled(any);
    newResourceAction_->setEnabled(any);
    renameAction_->setEnabled(any && kind != Kind::Root);
    duplicateAction_->setEnabled(any && (kind == Kind::Request || kind == Kind::Folder));
    const QTreeWidgetItem* parent = item == nullptr ? nullptr : item->parent();
    const int row = parent == nullptr ? -1 : parent->indexOfChild(item);
    moveUpAction_->setEnabled(any && kind != Kind::Root && row > 0);
    moveDownAction_->setEnabled(any && kind != Kind::Root && row >= 0 &&
                                row + 1 < parent->childCount());
    moveToFolderAction_->setEnabled(any && kind != Kind::Root);
    deleteAction_->setEnabled(any && kind != Kind::Root);
    propertiesAction_->setEnabled(any && kind != Kind::Request);
    runFolderAction_->setEnabled(any && kind == Kind::Folder);
    runCollectionAction_->setEnabled(any);
    closeAction_->setEnabled(any);
    exportAction_->setEnabled(any && kind != Kind::Request);
}

void CollectionTree::addCollectionActions(QMenu* menu) const {
    menu->addAction(newRequestAction_);
    menu->addAction(newFolderAction_);
    menu->addAction(newResourceAction_);
    menu->addSeparator();
    menu->addAction(renameAction_);
    menu->addAction(duplicateAction_);
    menu->addAction(moveUpAction_);
    menu->addAction(moveDownAction_);
    menu->addAction(moveToFolderAction_);
    menu->addAction(deleteAction_);
    menu->addSeparator();
    menu->addAction(propertiesAction_);
    menu->addSeparator();
    menu->addAction(runFolderAction_);
    menu->addAction(runCollectionAction_);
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
    menu.addAction(newResourceAction_);
    menu.addSeparator();
    menu.addAction(renameAction_);
    menu.addAction(duplicateAction_);
    menu.addAction(moveUpAction_);
    menu.addAction(moveDownAction_);
    menu.addAction(moveToFolderAction_);
    menu.addAction(deleteAction_);
    if (kindOf(item) != Kind::Request) {
        menu.addSeparator();
        menu.addAction(propertiesAction_);
    }
    if (kindOf(item) == Kind::Folder) {
        menu.addSeparator();
        menu.addAction(runFolderAction_);
        menu.addAction(exportAction_);
    }
    if (kindOf(item) == Kind::Root) {
        menu.addSeparator();
        menu.addAction(runCollectionAction_);
        menu.addAction(exportAction_);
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
        const bool alt = (event->modifiers() & ~Qt::KeypadModifier) == Qt::AltModifier;
        if (alt && kind != Kind::Root &&
            (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
            moveBy(session, path, event->key() == Qt::Key_Up ? -1 : 1);
            return;
        }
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
