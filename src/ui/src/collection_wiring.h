/// @file
/// Internal: owns the open collection sessions and ties them to the tree and the request tabs.
#pragma once

#include "mr/core/collection.h"

#include <QObject>
#include <QSet>
#include <QString>
#include <memory>
#include <vector>

namespace mr::ui {

class CollectionSession;
class CollectionTree;
class RequestEditor;
class RequestTabs;

/// Owns the open sessions and keeps the tree and the tabs in step with them: tree activation
/// opens a tab, edits go to `CollectionSession::updateRequest`, saves clear the unsaved markers,
/// renames retarget tabs, removals close them and changes on disk refresh unmodified tabs.
class CollectionWiring : public QObject {
    Q_OBJECT
  public:
    /// Wires `tabs` and `tree` (both must outlive this object).
    CollectionWiring(RequestTabs* tabs, CollectionTree* tree, QObject* parent = nullptr);

    /// Removes the sessions from the tree and destroys them (each saves what is pending).
    ~CollectionWiring() override;

    CollectionWiring(const CollectionWiring&) = delete;
    CollectionWiring& operator=(const CollectionWiring&) = delete;
    CollectionWiring(CollectionWiring&&) = delete;
    CollectionWiring& operator=(CollectionWiring&&) = delete;

    /// `dir` made absolute and clean: the key of a collection in the tabs.
    [[nodiscard]] static QString key(const QString& dir);

    /// The open session whose directory is `dir` (any spelling), or nullptr.
    [[nodiscard]] CollectionSession* find(const QString& dir) const;

    /// The session `editor` was opened from, or nullptr for scratch tabs.
    [[nodiscard]] CollectionSession* sessionOf(RequestEditor* editor) const;

    /// The open sessions in the order they were opened.
    [[nodiscard]] std::vector<CollectionSession*> sessions() const;

    /// Takes ownership of `session`, shows it in the tree and reports its load warnings.
    CollectionSession* adopt(std::unique_ptr<CollectionSession> session);

    /// Flushes `session`, closes its tabs, removes it from the tree and destroys it.
    void close(CollectionSession* session);

    /// Flushes every session.
    void flushAll();

    /// Opens (or focuses) the tab of the request at `path` in `session`.
    void openRequest(CollectionSession* session, const core::ItemPath& path);

  signals:
    /// A one-line message for the status bar.
    void statusMessage(QString message);
    /// A session was adopted or closed.
    void sessionsChanged();
    /// A tab now points at a different item or collection (title and file label may change).
    void locationsChanged();

  private:
    void onEdited(RequestEditor* editor);
    void onMoved(CollectionSession* session, const core::ItemPath& from, const core::ItemPath& to);
    void onRemoved(CollectionSession* session, const core::ItemPath& path);
    void onChangedOnDisk(CollectionSession* session, const core::ItemPath& path);
    void onStructureChanged(CollectionSession* session);
    void onSaved(CollectionSession* session);

    RequestTabs* tabs_;
    CollectionTree* tree_;
    std::vector<std::unique_ptr<CollectionSession>> sessions_;
    /// Tabs whose request vanished on disk while they were open.
    QSet<RequestEditor*> orphans_;
    /// The editor whose tab is being closed (flushing on close may reload from disk).
    RequestEditor* closing_ = nullptr;
    /// The orphaned editor whose request is being put back.
    RequestEditor* restoring_ = nullptr;
};

} // namespace mr::ui
