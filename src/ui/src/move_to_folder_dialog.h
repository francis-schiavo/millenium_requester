/// @file
/// Internal: the Move to Folder dialog of the collection tree.
#pragma once

#include "mr/core/collection.h"

#include <QDialog>

class QPushButton;
class QTreeWidget;

namespace mr::ui {
class CollectionSession;
} // namespace mr::ui

namespace mr::ui::detail {

/// A modal dialog (title `Move to Folder`, object name `moveToFolderDialog`) that picks the
/// folder an item moves into: a tree (`moveToFolderTree`) of the collection row and every folder
/// of `session` for which `CollectionSession::canMoveInto(path, folder)` holds, in display order,
/// with the item's current parent selected; buttons `Move` (`moveToFolderMoveButton`, enabled
/// while a row is selected) and `Cancel`.
class MoveToFolderDialog : public QDialog {
    Q_OBJECT
  public:
    /// Lists the targets for the item at `path` of `session` (read once, here).
    MoveToFolderDialog(const CollectionSession& session, const core::ItemPath& path,
                       QWidget* parent = nullptr);

    /// The folder of the selected row (`{}`: the collection row, or no row selected).
    [[nodiscard]] core::ItemPath chosen() const;

  private:
    QTreeWidget* tree_ = nullptr;
    QPushButton* moveButton_ = nullptr;
};

} // namespace mr::ui::detail
