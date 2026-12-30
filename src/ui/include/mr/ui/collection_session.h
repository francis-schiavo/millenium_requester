/// @file
/// One open collection in memory: debounced autosave and live file watching.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/storage/store.h"

#include <QDir>
#include <QFileSystemWatcher>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mr::ui {

namespace detail {
class TokenBroker;
#ifdef _WIN32
class TreeWatcher;
#endif
} // namespace detail

/// Delay between the last edit of a request and its automatic save.
inline constexpr std::chrono::milliseconds kAutosaveDelay{500};

/// Delay that coalesces a burst of file-system events into one reload.
inline constexpr std::chrono::milliseconds kReloadDelay{200};

/// One open collection: owns the in-memory model, saves edits `kAutosaveDelay` after the last
/// one, saves structural changes (add, rename, duplicate, remove) at once, and follows changes
/// other programs make to the files.
///
/// File watching: the collection directory, every folder directory and every file of the model
/// are watched (re-armed after every save and reload, as editors replace files by renaming). On
/// Windows one recursive watch on the collection directory (`detail::TreeWatcher`) stands in for
/// the per-directory watches, which would keep other programs from renaming or deleting the
/// folders; only reports of the paths listed above are passed on (git's `.git` and below are
/// dropped before they leave its thread), and a report of lost changes makes a full reload. A
/// root whose tree watch is refused is watched per directory and tried as a tree again at the
/// next re-arm; refused twice in a row, it stays per directory until the collection is reopened.
/// Events are coalesced for `kReloadDelay`, then the collection is reloaded and compared with
/// the model as last known on disk, so our own writes cause nothing. Every save (autosave,
/// `flush`, structural changes, the destructor) first reloads synchronously, so a change on disk
/// the watcher has not reported yet is never overwritten by a stale model. If the watcher refuses
/// a file the app may not read, `problem("Cannot watch <file>; changes made outside the app may
/// be missed")` names it (relative to the collection folder), once per file; if it refuses
/// others (its limit), `problem("Too many files to watch; changes made outside the app may be
/// missed")` is emitted once. A request changed on disk
/// is taken from disk (`requestChangedOnDisk`) unless it has unsaved local edits, which win
/// (`problem("<name> changed on disk; your edits were kept")`) and are written on the next
/// save; the same holds for an edited request deleted on disk ("was deleted on disk") or made
/// unreadable ("could not be read on disk"; it then stays unsaved, as the broken file is never
/// overwritten). Folders and requests added or
/// removed on disk are taken from disk (`structureChanged`). If `collection.yaml` disappears,
/// `problem("Collection folder <dir> is no longer available")` is emitted once and nothing is
/// written while it is gone; edits stay in the model. The directory (or its nearest existing
/// ancestor) is watched meanwhile, and every edit, autosave and `flush` checks again: once
/// `collection.yaml` loads again the session takes in what is on disk (pending edits win, as
/// above), saves, resumes watching and emits `problem("Collection folder <dir> is back; your
/// edits were saved")` (or "... is back" without pending edits).
///
/// New slugs (add, rename, duplicate, restore) never reuse, ASCII case-insensitively, a name in
/// use on disk in that folder (`storage::namesInUse`: stray scripts, plain directories, files
/// that could not be read, ...), so the app never adopts or overwrites a file it did not write.
///
/// Saving keeps a `storage::SaveCache`: the save itself reads only files whose size or time
/// changed since the last save. A watcher notification makes it forget the file, or every file
/// of the directory, it names (so an outside edit that keeps both is still seen; the app's own
/// writes are reported too); a rename, move or delete on disk clears it.
///
/// The reload before a save is skipped when nothing can have changed: no watcher notification
/// arrived since the last load, no reload is scheduled, and every file and directory the last
/// load looked at still has its size and time (a new or removed file changes its directory's
/// time). That check catches an outside change the watcher has not reported yet.
///
/// The watcher reports the app's own writes too. Before a reload the reported files are read and
/// compared with what the save cache saw (written or read) there, and the reported directories'
/// names with the last load's plus the files written since; when all match, the reports are the
/// app's own writes and no reload runs. Anything else (an outside edit, even one that keeps size
/// and time, a new or removed file) reloads. A file in a reported directory that saves never read
/// (`*.local.yaml`, which has its own watch) passes when its stamp is unchanged.
/// A stamp whose time is less than 2 s before the client's clock, or before the time of the file
/// the session wrote last (the file system's clock, which on a file server may run behind), or
/// after either, is racy (a change in the same clock tick keeps it): both checks then look at the
/// bytes or names instead of trusting it, and a file the load reads whose bytes are not known then
/// means a reload.
///
/// Paths are normalised (`storage::pathKey`) once: the session's directory at open and each path
/// the watcher reports. Every other path is built from the directory and is a key as it is.
///
/// Known limit: saving and reloading run on the UI thread; a reload reads every file (about
/// 0.1 s at 1,000 requests; a 2 MB body takes about 0.7 s in a Debug build). It runs on the first
/// save after opening and after every change made outside the app (or by its own renames, moves,
/// deletes and local-value writes).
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
    /// Warnings of the last load ("Skipped <file>: <reason>"); at open, also why
    /// `tokens.local.yaml` could not be read (`tokens.local.yaml: <reason>`).
    [[nodiscard]] QStringList warnings() const { return warnings_; }
    /// The OAuth 2.0 tokens of this collection (`tokens.local.yaml`), read at open. Its save
    /// problems are reported through `problem`, each message once.
    [[nodiscard]] const std::shared_ptr<detail::TokenBroker>& tokens() const { return tokens_; }
    /// True while edits are not yet on disk.
    [[nodiscard]] bool hasPendingSave() const { return dirty_; }
    /// True while edits of the request at `path` are not on disk yet.
    [[nodiscard]] bool hasPendingEdits(const core::ItemPath& path) const {
        return dirty_ && pending_.contains(path);
    }
    /// Why the last save failed (the message `problem` gave, e.g. "Collection folder <dir> is no
    /// longer available"); empty after a save that worked.
    [[nodiscard]] QString lastSaveError() const { return lastSaveError_; }
    /// Names of the requests whose edits are not on disk yet (sorted).
    [[nodiscard]] QStringList unsavedRequestNames() const;
    /// Test only: how many times the session loaded the whole collection from disk (reloads).
    [[nodiscard]] int fullLoads() const { return fullLoads_; }
    /// Test only: every file and directory the file watcher watches, as given to it (on Windows,
    /// those whose reports the tree watcher passes on).
    [[nodiscard]] QStringList watchedPathsForTest() const;
    /// Test only: while @p blocked, the file watcher's own reports are dropped (so a test can
    /// choose what is reported with `reportForTest`).
    void blockWatcherForTest(bool blocked);
    /// Test only: handles a watcher report of @p path (a directory when @p directory), as if the
    /// file watcher had sent it.
    void reportForTest(const QString& path, bool directory) { onWatcherEvent(path, directory); }
    /// Test only: from now on the file watcher refuses to watch @p path (absolute, `/`
    /// separators), as it does at its limit, though the file can be read.
    void refuseWatchForTest(const QString& path) { refusedForTest_.insert(QDir::cleanPath(path)); }
    /// Test only: how many times watcher reports were the app's own writes, so no reload ran.
    [[nodiscard]] int ownWritesAbsorbed() const { return ownWritesAbsorbed_; }
    /// Test only: how many files the last save read from disk
    /// (`storage::SaveCache::filesReadLastSave` of the session's cache).
    [[nodiscard]] std::size_t lastSaveFilesRead() const { return saveCache_.filesReadLastSave(); }

    /// Replaces method, URL, headers, body and scripts of the request at `path` (the slug and
    /// name of `item` are ignored) and restarts the autosave timer.
    void updateRequest(const core::ItemPath& path, const core::RequestItem& item);

    /// Sets the auth and the option defaults of the folder at `path` (not the root: see
    /// `updateCollectionSettings`). Takes in changes on disk first, then saves at once and emits
    /// `structureChanged` so inherited values shown elsewhere refresh. Unchanged settings write
    /// nothing. False if there is no such folder or the save failed (after `problem`): the model
    /// then keeps the old settings, so nothing unsaved is ever used for sending.
    bool updateFolderSettings(const core::ItemPath& path, const core::Auth& auth,
                              const core::Options& defaults);
    /// The same for the collection itself (`collection.yaml`).
    bool updateCollectionSettings(const core::Auth& auth, const core::Options& defaults);
    /// Sets the pre-request and test script of the folder at `path` (`_folder.pre.js`,
    /// `_folder.test.js`), or of the collection when `path` is empty (`_collection.*.js`), with
    /// the same take-in, save-at-once and roll-back behaviour as `updateFolderSettings`. A
    /// nullopt script keeps what is on disk now (so an untouched editor never overwrites a
    /// script changed outside). False if there is no such folder or the save failed (after
    /// `problem`).
    bool updateFolderScripts(const core::ItemPath& path, const std::optional<std::string>& pre,
                             const std::optional<std::string>& test);

    /// Structural changes first take in changes made on disk, then apply and save at once.
    /// Adds an empty GET request named `name` to `folder` and saves; nullopt if no such folder.
    std::optional<core::ItemPath> addRequest(const core::ItemPath& folder, const QString& name);
    /// Adds an empty folder named `name` below `parent` and saves; nullopt if no such parent.
    std::optional<core::ItemPath> addFolder(const core::ItemPath& parent, const QString& name);
    /// Adds an imported `folder` (with its requests and sub-folders, whose slugs are kept) below
    /// `parent` and saves **once**: takes in changes on disk, gives the folder a slug that avoids
    /// every name in use on disk, appends it to `parent`'s order and adds each of `variables`
    /// whose name the collection does not declare yet (an existing variable keeps its value; a
    /// secret never keeps a stored value). Environments are never touched. A failed save rolls
    /// the model back (after `problem`). Returns the folder's path; nullopt if there is no such
    /// parent, the collection folder is gone or the save failed.
    std::optional<core::ItemPath> importFolder(const core::ItemPath& parent, core::Folder folder,
                                               const std::vector<core::Variable>& variables);
    /// Renames a folder or request and emits `itemMoved`. A folder is renamed by renaming its
    /// directory (unknown and unreadable files move along), then its `folder.yaml` and the
    /// parent's order are saved. A request is saved under its new slug with its scripts, then
    /// its old files are deleted; a change of ASCII case only renames its files. Returns the
    /// new path; nullopt if there is no such item or the directory cannot be renamed (after
    /// `problem`).
    std::optional<core::ItemPath> renameItem(const core::ItemPath& path, const QString& newName);
    /// Moves a folder or request into the folder `newParent` (`{}`: the root) of this collection
    /// at place `index` of its display order (see `core::moveItem`), after taking in changes on
    /// disk. Into another folder the slug is kept when it is free there, also among the names in
    /// use on disk (`storage::namesInUse`), else `-2`, `-3`, ... is added; the files of an item
    /// that is on disk are renamed into the target directory (`storage::moveItemOnDisk`), and
    /// pending edits follow it. Then both parents' order is saved (within one parent only its
    /// order) and `itemMoved(path, newPath)` (when the path changed) and `structureChanged` are
    /// emitted. A move to the place the item already has writes nothing and emits nothing.
    /// Returns the new path; nullopt if `canMoveInto` is false, the collection folder is gone,
    /// or the files could not be moved (after `problem`; the item then stays where it was).
    std::optional<core::ItemPath> moveItem(const core::ItemPath& path,
                                           const core::ItemPath& newParent, std::size_t index);
    /// True when the item at `path` can move into the folder `newParent` (`core::canMoveInto`).
    [[nodiscard]] bool canMoveInto(const core::ItemPath& path,
                                   const core::ItemPath& newParent) const;
    /// Copies a request (name + " copy") right after the original and saves; returns its path.
    std::optional<core::ItemPath> duplicateRequest(const core::ItemPath& path);
    /// Duplicates the folder at `path` with everything in it (name + " copy", right after the
    /// original) and saves; nullopt for the root or a missing folder. The copy's slug avoids
    /// every name in use on disk; files the app did not write are not copied.
    std::optional<core::ItemPath> duplicateFolder(const core::ItemPath& path);
    /// Puts back a request that vanished on disk while open (for example in a tab): takes in
    /// changes on disk first. If a request is at `path` again, this is `updateRequest(path,
    /// item)` and returns `path`. Else it recreates missing parent folders (named after their
    /// slugs) and inserts `item` at `path` if that slug is free in its folder (ASCII
    /// case-insensitively, in the model and on disk), else under a fresh slug of `item.name`.
    /// Saves at once, emits `itemMoved(path, newPath)` if the slug changed, then
    /// `structureChanged`. Returns the final path (a failed save is reported by `problem` and
    /// retried like any edit); nullopt, after `problem`, if it cannot be put back (collection
    /// gone, a missing parent folder whose name is in use on disk).
    std::optional<core::ItemPath> restoreRequest(const core::ItemPath& path,
                                                 const core::RequestItem& item);
    /// Removes a folder or request and deletes its files; false if there is no such item.
    bool removeItem(const core::ItemPath& path);

    // ---- environments and variables ----------------------------------------------------------
    // Environment changes are saved at once (never autosaved), after taking in changes made on
    // disk; a failed save rolls the model back (`problem`). Each success or rollback emits
    // `environmentsChanged`. Current values go to the local files only (`saveLocal`), so sending
    // or switching environments never changes a tracked file.

    /// Current values of the collection and of every environment (including orphans).
    [[nodiscard]] const core::LocalState& localState() const { return local_; }
    /// The slug of the active environment; empty for "No environment".
    [[nodiscard]] std::optional<std::string> activeEnvironment() const { return active_; }
    /// Makes the environment `slug` (or none) the active one; false for an unknown slug. The
    /// session does not store the choice: see `AppState::setActiveEnvironment`. If the active
    /// environment disappears on disk the choice falls back to none with `problem("Environment
    /// \"<name>\" no longer exists; using no environment")`.
    bool setActiveEnvironment(std::optional<std::string> slug);
    /// Sets (or, with a null `value`, clears) the current value of `name` in environment
    /// `envSlug` or, with a null `envSlug`, in the collection variables. False for an unknown
    /// environment, an empty name or a failed save.
    bool setCurrentValue(const std::optional<std::string>& envSlug, const std::string& name,
                         std::optional<std::string> value);
    /// Applies the `Environment` and `Collection` edits of a script run (in order; `Globals` ones
    /// are not the session's and are skipped) to the current values, with one write of the local
    /// files. Environment edits go to `envSlug`, the environment active when Send was pressed;
    /// they are dropped when it is null or no longer exists. True when nothing needed writing or
    /// the write succeeded; false after `problem` when it failed (the values are then those on
    /// disk) or the collection folder is gone.
    bool applyVariableEdits(const std::optional<std::string>& envSlug,
                            const std::vector<core::VariableEdit>& edits);
    /// Adds an empty environment named `name` under a new unique slug and returns the slug.
    std::optional<std::string> addEnvironment(const std::string& name);
    /// Gives the environment `slug` the display name `name`. If its slug would change, its file
    /// and its local file are renamed (the active choice follows); else only `name:` is
    /// rewritten. `keepSlug`: only `name:` is rewritten, whatever the name (the MCP server, which
    /// cannot move the app's active choice or cookie jar). False for an unknown slug, an empty
    /// name or a failure.
    bool renameEnvironment(const std::string& slug, const std::string& name, bool keepSlug = false);
    /// Copies the environment `slug` (name + " copy", variables only, no current values) and
    /// returns the new slug.
    std::optional<std::string> duplicateEnvironment(const std::string& slug);
    /// Deletes `<slug>.yaml` and `<slug>.local.yaml` (only files the app manages; other files
    /// stay and are reported). False for an unknown slug.
    bool removeEnvironment(const std::string& slug);
    /// Replaces the variables of an environment (a secret never keeps a stored value).
    bool updateEnvironmentVariables(const std::string& slug, std::vector<core::Variable> variables);
    /// Replaces the collection variables.
    bool updateCollectionVariables(std::vector<core::Variable> variables);
    /// Replaces the variables of the folder at `path` (not the root) and saves its `folder.yaml`
    /// at once, after taking in changes on disk. False if there is no such folder or the save
    /// failed (after `problem`; the model keeps the old variables).
    bool updateFolderVariables(const core::ItemPath& path, std::vector<core::Variable> variables);
    /// Sets (or, with nullopt, unsets) the current value of `name` in the folder at `path` (not
    /// the root) and writes its `folder.local.yaml`; tracked files are never touched. False if
    /// there is no such folder, the name is empty or the write failed (after `problem`).
    bool setFolderCurrentValue(const core::ItemPath& path, const std::string& name,
                               const std::optional<std::string>& value);

    /// Saves now if anything is pending (resuming first if the collection folder is back).
    /// Returns false (after emitting `problem`) when the save fails or the folder is gone.
    bool flush();

  signals:
    /// The tree changed: our own structural change or a reload from disk.
    void structureChanged();
    /// A folder or request now lives at `to` (rename, move).
    void itemMoved(mr::core::ItemPath from, mr::core::ItemPath to);
    /// The folder or request at `path` was removed by `removeItem`.
    void itemRemoved(mr::core::ItemPath path);
    /// The request at `path` was replaced by the version another program wrote.
    void requestChangedOnDisk(mr::core::ItemPath path);
    /// The environments, the active one, their variables or any current value changed (our own
    /// change or a reload from disk).
    void environmentsChanged();
    /// `renameEnvironment` moved an environment to another slug (after the save succeeded, and
    /// after `environmentsChanged`): `oldSlug` is gone, `newSlug` is its name now.
    void environmentRenamed(QString oldSlug, QString newSlug);
    /// Everything pending is on disk: written, or found there by a reload.
    void saved();
    /// Something went wrong or needs the user's attention (one line, for the status bar).
    void problem(QString message);

  private:
    CollectionSession(QString dir, core::Collection model, core::LocalState local,
                      QStringList warnings, std::vector<std::filesystem::path> unreadable);

    /// Everything an environment change can touch, to roll it back when the save fails.
    struct EnvSnapshot {
        std::vector<core::Variable> variables;
        std::vector<core::Environment> environments;
        core::LocalState local;
        std::optional<std::string> active;
    };

    /// Whether `save` first takes in changes made on disk.
    enum class Sync : std::uint8_t { First, AlreadyDone };

    bool save(Sync sync = Sync::First);
    /// When `syncWithDisk` reloads: only if the disk may have changed (see the class comment), or
    /// always (to undo a change of the model that did not reach the disk).
    enum class SyncMode : std::uint8_t { IfChanged, Always };
    /// Takes in changes made on disk (a reload), unless nothing can have changed.
    void syncWithDisk(SyncMode mode = SyncMode::IfChanged);
    /// Re-keys the pending edits at or below `from` to `to`.
    void remapPending(const core::ItemPath& from, const core::ItemPath& to);
    void unwatch(const core::ItemPath& path, bool isFolder);
    [[nodiscard]] bool isUnreadable(const core::ItemPath& requestPath) const;
    [[nodiscard]] std::filesystem::path dirOf(const core::ItemPath& folder) const;
    [[nodiscard]] bool inUseOnDisk(const core::ItemPath& folder, const std::string& slug) const;
    bool tryResume();
    void watchForReturn();
    void autosave();
    void scheduleReload();
    /// A watcher notification for `path` (a directory when `directory`): forgets what the save
    /// cache knows of it, notes that the disk changed and schedules a reload.
    void onWatcherEvent(const QString& path, bool directory);
    void reload();
    /// The reload timer fired: reloads, unless every watcher report since the last load is the
    /// app's own write (`absorbOwnWrites`).
    void onReloadTimer();
    /// True when every file the watcher reported since the last load holds exactly the bytes the
    /// save cache last saw there, and every directory it reported holds the names the last load
    /// saw plus the files saves wrote since, with every file in it the cache knows read and
    /// compared the same way (a YAML or script file it does not know means a reload; another
    /// file must keep its stamp). Then the reports are dropped and the snapshot takes the new sizes
    /// and times, so no reload is needed. False (nothing changed) otherwise.
    bool absorbOwnWrites();
    /// Records the size and time of every file and directory a load looks at (the collection
    /// directory, its folders and `environments`, and the directories directly in them).
    void takeDiskSnapshot();
    /// True when every entry of the last snapshot still has its size and time (cheap: one stat
    /// each, nothing is read).
    [[nodiscard]] bool diskMatchesSnapshot();
    void merge(const core::Collection& disk);
    void markGone();
    void reportGone();
    void rememberFolderNames(const core::Collection& from);
    void rearmWatcher();
    /// Reports the paths of @p failed (refused by the file watcher) that exist and are still not
    /// watched: "Cannot watch <path>; ..." once per path that cannot be read, "Too many files to
    /// watch; ..." once for the rest.
    void reportRefusedWatches(const QStringList& failed);
    /// After a save: watches the files of `written` (relative to the collection) again, as each
    /// is a new inode now; re-arms everything when there are many or one is in a directory not
    /// watched yet.
    void rewatchWritten(const std::vector<std::filesystem::path>& written);
    /// Directories and files to watch for the environments and the local files.
    struct WatchLists {
        QStringList dirs;
        QStringList files;
    };
    [[nodiscard]] WatchLists watchEnvironmentFiles() const;
    [[nodiscard]] EnvSnapshot snapshotEnvironments() const;
    void restoreEnvironments(const EnvSnapshot& snapshot);
    /// Saves; on failure restores `before`, runs `undoDisk` (to undo what was done on disk) and
    /// only then emits `environmentsChanged`.
    bool commitEnvironments(const EnvSnapshot& before, const std::function<void()>& undoDisk = {});
    bool environmentsWritable();
    /// Moves the current values of the folder at `from` and of every folder below it to `to`
    /// (their files moved with the directory), or drops them when `to` is empty.
    void rekeyFolderLocals(const core::ItemPath& from, const core::ItemPath& to);
    /// Writes the local files after `local_` changed from `before`; on failure takes the values
    /// from disk and emits `problem`. Emits `environmentsChanged` either way.
    bool saveLocalChange(const core::LocalState& before);
    void sortEnvironments();
    /// Takes in the local values and the environments from a reload; emits what changed.
    void takeInEnvironments(const EnvSnapshot& before, const core::LocalState& disk);
    /// A slug for `name` that avoids every name in use; the files of `except` do not count.
    [[nodiscard]] std::string freshEnvironmentSlug(const std::string& name,
                                                   const core::Environment* except) const;
    bool afterStructuralChange();
    void reportRemoveResult(bool ok, const std::string& error,
                            const std::vector<std::filesystem::path>& skipped);
    template <class Op>
    auto withReservedSlugs(const core::ItemPath& folder, std::string_view except, Op op);

    QString dir_;
    std::filesystem::path root_;
    core::Collection model_;
    core::Collection onDisk_;
    core::LocalState local_;
    std::optional<std::string> active_;
    QStringList warnings_;
    std::vector<std::filesystem::path> unreadable_;
    std::set<core::ItemPath> pending_;
    bool dirty_ = false;
    bool gone_ = false;
    bool saving_ = false;
    bool watchLimitReported_ = false;
    /// The files and directories (relative to `root_`, `/` separators) already named in
    /// "Cannot watch <file>; ..." (they could not be read): each is named once.
    QSet<QString> unwatchableReported_;
    /// See `refuseWatchForTest`.
    QSet<QString> refusedForTest_;
    bool goneReported_ = false;
    bool gitignoreReported_ = false;
    /// Save failures already shown (a folder without `folder.yaml`), until the next good save.
    QSet<QString> reportedFolderProblems_;
    /// The last known display name of every folder seen, so `restoreRequest` can give a
    /// recreated folder its name back.
    std::map<core::ItemPath, std::string> folderNames_;
    QString lastLoadError_;
    /// See `lastSaveError`.
    QString lastSaveError_;
    std::shared_ptr<detail::TokenBroker> tokens_;
    QTimer autosaveTimer_;
    QTimer reloadTimer_;
    QFileSystemWatcher watcher_;
#ifdef _WIN32
    /// Windows: the one watch on `root_` (see the class comment); `watcher_` then watches only
    /// while the collection folder is gone (`watchForReturn`), or when the tree cannot be watched.
    std::unique_ptr<detail::TreeWatcher> tree_;
    /// The files and directories (as `watchPath` spells them) whose reports `tree_` passes on.
    QSet<QString> treeFiles_;
    QSet<QString> treeDirs_;
    /// `blockWatcherForTest` for `tree_` (whose signals come from its worker thread).
    bool treeBlocked_ = false;
#endif
    /// What the saves saw on disk. A watcher notification forgets the file or directory it names;
    /// a rename, move or delete on disk clears it.
    storage::SaveCache saveCache_;
    /// A watcher notification arrived since the last load.
    bool diskChangedSinceLoad_ = false;
    /// Size and time of one entry of the disk snapshot.
    struct DiskStamp {
        std::uintmax_t size = 0;
        std::filesystem::file_time_type mtime{};
        bool directory = false;
        /// The time was recent when it was taken (`kRacyStampWindow`): a change made in the same
        /// tick of the file system's clock keeps it, so an equal stamp proves nothing alone.
        bool racy = false;
    };
    /// True when a racy stamp of @p p still holds: a file's bytes are those the save cache saw,
    /// a directory's names those the last load saw; a file the load does not read always holds.
    /// False when that cannot be known (a YAML or script file the cache does not know).
    [[nodiscard]] bool racyStampHolds(const std::filesystem::path& p, bool directory) const;
    /// True when the names in @p dir are those the last load saw (plus the files saves wrote).
    [[nodiscard]] bool namesMatch(const std::filesystem::path& dir) const;
    /// The time from which a stamp's age is measured: the client's clock, or the time of the file
    /// the session wrote last (`lastWritten_`, the file system's clock) when that is earlier.
    [[nodiscard]] std::filesystem::file_time_type racyFrom() const;
    /// The file the last save wrote last (a key, see `diskStamps_`), and its time then.
    std::filesystem::path lastWritten_;
    std::filesystem::file_time_type lastWrittenTime_{};
    /// The snapshot taken by the last load (empty before the first one). Keys are the native text
    /// of paths built from `root_` (in `storage::pathKey` form), never normalised again.
    std::unordered_map<std::filesystem::path::string_type, DiskStamp> diskStamps_;
    bool haveDiskSnapshot_ = false;
    /// The names in each directory the last load walked (and in each plain directory it saw),
    /// plus the files saves wrote since.
    std::unordered_map<std::filesystem::path::string_type,
                       std::set<std::filesystem::path::string_type>>
        diskNames_;
    /// Files and directories the watcher reported since the last load.
    std::set<std::filesystem::path::string_type> reportedFiles_;
    std::set<std::filesystem::path::string_type> reportedDirs_;
    /// How many times watcher reports were found to be the app's own writes (`ownWritesAbsorbed`).
    int ownWritesAbsorbed_ = 0;
    /// How many times the collection was loaded from disk (`fullLoads`).
    int fullLoads_ = 0;
};

} // namespace mr::ui
