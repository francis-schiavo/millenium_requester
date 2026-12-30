/// @file
/// Tree of the open collections: folders and requests, with a context menu for edits.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/resource.h"

#include <QRect>
#include <QString>
#include <QTreeWidget>
#include <cstddef>
#include <cstdint>
#include <optional>

class QAction;
class QMenu;
class QMimeData;

namespace mr::ui {

class CollectionSession;
class PropertiesDialog;

/// One root item per open collection, then its folders and requests in `core::displayOrder`.
/// Requests read "<METHOD> <name>" (`DELETE` shows as `DEL`, `OPTIONS` as `OPT`); folders carry
/// the style's directory icon. Each item stores its session (`Qt::UserRole`) and its item path
/// as a QStringList of UTF-8 slugs (`Qt::UserRole + 1`). A session's subtree is rebuilt on
/// `structureChanged`, keeping expanded folders and the selection by path, so no item pointer is
/// ever kept across a session call.
///
/// Edits (`newRequest`, `newFolder`, `renameItem`, `duplicateItem`, `deleteItem`, `moveItem`) take
/// an already chosen name, place or confirmation; the context menu and the F2 / Delete keys ask
/// with a dialog first.
///
/// Folders and requests can be dragged (collection rows cannot) and dropped within their own
/// collection: above or below a row puts the item at that place of the row's folder (below an
/// open folder that has children: first inside it), on a folder or collection row at its end, on
/// a request below it. A closed folder opens while a drag rests on it. A drop that `canMoveInto`
/// refuses, or onto another collection's rows, shows no indicator and changes nothing. Qt never
/// moves rows itself: the drop calls `moveItem` and the tree is rebuilt from `structureChanged`.
class CollectionTree : public QTreeWidget {
    Q_OBJECT
  public:
    /// Builds an empty tree (object name `collectionTree`, header hidden).
    explicit CollectionTree(QWidget* parent = nullptr);

    /// Shows `session` as a new expanded root item and follows its changes.
    void addSession(CollectionSession* session);
    /// Removes the root item of `session` and stops following it.
    void removeSession(CollectionSession* session);

    /// The item of `session` at `path` (empty path: the root item), or nullptr.
    [[nodiscard]] QTreeWidgetItem* itemFor(CollectionSession* session,
                                           const core::ItemPath& path) const;

    /// The session of the current item, or nullptr.
    [[nodiscard]] CollectionSession* currentSession() const;

    /// The path of the current item when it is a collection (empty path) or a folder; nullopt
    /// for a request or no current item.
    [[nodiscard]] std::optional<core::ItemPath> currentFolderPath() const;

    /// Makes the root item of `session` the current item.
    void selectSession(CollectionSession* session);

    /// The text shown for a request: "<METHOD> <name>" with `DEL` / `OPT` abbreviations.
    [[nodiscard]] static QString requestLabel(const core::RequestItem& item);

    /// Adds a request named `name` to the folder at `folder`; reports failure on the status bar.
    std::optional<core::ItemPath> newRequest(CollectionSession* session,
                                             const core::ItemPath& folder, const QString& name);
    /// Adds a folder named `name` below `parent`; reports failure on the status bar.
    std::optional<core::ItemPath> newFolder(CollectionSession* session,
                                            const core::ItemPath& parent, const QString& name);
    /// Adds the folder New Resource made below `parent`: into the child folder named
    /// `generated.versionFolder` when there is one, else into a new version folder holding it, or
    /// directly when it has no version. Declares `generated.variable` unless the collection or an
    /// environment already declares that name. Selects and expands the resource folder and returns
    /// its path; reports failure on the status bar.
    std::optional<core::ItemPath> newResource(CollectionSession* session,
                                              const core::ItemPath& parent,
                                              const core::GeneratedResource& generated);
    /// Renames the folder or request at `path`; reports failure on the status bar.
    std::optional<core::ItemPath> renameItem(CollectionSession* session, const core::ItemPath& path,
                                             const QString& newName);
    /// Duplicates the request or folder (with everything in it) at `path` and selects the copy;
    /// reports failure on the status bar.
    std::optional<core::ItemPath> duplicateItem(CollectionSession* session,
                                                const core::ItemPath& path);
    /// Deletes the folder or request at `path` and its files; reports failure on the status bar.
    bool deleteItem(CollectionSession* session, const core::ItemPath& path);
    /// Moves the folder or request at `path` into the folder `newParent` at place `index` of its
    /// display order with the item left out (`CollectionSession::moveItem`), then makes the moved
    /// item current (its folders expanded); reports failure on the status bar.
    std::optional<core::ItemPath> moveItem(CollectionSession* session, const core::ItemPath& path,
                                           const core::ItemPath& newParent, std::size_t index);

    /// Adds New Request…, New Folder…, Rename…, Duplicate, Move Up (`Alt+Up`), Move Down
    /// (`Alt+Down`), Move to Folder…, Delete…, Properties…, Run Folder…, Run Collection… and Close
    /// Collection to `menu`. Move Up / Move Down / Move to Folder… (object names `moveUpAction`,
    /// `moveDownAction`, `moveToFolderAction`) are disabled on collection rows, Move Up on the
    /// first row of a folder and Move Down on the last. They act on the current item and are
    /// enabled only where they apply (all disabled without a current item); the context menu uses
    /// the same actions.
    void addCollectionActions(QMenu* menu) const;

    /// Updates the text of the request item at `path` from the session's model.
    void refreshRequest(CollectionSession* session, const core::ItemPath& path);

  signals:
    /// A request was clicked or Enter was pressed on it.
    void requestActivated(mr::ui::CollectionSession* session, mr::core::ItemPath path);
    /// "Close Collection" was chosen on the root item of `session`.
    void closeRequested(mr::ui::CollectionSession* session);
    /// "Run Folder" or "Run Collection" was chosen: run the requests below `folder` (empty for the
    /// whole collection) of `session`.
    void runRequested(mr::ui::CollectionSession* session, mr::core::ItemPath folder);
    /// "Export…" (object name `treeExportAction`; collection and folders only) was chosen:
    /// export `folder` (empty for the whole collection) of `session`.
    void exportRequested(mr::ui::CollectionSession* session, mr::core::ItemPath folder);
    /// A one-line message for the status bar.
    void statusMessage(QString message);
    /// The Properties dialog of `session` was built and is about to be shown (modal); a direct
    /// connection may finish setting it up (variable support).
    void propertiesDialogOpening(mr::ui::PropertiesDialog* dialog,
                                 mr::ui::CollectionSession* session);

  protected:
    /// Enter activates a request, F2 renames, Delete deletes (both after a dialog), Alt+Up and
    /// Alt+Down move the current folder or request up and down.
    void keyPressEvent(QKeyEvent* event) override;
    /// The drag format `application/x-millenium-requester-tree-item`.
    [[nodiscard]] QStringList mimeTypes() const override;
    /// One folder or request: this tree, its session and its path; nullptr for anything else.
    [[nodiscard]] QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;
    /// Only moves.
    [[nodiscard]] Qt::DropActions supportedDropActions() const override;
    /// Drags the current folder or request; never removes rows afterwards.
    void startDrag(Qt::DropActions supportedActions) override;
    /// Accepts a drag of this tree's own format.
    void dragEnterEvent(QDragEnterEvent* event) override;
    /// Accepts and shows the indicator only where the drop would move the item.
    void dragMoveEvent(QDragMoveEvent* event) override;
    /// Hides the indicator.
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    /// Moves the dragged item with `moveItem` where `dragMoveEvent` would accept it.
    void dropEvent(QDropEvent* event) override;
    /// Draws the rows, then the drop indicator in the palette's text colour.
    void paintEvent(QPaintEvent* event) override;

  private:
    enum class Kind : std::uint8_t { Root, Folder, Request };

    /// Where a drop at a point would move the dragged item.
    struct DropTarget {
        CollectionSession* session = nullptr;
        core::ItemPath path;      ///< the dragged item
        core::ItemPath newParent; ///< the folder it moves into
        std::size_t index = 0;    ///< its place there, with the item left out
        QRect indicator;          ///< a row (on it) or a zero-height line (between rows)
    };

    QTreeWidgetItem* rootFor(CollectionSession* session) const;
    void rebuild(CollectionSession* session);
    void fill(QTreeWidgetItem* parent, CollectionSession* session, const core::Folder& folder,
              const core::ItemPath& prefix);
    void refreshLabels(CollectionSession* session);
    void createActions();
    void updateActions();
    void showMenu(const QPoint& pos);
    void askRename(CollectionSession* session, const core::ItemPath& path);
    void askDelete(CollectionSession* session, const core::ItemPath& path);
    void askProperties(CollectionSession* session, const core::ItemPath& path);
    void askNew(CollectionSession* session, const core::ItemPath& folder, bool isFolder);
    void askNewResource(CollectionSession* session, const core::ItemPath& folder);
    void askMoveToFolder(CollectionSession* session, const core::ItemPath& path);
    void moveBy(CollectionSession* session, const core::ItemPath& path, int delta);
    [[nodiscard]] std::optional<DropTarget> dropTargetAt(const QMimeData* mime,
                                                         const QPoint& pos) const;
    void setDropIndicator(const QRect& rect);
    static CollectionSession* sessionOf(const QTreeWidgetItem* item);
    static core::ItemPath pathOf(const QTreeWidgetItem* item);
    static Kind kindOf(const QTreeWidgetItem* item);

    QAction* newRequestAction_ = nullptr;
    QAction* newFolderAction_ = nullptr;
    QAction* newResourceAction_ = nullptr;
    QAction* renameAction_ = nullptr;
    QAction* duplicateAction_ = nullptr;
    QAction* moveUpAction_ = nullptr;
    QAction* moveDownAction_ = nullptr;
    QAction* moveToFolderAction_ = nullptr;
    QAction* deleteAction_ = nullptr;
    QAction* propertiesAction_ = nullptr;
    QAction* runFolderAction_ = nullptr;
    QAction* runCollectionAction_ = nullptr;
    QAction* closeAction_ = nullptr;
    QAction* exportAction_ = nullptr;
    QRect dropIndicator_;
};

} // namespace mr::ui
