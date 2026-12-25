/// @file
/// Internal: the Move to Folder dialog of the collection tree.
#pragma once

#include "mr/core/collection.h"

#include <QDialog>
#include <QStringList>

class QPushButton;
class QTreeWidgetItem;
class QTreeWidget;

namespace mr::ui {
class CollectionSession;
} // namespace mr::ui

namespace mr::ui::detail {

/// A modal dialog (title `Move to Folder`, object name `moveToFolderDialog`) that picks the
/// folder an item moves into: a tree (`moveToFolderTree`) of the collection row and every folder
/// of `session` for which `CollectionSession::canMoveInto(path, folder)` holds, in display order,
/// with no row selected at first; buttons `Move` (`moveToFolderMoveButton`, enabled while a row
/// other than the item's current parent is selected; Enter does nothing otherwise) and `Cancel`.
class MoveToFolderDialog : public QDialog {
    Q_OBJECT
  public:
    /// Lists the targets for the item at `path` of `session` (read once, here).
    MoveToFolderDialog(const CollectionSession& session, const core::ItemPath& path,
                       QWidget* parent = nullptr);

    /// The folder of the selected row (`{}`: the collection row, or no row selected).
    [[nodiscard]] core::ItemPath chosen() const;

    /// Accepts only when a row other than the item's current parent is selected.
    void accept() override;

  private:
    /// True when `item` is a row the item may move to (not null, not its current parent).
    [[nodiscard]] bool canChoose(const QTreeWidgetItem* item) const;

    QStringList parentPath_;
    QTreeWidget* tree_ = nullptr;
    QPushButton* moveButton_ = nullptr;
};

} // namespace mr::ui::detail
