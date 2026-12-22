/// @file
/// One open collection in memory: debounced autosave and live file watching.
#pragma once

#include "mr/core/collection.h"

#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace mr::ui {

/// Delay between the last edit of a request and its automatic save.
inline constexpr std::chrono::milliseconds kAutosaveDelay{500};

/// Delay that coalesces a burst of file-system events into one reload.
inline constexpr std::chrono::milliseconds kReloadDelay{200};

/// One open collection: owns the in-memory model, saves edits `kAutosaveDelay` after the last
/// one, saves structural changes (add, rename, duplicate, remove) at once, and follows changes
/// other programs make to the files.
///
/// File watching: the collection directory, every folder directory and every file of the model
/// are watched (re-armed after every save and reload, as editors replace files by renaming).
/// Events are coalesced for `kReloadDelay`, then the collection is reloaded and compared with
/// the model as last known on disk, so our own writes cause nothing. Every save (autosave,
/// `flush`, structural changes, the destructor) first reloads synchronously, so a change on disk
/// the watcher has not reported yet is never overwritten by a stale model. If the watcher cannot
/// watch every file, `problem("Too many files to watch; changes made outside the app may be
/// missed")` is emitted once. A request changed on disk
/// is taken from disk (`requestChangedOnDisk`) unless it has unsaved local edits, which win
/// (`problem("<name> changed on disk; your edits were kept")`) and are written on the next
/// save; the same holds for an edited request deleted on disk ("was deleted on disk") or made
/// unreadable ("could not be read on disk"; it then stays unsaved, as the broken file is never
/// overwritten). Folders and requests added or
/// removed on disk are taken from disk (`structureChanged`). If `collection.yaml` disappears,
/// `problem("Collection folder <dir> is no longer available")` is emitted once and nothing is
/// written any more (the model is kept; reopen the collection to resume).
///
/// New slugs never reuse (ASCII case-insensitively) the slug of a file that could not be read.
///
/// Known limit: saving runs on the UI thread (a 2 MB body takes about 0.7 s in a Debug build).
class CollectionSession : public QObject {
    Q_OBJECT
  public:
    /// Opens the collection in `dir`; on failure returns nullptr and sets `error`.
    static std::unique_ptr<CollectionSession> open(const QString& dir, QString& error);

    /// Creates a collection named `name` in `dir` (missing or empty) and opens it; on failure
    /// returns nullptr and sets `error`.
    static std::unique_ptr<CollectionSession> create(const QString& dir, const QString& name,
                                                     QString& error);

    /// Saves pending edits (best effort, after taking in changes on disk, without signals).
    ~CollectionSession() override;

    CollectionSession(const CollectionSession&) = delete;
    CollectionSession& operator=(const CollectionSession&) = delete;
    CollectionSession(CollectionSession&&) = delete;
    CollectionSession& operator=(CollectionSession&&) = delete;

    /// The in-memory model.
    [[nodiscard]] const core::Collection& collection() const { return model_; }
    /// The collection directory as given to `open` / `create`.
    [[nodiscard]] QString directory() const { return dir_; }
    /// Warnings of the last load ("Skipped <file>: <reason>").
    [[nodiscard]] QStringList warnings() const { return warnings_; }
    /// True while edits are not yet on disk.
    [[nodiscard]] bool hasPendingSave() const { return dirty_; }

    /// Replaces method, URL, headers, body and scripts of the request at `path` (the slug and
    /// name of `item` are ignored) and restarts the autosave timer.
    void updateRequest(const core::ItemPath& path, const core::RequestItem& item);

    /// Structural changes first take in changes made on disk, then apply and save at once.
    /// Adds an empty GET request named `name` to `folder` and saves; nullopt if no such folder.
    std::optional<core::ItemPath> addRequest(const core::ItemPath& folder, const QString& name);
    /// Adds an empty folder named `name` below `parent` and saves; nullopt if no such parent.
    std::optional<core::ItemPath> addFolder(const core::ItemPath& parent, const QString& name);
    /// Renames a folder or request: saves its new files, then deletes the old ones, and emits
    /// `itemMoved`. Returns the new path, nullopt if there is no such item.
    std::optional<core::ItemPath> renameItem(const core::ItemPath& path, const QString& newName);
    /// Copies a request (name + " copy") right after the original and saves; returns its path.
    std::optional<core::ItemPath> duplicateRequest(const core::ItemPath& path);
    /// Puts back a request that vanished on disk while open (for example in a tab): takes in
    /// changes on disk first, recreates missing parent folders (named after their slugs), and
    /// inserts `item` at `path` if that slug is free in its folder (ASCII case-insensitively,
    /// slugs of unreadable files count as taken), else under a fresh slug of `item.name`. Saves
    /// at once, emits `itemMoved(path, newPath)` if the slug changed, then `structureChanged`.
    /// Returns the final path (a failed save is reported by `problem` and retried like any
    /// edit); nullopt, after `problem`, if it cannot be put back (collection gone, a parent
    /// folder that cannot be read on disk).
    std::optional<core::ItemPath> restoreRequest(const core::ItemPath& path,
                                                 const core::RequestItem& item);
    /// Removes a folder or request and deletes its files; false if there is no such item.
    bool removeItem(const core::ItemPath& path);

    /// Saves now if anything is pending. Returns false (after emitting `problem`) when the save
    /// fails or the collection folder is gone.
    bool flush();

  signals:
    /// The tree changed: our own structural change or a reload from disk.
    void structureChanged();
    /// A folder or request now lives at `to` (rename).
    void itemMoved(mr::core::ItemPath from, mr::core::ItemPath to);
    /// The folder or request at `path` was removed by `removeItem`.
    void itemRemoved(mr::core::ItemPath path);
    /// The request at `path` was replaced by the version another program wrote.
    void requestChangedOnDisk(mr::core::ItemPath path);
    /// Everything pending was written.
    void saved();
    /// Something went wrong or needs the user's attention (one line, for the status bar).
    void problem(QString message);

  private:
    CollectionSession(QString dir, core::Collection model, QStringList warnings,
                      std::vector<std::filesystem::path> unreadable);

    /// Whether `save` first takes in changes made on disk.
    enum class Sync : std::uint8_t { First, AlreadyDone };

    bool save(Sync sync = Sync::First);
    void syncWithDisk();
    void unwatch(const core::ItemPath& path, bool isFolder);
    [[nodiscard]] bool isUnreadable(const core::ItemPath& requestPath) const;
    void autosave();
    void scheduleReload();
    void reload();
    void merge(const core::Collection& disk);
    void markGone();
    void rearmWatcher();
    bool afterStructuralChange();
    void reportRemoveResult(bool ok, const std::string& error,
                            const std::vector<std::filesystem::path>& skipped);
    [[nodiscard]] std::vector<std::string> reservedSlugs(const core::ItemPath& folder) const;
    template <class Op> auto withReservedSlugs(const core::ItemPath& folder, Op op);

    QString dir_;
    std::filesystem::path root_;
    core::Collection model_;
    core::Collection onDisk_;
    QStringList warnings_;
    std::vector<std::filesystem::path> unreadable_;
    std::set<core::ItemPath> pending_;
    bool dirty_ = false;
    bool gone_ = false;
    bool saving_ = false;
    bool watchLimitReported_ = false;
    QString lastLoadError_;
    QTimer autosaveTimer_;
    QTimer reloadTimer_;
    QFileSystemWatcher watcher_;
};

} // namespace mr::ui
