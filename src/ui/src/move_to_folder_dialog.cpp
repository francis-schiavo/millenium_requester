#include "move_to_folder_dialog.h"

#include "mr/core/collection.h"
#include "mr/ui/collection_session.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QStringList>
#include <QStyle>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QWidget>

namespace mr::ui::detail {

namespace {

constexpr int kPathRole = Qt::UserRole;

QStringList toStringList(const core::ItemPath& path) {
    QStringList list;
    for (const auto& slug : path) {
        list << QString::fromStdString(slug);
    }
    return list;
}

/// Adds the folders of `folder` (at `prefix`) below `parent` that `path` can move into; a folder
/// it cannot move into is left out with everything inside it.
void addFolders(QTreeWidgetItem* parent, const CollectionSession& session,
                const core::Folder& folder, const core::ItemPath& prefix, const QIcon& icon,
                const core::ItemPath& path) {
    for (const auto& slug : core::displayOrder(folder)) {
        core::ItemPath childPath = prefix;
        childPath.push_back(slug);
        const core::Folder* child = nullptr;
        for (const auto& f : folder.folders) {
            if (f.slug == slug) {
                child = &f;
            }
        }
        if (child == nullptr || !session.canMoveInto(path, childPath)) {
            continue;
        }
        auto* item = new QTreeWidgetItem(parent, {QString::fromStdString(child->name)});
        item->setIcon(0, icon);
        item->setData(0, kPathRole, toStringList(childPath));
        addFolders(item, session, *child, childPath, icon, path);
    }
}

} // namespace

MoveToFolderDialog::MoveToFolderDialog(const CollectionSession& session, const core::ItemPath& path,
                                       QWidget* parent)
    : QDialog(parent) {
    parentPath_ =
        path.empty() ? QStringList{} : toStringList(core::ItemPath(path.begin(), path.end() - 1));
    setObjectName("moveToFolderDialog");
    setWindowTitle("Move to Folder");
    setModal(true);

    tree_ = new QTreeWidget(this);
    tree_->setObjectName("moveToFolderTree");
    tree_->setHeaderHidden(true);
    tree_->setColumnCount(1);
    const QIcon icon = style()->standardIcon(QStyle::SP_DirIcon);
    if (session.canMoveInto(path, {})) {
        auto* root =
            new QTreeWidgetItem(tree_, {QString::fromStdString(session.collection().name)});
        root->setIcon(0, icon);
        root->setData(0, kPathRole, QStringList{});
        addFolders(root, session, session.collection().root, {}, icon, path);
        tree_->expandAll();
    }

    auto* buttons = new QDialogButtonBox(this);
    moveButton_ = buttons->addButton("Move", QDialogButtonBox::AcceptRole);
    moveButton_->setObjectName("moveToFolderMoveButton");
    moveButton_->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(tree_, &QTreeWidget::currentItemChanged, this,
            [this](const QTreeWidgetItem* item) { moveButton_->setEnabled(canChoose(item)); });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, &QDialog::accept);
    moveButton_->setEnabled(false);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Move to:", this));
    layout->addWidget(tree_);
    layout->addWidget(buttons);
    resize(320, 360);
}

bool MoveToFolderDialog::canChoose(const QTreeWidgetItem* item) const {
    return item != nullptr && item->data(0, kPathRole).toStringList() != parentPath_;
}

void MoveToFolderDialog::accept() {
    if (canChoose(tree_->currentItem())) {
        QDialog::accept();
    }
}

core::ItemPath MoveToFolderDialog::chosen() const {
    core::ItemPath path;
    if (const QTreeWidgetItem* item = tree_->currentItem()) {
        for (const auto& slug : item->data(0, kPathRole).toStringList()) {
            path.push_back(slug.toStdString());
        }
    }
    return path;
}

} // namespace mr::ui::detail
