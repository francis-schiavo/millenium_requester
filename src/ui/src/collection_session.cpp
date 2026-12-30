#include "mr/ui/collection_session.h"

#include "collection_session_slugs.h" // IWYU pragma: keep (template used in this file)
#include "collection_session_util.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "token_broker.h"

#include <QFileSystemWatcher>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <system_error>
#include <vector>
#ifdef _WIN32
#include "win_tree_watcher.h"
#endif

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <algorithm>
#include <mr/storage/store.h>
#include <utility>

namespace mr::ui {

using namespace detail;

CollectionSession::CollectionSession(QString dir, core::Collection model, core::LocalState local,
                                     QStringList warnings, std::vector<fs::path> unreadable)
    : dir_(std::move(dir)), root_(storage::pathKey(toPath(dir_))), model_(std::move(model)),
      onDisk_(model_), local_(std::move(local)), warnings_(std::move(warnings)),
      unreadable_(std::move(unreadable)) {
    autosaveTimer_.setSingleShot(true);
    autosaveTimer_.setInterval(kAutosaveDelay);
    connect(&autosaveTimer_, &QTimer::timeout, this, &CollectionSession::autosave);
    reloadTimer_.setSingleShot(true);
    reloadTimer_.setInterval(kReloadDelay);
    connect(&reloadTimer_, &QTimer::timeout, this, &CollectionSession::onReloadTimer);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this,
            [this](const QString& path) { onWatcherEvent(path, false); });
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this,
            [this](const QString& path) { onWatcherEvent(path, true); });
#ifdef _WIN32
    tree_ = std::make_unique<TreeWatcher>();
    // Emitted on the tree watcher's worker thread: queued to this one.
    connect(
        tree_.get(), &TreeWatcher::changed, this,
        [this](const QString& path, bool directory) {
            // Only what `QFileSystemWatcher` would report (not, say, a temporary file of a save).
            if (!treeBlocked_ &&
                (directory ? treeDirs_.contains(path) : treeFiles_.contains(path))) {
                onWatcherEvent(path, directory);
            }
        },
        Qt::QueuedConnection);
    connect(
        tree_.get(), &TreeWatcher::overflowed, this,
        [this] {
            if (treeBlocked_) {
                return;
            }
            // Changes were lost: nothing seen before may be trusted.
            saveCache_.clear();
            haveDiskSnapshot_ = false;
            diskChangedSinceLoad_ = true;
            scheduleReload();
        },
        Qt::QueuedConnection);
#endif
    rememberFolderNames(model_);
    rearmWatcher();
    tokens_ = makeTokenBroker(root_);
    if (const QString error = tokens_->loadError(); !error.isEmpty()) {
        warnings_ << error; // shown with the load warnings, once; the file is never overwritten
    }
    connect(tokens_.get(), &TokenBroker::problem, this, &CollectionSession::problem);
}

CollectionSession::~CollectionSession() {
    // The broker may outlive the session (a send in flight holds it); whatever it reports from
    // now on must not reach this half-destroyed object.
    tokens_->disconnect(this);
    if (dirty_) {
        blockSignals(true);
        if (!gone_) {
            save();
        } else {
            tryResume();
        }
    }
}

std::unique_ptr<CollectionSession> CollectionSession::open(const QString& dir, QString& error) {
    auto loaded = storage::loadCollection(toPath(dir));
    if (!loaded.collection) {
        error = QString::fromStdString(loaded.error);
        return nullptr;
    }
    QStringList warnings;
    for (const auto& w : loaded.warnings) {
        warnings << QString::fromStdString(w);
    }
    return std::unique_ptr<CollectionSession>(
        new CollectionSession(dir, std::move(*loaded.collection), std::move(loaded.local), warnings,
                              std::move(loaded.unreadable)));
}

std::unique_ptr<CollectionSession> CollectionSession::create(const QString& dir,
                                                             const QString& name, QString& error) {
    const auto result = storage::createCollection(toPath(dir), name.toStdString());
    if (!result.ok) {
        error = QString::fromStdString(result.error);
        return nullptr;
    }
    return open(dir, error);
}

void CollectionSession::rememberFolderNames(const core::Collection& from) {
    collectFolderNames(from.root, {}, folderNames_);
}

void CollectionSession::updateRequest(const core::ItemPath& path, const core::RequestItem& item) {
    core::RequestItem* current = core::findRequest(model_, path);
    if (current == nullptr) {
        return;
    }
    core::RequestItem next = item;
    next.slug = current->slug;
    next.name = current->name;
    if (next == *current) {
        return;
    }
    *current = std::move(next);
    pending_.insert(path);
    dirty_ = true;
    if (!gone_) {
        autosaveTimer_.start();
    } else {
        tryResume();
    }
}

bool CollectionSession::updateFolderSettings(const core::ItemPath& path, const core::Auth& auth,
                                             const core::Options& defaults) {
    if (path.empty() || core::findFolder(model_, path) == nullptr) {
        return false;
    }
    syncWithDisk();
    core::Folder* folder = core::findFolder(model_, path);
    if (folder == nullptr) {
        return false;
    }
    if (folder->auth == auth && folder->defaults == defaults) {
        return true; // nothing to write
    }
    const core::Auth oldAuth = folder->auth;
    const core::Options oldDefaults = folder->defaults;
    const bool wasDirty = dirty_;
    folder->auth = auth;
    folder->defaults = defaults;
    if (afterStructuralChange()) {
        return true;
    }
    // Nothing unsaved may stay in the model: it would be used for sending and dropped by the
    // next merge. The failure was reported by `problem`.
    if (core::Folder* again = core::findFolder(model_, path); again != nullptr) {
        again->auth = oldAuth;
        again->defaults = oldDefaults;
    }
    dirty_ = wasDirty;
    emit structureChanged();
    return false;
}

bool CollectionSession::updateCollectionSettings(const core::Auth& auth,
                                                 const core::Options& defaults) {
    syncWithDisk();
    if (model_.auth == auth && model_.defaults == defaults) {
        return true; // nothing to write
    }
    const core::Auth oldAuth = model_.auth;
    const core::Options oldDefaults = model_.defaults;
    const bool wasDirty = dirty_;
    model_.auth = auth;
    model_.defaults = defaults;
    if (afterStructuralChange()) {
        return true;
    }
    model_.auth = oldAuth;
    model_.defaults = oldDefaults;
    dirty_ = wasDirty;
    emit structureChanged();
    return false;
}

bool CollectionSession::updateFolderScripts(const core::ItemPath& path,
                                            const std::optional<std::string>& pre,
                                            const std::optional<std::string>& test) {
    syncWithDisk();
    core::Folder* folder = core::findFolder(model_, path); // the root for an empty path
    if (folder == nullptr) {
        emit problem("The folder no longer exists, its scripts were not saved");
        return false;
    }
    const std::string newPre = pre.value_or(folder->preRequestScript);
    const std::string newTest = test.value_or(folder->testScript);
    if (folder->preRequestScript == newPre && folder->testScript == newTest) {
        return true; // nothing to write
    }
    const std::string oldPre = folder->preRequestScript;
    const std::string oldTest = folder->testScript;
    const bool wasDirty = dirty_;
    folder->preRequestScript = newPre;
    folder->testScript = newTest;
    if (afterStructuralChange()) {
        return true;
    }
    // Nothing unsaved may stay in the model: it would be used for sending.
    core::Folder* again = core::findFolder(model_, path);
    if (again != nullptr) {
        again->preRequestScript = oldPre;
        again->testScript = oldTest;
    }
    dirty_ = wasDirty;
    emit structureChanged();
    return false;
}

fs::path CollectionSession::dirOf(const core::ItemPath& folder) const {
    fs::path dir = root_;
    for (const auto& slug : folder) {
        dir /= fromUtf8(slug);
    }
    return dir;
}

bool CollectionSession::inUseOnDisk(const core::ItemPath& folder, const std::string& slug) const {
    const auto names = storage::namesInUse(dirOf(folder));
    return std::ranges::any_of(
        names, [&](const std::string& name) { return sameIgnoringAsciiCase(name, slug); });
}

std::optional<core::ItemPath> CollectionSession::addRequest(const core::ItemPath& folder,
                                                            const QString& name) {
    syncWithDisk();
    auto path = withReservedSlugs(
        folder, {}, [&] { return core::addRequest(model_, folder, name.toStdString(), {}); });
    if (!path) {
        return std::nullopt;
    }
    pending_.insert(*path);
    afterStructuralChange();
    return path;
}

std::optional<core::ItemPath> CollectionSession::addFolder(const core::ItemPath& parent,
                                                           const QString& name) {
    syncWithDisk();
    auto path = withReservedSlugs(
        parent, {}, [&] { return core::addFolder(model_, parent, name.toStdString()); });
    if (!path) {
        return std::nullopt;
    }
    afterStructuralChange();
    return path;
}

std::optional<core::ItemPath> CollectionSession::renameItem(const core::ItemPath& path,
                                                            const QString& newName) {
    if (path.empty()) {
        return std::nullopt;
    }
    syncWithDisk();
    const bool isFolder = core::findFolder(model_, path) != nullptr;
    const core::ItemPath parent(path.begin(), path.end() - 1);
    const core::Collection before = model_;
    auto newPath = withReservedSlugs(
        parent, path.back(), [&] { return core::renameItem(model_, path, newName.toStdString()); });
    if (!newPath) {
        return std::nullopt;
    }
    const bool moved = *newPath != path;
    // A folder moves as a whole directory, so files the app does not know (notes, *.local.yaml,
    // files it could not read) move with it. A request whose name changes only in ASCII case
    // is renamed too: on a case-insensitive file system writing the new name would overwrite
    // the old file and deleting the old name would delete it.
    const bool renameOnDisk =
        moved && !gone_ && (isFolder || sameIgnoringAsciiCase(path.back(), newPath->back())) &&
        fs::exists(isFolder ? dirOf(path) : dirOf(path).concat(kRequestSuffix));
    if (renameOnDisk) {
        unwatch(path, isFolder);
        const auto result = storage::renameItemOnDisk(root_, path, newPath->back(), isFolder);
        saveCache_.clear();
        if (!result.ok) {
            model_ = before;
            rearmWatcher();
            emit problem(QString::fromStdString(result.error));
            return std::nullopt;
        }
    }
    if (moved) {
        remapPending(path, *newPath);
    }
    dirty_ = true;
    // The new files first; the old ones only once the new ones are safely on disk.
    if (save(Sync::AlreadyDone) && moved && !renameOnDisk) {
        unwatch(path, isFolder);
        const auto removed = storage::removeItemFiles(root_, path, isFolder);
        saveCache_.clear();
        reportRemoveResult(removed.ok, removed.error, removed.skipped);
        rearmWatcher();
    }
    if (moved) {
        rekeyFolderLocals(path, *newPath);
        emit itemMoved(path, *newPath);
    }
    emit structureChanged();
    return newPath;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `from` and `to` like `itemMoved`
void CollectionSession::remapPending(const core::ItemPath& from, const core::ItemPath& to) {
    std::set<core::ItemPath> remapped;
    for (const auto& p : pending_) {
        if (startsWith(p, from)) {
            core::ItemPath movedPath = to;
            movedPath.insert(movedPath.end(), p.begin() + static_cast<std::ptrdiff_t>(from.size()),
                             p.end());
            remapped.insert(std::move(movedPath));
        } else {
            remapped.insert(p);
        }
    }
    pending_ = std::move(remapped);
}

bool CollectionSession::canMoveInto(const core::ItemPath& path,
                                    const core::ItemPath& newParent) const {
    return core::canMoveInto(model_, path, newParent);
}

std::optional<core::ItemPath> CollectionSession::moveItem(const core::ItemPath& path,
                                                          const core::ItemPath& newParent,
                                                          std::size_t index) {
    if (path.empty()) {
        return std::nullopt;
    }
    syncWithDisk();
    if (gone_ && !tryResume()) {
        reportGone();
        return std::nullopt;
    }
    if (!core::canMoveInto(model_, path, newParent)) {
        return std::nullopt;
    }
    const bool isFolder = core::findFolder(model_, path) != nullptr;
    const core::ItemPath oldParent(path.begin(), path.end() - 1);
    const core::Collection before = model_;
    std::optional<core::ItemPath> newPath;
    if (oldParent == newParent) {
        newPath = core::moveItem(model_, path, newParent, index); // only `order` changes
    } else {
        // The placeholders that reserve the names in use on disk must not end up in the order
        // nor shift `index`: the target's order is its display order as shown, plus the item.
        std::vector<std::string> order = core::displayOrder(*core::findFolder(model_, newParent));
        newPath = withReservedSlugs(newParent, {},
                                    [&] { return core::moveItem(model_, path, newParent, index); });
        if (newPath) {
            order.insert(order.begin() + static_cast<std::ptrdiff_t>(std::min(index, order.size())),
                         newPath->back());
            core::findFolder(model_, newParent)->order = std::move(order);
        }
    }
    if (!newPath || model_ == before) {
        return newPath; // the place it already has: nothing to write
    }
    const bool moved = *newPath != path;
    if (moved && fs::exists(isFolder ? dirOf(path) : dirOf(path).concat(kRequestSuffix))) {
        // Folders move as a whole directory, so unknown files move along; requests with their
        // scripts. A request never saved yet has no files: the save below writes it.
        unwatch(path, isFolder);
        const auto result =
            storage::moveItemOnDisk(root_, path, newParent, newPath->back(), isFolder);
        saveCache_.clear();
        if (!result.ok) {
            model_ = before;
            rearmWatcher();
            emit problem(QString::fromStdString(result.error));
            return std::nullopt;
        }
    }
    if (moved) {
        remapPending(path, *newPath);
    }
    dirty_ = true;
    save(Sync::AlreadyDone);
    if (moved) {
        rekeyFolderLocals(path, *newPath);
        emit itemMoved(path, *newPath);
    }
    emit structureChanged();
    return newPath;
}

std::optional<core::ItemPath> CollectionSession::duplicateRequest(const core::ItemPath& path) {
    if (path.empty()) {
        return std::nullopt;
    }
    syncWithDisk();
    const core::ItemPath parent(path.begin(), path.end() - 1);
    auto copy = withReservedSlugs(parent, {}, [&] { return core::duplicateRequest(model_, path); });
    if (!copy) {
        return std::nullopt;
    }
    pending_.insert(*copy);
    afterStructuralChange();
    return copy;
}

std::optional<core::ItemPath> CollectionSession::duplicateFolder(const core::ItemPath& path) {
    if (path.empty()) {
        return std::nullopt;
    }
    syncWithDisk();
    const core::ItemPath parent(path.begin(), path.end() - 1);
    auto copy = withReservedSlugs(parent, {}, [&] { return core::duplicateFolder(model_, path); });
    if (!copy) {
        return std::nullopt;
    }
    // Listed as unsaved should the save fail.
    std::vector<std::pair<core::ItemPath, const core::Folder*>> stack{
        {*copy, core::findFolder(model_, *copy)}};
    while (!stack.empty()) {
        auto [at, folder] = stack.back();
        stack.pop_back();
        for (const auto& request : folder->requests) {
            core::ItemPath p = at;
            p.push_back(request.slug);
            pending_.insert(std::move(p));
        }
        for (const auto& sub : folder->folders) {
            core::ItemPath p = at;
            p.push_back(sub.slug);
            stack.emplace_back(std::move(p), &sub);
        }
    }
    afterStructuralChange();
    return copy;
}

std::optional<core::ItemPath> CollectionSession::restoreRequest(const core::ItemPath& path,
                                                                const core::RequestItem& item) {
    if (path.empty()) {
        return std::nullopt;
    }
    syncWithDisk();
    if (gone_ && !tryResume()) {
        reportGone();
        return std::nullopt;
    }
    if (core::findRequest(model_, path) != nullptr) {
        // Back on disk meanwhile (for example `git checkout`): the edits go to that request.
        updateRequest(path, item);
        return path;
    }
    const core::ItemPath folder(path.begin(), path.end() - 1);
    // A missing parent folder is recreated, unless that name is in use on disk (a folder that
    // cannot be read, a plain directory, a file): those are never adopted or overwritten.
    core::ItemPath parent;
    for (const auto& slug : folder) {
        core::ItemPath next = parent;
        next.push_back(slug);
        if (core::findFolder(model_, next) == nullptr && inUseOnDisk(parent, slug)) {
            emit problem(QString::fromStdString(item.name) +
                         " could not be put back: " + QString::fromStdString(slug) +
                         " exists on disk but is not a folder the app can read");
            return std::nullopt;
        }
        parent = std::move(next);
    }
    core::RequestItem restored = item;
    restored.slug = path.back();
    core::ItemPath finalPath = path;
    if (const core::Folder* existing = core::findFolder(model_, folder); existing != nullptr) {
        const auto same = [&](const auto& other) {
            return sameIgnoringAsciiCase(other.slug, restored.slug);
        };
        if (std::ranges::any_of(existing->folders, same) ||
            std::ranges::any_of(existing->requests, same) || inUseOnDisk(folder, restored.slug)) {
            restored.slug = withReservedSlugs(folder, {}, [&] {
                return core::uniqueSlug(*core::findFolder(model_, folder), item.name);
            });
            finalPath.back() = restored.slug;
        }
    }
    reinsert(model_, folderNames_, finalPath, restored);
    pending_.insert(finalPath);
    dirty_ = true;
    save(Sync::AlreadyDone);
    if (finalPath != path) {
        rekeyFolderLocals(path, finalPath);
        emit itemMoved(path, finalPath);
    }
    emit structureChanged();
    return finalPath;
}

bool CollectionSession::removeItem(const core::ItemPath& path) {
    if (path.empty()) {
        return false;
    }
    syncWithDisk();
    const bool isFolder = core::findFolder(model_, path) != nullptr;
    if (!core::removeItem(model_, path)) {
        return false;
    }
    std::erase_if(pending_, [&](const core::ItemPath& p) { return startsWith(p, path); });
    dirty_ = true;
    if (!gone_) {
        unwatch(path, isFolder);
        const auto removed = storage::removeItemFiles(root_, path, isFolder);
        saveCache_.clear();
        reportRemoveResult(removed.ok, removed.error, removed.skipped);
        save(Sync::AlreadyDone);
        if (!removed.skipped.empty()) {
            // Files kept on disk may bring the item back; the disk may not have changed at all,
            // so only a forced reload shows what is there.
            syncWithDisk(SyncMode::Always);
        }
    }
    if (isFolder) {
        rekeyFolderLocals(path, {});
    }
    emit itemRemoved(path);
    emit structureChanged();
    return true;
}

bool CollectionSession::flush() {
    if (gone_ && !tryResume()) {
        reportGone();
        return false;
    }
    return !dirty_ || save();
}

bool CollectionSession::afterStructuralChange() {
    dirty_ = true;
    const bool ok = save(Sync::AlreadyDone);
    emit structureChanged();
    return ok;
}

void CollectionSession::reportRemoveResult(bool ok, const std::string& error,
                                           const std::vector<fs::path>& skipped) {
    if (!ok) {
        emit problem(QString::fromStdString(error));
    }
    if (!skipped.empty()) {
        QStringList names;
        for (const auto& p : skipped) {
            names << QDir::toNativeSeparators(toQString(p));
        }
        emit problem("Kept files the app could not read or did not create: " + names.join(", "));
    }
}

void CollectionSession::syncWithDisk(SyncMode mode) {
    if (gone_) {
        return;
    }
    if (mode == SyncMode::Always) {
        reloadTimer_.stop();
        reload();
        return;
    }
    // The reload is what keeps a save from writing over a change made on disk. When the watcher
    // reported nothing, no reload is pending and every stamp of the last load still matches,
    // the disk holds what that load saw: skip it.
    bool needed = (diskChangedSinceLoad_ || reloadTimer_.isActive()) && !absorbOwnWrites();
    reloadTimer_.stop();
    needed = needed || !diskMatchesSnapshot();
    if (needed) {
        reload();
    }
}

bool CollectionSession::save(Sync sync) {
    if (sync == Sync::First) {
        // Never write a stale model over changes another program made: take them in first.
        syncWithDisk();
    }
    if (gone_) {
        return false;
    }
    autosaveTimer_.stop();
    saving_ = true;
    const auto result = storage::saveCollection(root_, model_, &saveCache_);
    saving_ = false;
    if (!result.ok) {
        if (!fs::exists(root_ / "collection.yaml")) {
            markGone();
            return false;
        }
        const QString message = QString::fromStdString(result.error);
        lastSaveError_ = message;
        // The same message is not repeated while the retries below keep failing.
        if (!reportedFolderProblems_.contains(message)) {
            reportedFolderProblems_.insert(message);
            emit problem(message);
        }
        // Part of it may have been written: know what is on disk now.
        if (auto loaded = storage::loadCollection(root_); loaded.collection) {
            onDisk_ = std::move(*loaded.collection);
        }
        rearmWatcher();
        if (dirty_) {
            autosaveTimer_.start(); // edits are still pending: try again
        }
        return false;
    }
    onDisk_ = model_;
    rememberFolderNames(model_);
    lastSaveError_.clear();
    reportedFolderProblems_.clear();
    pending_.clear();
    dirty_ = false;
    // The files written are in their directories now: a later report of those directories
    // compares against these names too.
    for (const auto& rel : result.written) {
        fs::path file = root_ / rel;
        file.make_preferred(); // `rel` has `/` separators; the keys have native ones
        if (const auto names = diskNames_.find(file.parent_path().native());
            names != diskNames_.end()) {
            names->second.insert(file.filename().native());
        }
        lastWritten_ = std::move(file);
    }
    if (!result.written.empty()) {
        std::error_code ec;
        const fs::file_time_type written = fs::last_write_time(lastWritten_, ec);
        if (!ec) {
            lastWrittenTime_ = written; // on failure the previous time stands
        }
    }
    rewatchWritten(result.written);
    emit saved();
    return true;
}

void CollectionSession::rewatchWritten(const std::vector<fs::path>& written) {
#ifdef _WIN32
    if (tree_->watching()) {
        // The tree watch sees new inodes too: only the lists of what to pass on grow.
        bool newDir = false;
        for (const auto& rel : written) {
            treeFiles_.insert(watchPath(root_ / rel));
            newDir = newDir || !treeDirs_.contains(watchPath((root_ / rel).parent_path()));
        }
        if (newDir) {
            rearmWatcher();
        }
        return;
    }
#endif
    // A few files replaced in watched directories: watch the new inodes of just those. Anything
    // else (a new folder, many files) re-arms everything. The reload that the watcher's report
    // of these writes triggers re-arms everything anyway.
    constexpr std::size_t kFewFiles = 16;
    const QStringList watchedDirs = watcher_.directories();
    const bool few =
        written.size() <= kFewFiles && std::ranges::all_of(written, [&](const fs::path& rel) {
            return watchedDirs.contains(watchPath((root_ / rel).parent_path()));
        });
    if (!few) {
        rearmWatcher();
        return;
    }
    for (const auto& rel : written) {
        const QString file = watchPath(root_ / rel);
        watcher_.removePath(file);
        watcher_.addPath(file);
    }
}

void CollectionSession::autosave() {
    if (gone_) {
        tryResume();
    } else if (dirty_) {
        save();
    }
}

QStringList CollectionSession::unsavedRequestNames() const {
    QStringList names;
    if (!dirty_) {
        return names;
    }
    for (const auto& path : pending_) {
        if (const auto* item = core::findRequest(model_, path)) {
            names << QString::fromStdString(item->name);
        }
    }
    names.sort(Qt::CaseInsensitive);
    return names;
}

} // namespace mr::ui
