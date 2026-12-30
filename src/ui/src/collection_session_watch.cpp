#include "collection_session_util.h"
#include "mr/core/collection.h"
#include "mr/ui/collection_session.h"

#include <cstddef>
#include <filesystem>
#include <ios>
#include <system_error>
#include <vector>
#ifdef _WIN32
#include "win_tree_watcher.h"
#endif

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <mr/storage/store.h>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace mr::ui {

using namespace detail;

QStringList CollectionSession::watchedPathsForTest() const {
    QStringList paths = watcher_.files() + watcher_.directories();
#ifdef _WIN32
    if (tree_->watching()) {
        paths += QStringList(treeFiles_.begin(), treeFiles_.end());
        paths += QStringList(treeDirs_.begin(), treeDirs_.end());
    }
#endif
    return paths;
}

void CollectionSession::blockWatcherForTest(bool blocked) {
    watcher_.blockSignals(blocked);
#ifdef _WIN32
    treeBlocked_ = blocked;
#endif
}

void CollectionSession::onWatcherEvent(const QString& path, bool directory) {
    // Something changed there (maybe our own write): a change that kept a file's size and time
    // must not be hidden by the save cache, nor the reload before the next save skipped.
    // The one path normalised: every key is built normal (from `root_`), the watcher's spelling
    // may differ ("a//b", "a/b/", on Windows `/` for `\`).
    const fs::path where(storage::pathKey(toPath(path)));
    if (directory) {
        saveCache_.forgetIn(where);
        reportedDirs_.insert(where.native());
    } else {
        saveCache_.forget(where);
        reportedFiles_.insert(where.native());
    }
    diskChangedSinceLoad_ = true;
    scheduleReload();
}

namespace {
/// Reads all bytes of the regular file @p file; false when it cannot be read.
bool readBytes(const fs::path& file, std::string& out) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

/// How recent a time must be for a stamp to be racy. A file system's clock ticks coarsely (a
/// few milliseconds on Linux, 2 s on FAT): a change in the tick of a stamp can keep its time.
/// "Recent" is measured against `racyFrom` (the earlier of the client's clock and the file
/// system's own, see there), so a file server whose clock runs behind the client's still has
/// racy stamps; a stamp newer than the client's clock is racy too.
constexpr auto kRacyStampWindow = std::chrono::seconds(2);

/// Size and time of @p p now (a directory: time only), with `racy` set when the time is less
/// than `kRacyStampWindow` before @p racyFrom, or after it; false when it cannot be read.
template <class Stamp>
bool stampNow(const fs::path& p, bool directory, Stamp& stamp, fs::file_time_type racyFrom) {
    std::error_code ec;
    stamp = Stamp{.directory = directory};
    stamp.mtime = fs::last_write_time(p, ec);
    if (!ec && !directory) {
        stamp.size = fs::file_size(p, ec);
    }
    stamp.racy = stamp.mtime + kRacyStampWindow >= racyFrom;
    return !ec;
}

/// The names in @p dir; nullopt when it cannot be listed.
std::optional<std::set<fs::path::string_type>> namesIn(const fs::path& dir) {
    std::set<fs::path::string_type> names;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        names.insert(it->path().filename().native());
    }
    if (ec) {
        return std::nullopt;
    }
    return names;
}

/// True when a load may read @p file (YAML files and scripts). `tokens.local.yaml` is read by the
/// token broker, never by a load.
bool mayBeLoaded(const fs::path& file) {
    if (file.filename() == "tokens.local.yaml") {
        return false;
    }
    const auto ext = file.extension();
    return ext == ".yaml" || ext == ".js";
}
} // namespace

void CollectionSession::onReloadTimer() {
    if (!gone_ && diskChangedSinceLoad_ && absorbOwnWrites()) {
        return;
    }
    reload();
}

fs::file_time_type CollectionSession::racyFrom() const {
    auto from = fs::file_time_type::clock::now();
    if (!lastWritten_.empty()) {
        // The time of the file the session wrote last is the file system's clock (a file server
        // may run behind the client): look at it now, so a later touch counts too.
        std::error_code ec;
        const auto written = fs::last_write_time(lastWritten_, ec);
        from = std::min(from, ec ? lastWrittenTime_ : written);
    }
    return from;
}

bool CollectionSession::absorbOwnWrites() {
    if (!haveDiskSnapshot_) {
        return false;
    }
    std::vector<std::pair<fs::path::string_type, DiskStamp>> refreshed;
    std::vector<fs::path> confirmed;
    const auto from = racyFrom();
    const auto stampOf = [from](const fs::path& p, bool directory, DiskStamp& stamp) {
        return stampNow(p, directory, stamp, from);
    };
    // True when the file @p p holds exactly what the save cache saw there.
    const auto ours = [this](const fs::path& p) {
        std::string bytes;
        return readBytes(p, bytes) && saveCache_.holds(p, bytes);
    };
    for (const auto& native : reportedDirs_) {
        const fs::path dir(native);
        const auto expected = diskNames_.find(native);
        if (expected == diskNames_.end()) {
            return false;
        }
        const auto names = namesIn(dir);
        if (!names || *names != expected->second) {
            return false; // an entry was added or removed (not by a save)
        }
        for (const auto& name : *names) {
            const fs::path p = dir / name;
            std::error_code typeEc;
            const auto status = fs::symlink_status(p, typeEc);
            const bool isDir = fs::is_directory(status);
            if (typeEc || !(isDir || fs::is_regular_file(status) || fs::is_symlink(status))) {
                continue;
            }
            DiskStamp now;
            if (!stampOf(p, isDir, now)) {
                return false;
            }
            const auto& key = p.native(); // `dir` is a key: so is `dir / name`
            const auto known = diskStamps_.find(key);
            const bool same = known != diskStamps_.end() && known->second.mtime == now.mtime &&
                              known->second.size == now.size;
            if (isDir) {
                if (known != diskStamps_.end() && !reportedDirs_.contains(key) &&
                    (!same || (known->second.racy && !racyStampHolds(p, true)))) {
                    return false; // changed, and not reported itself (a folder is checked alone)
                }
            } else if (saveCache_.knows(p)) {
                // An outside tool may keep size and time (or the directory may be all that was
                // reported): the bytes decide.
                if (!ours(p)) {
                    return false;
                }
                confirmed.push_back(p);
            } else if (!same || (mayBeLoaded(p) && known->second.racy)) {
                // Changed, or a file the load reads (e.g. collection.local.yaml, which saves do
                // not read) whose stamp may hide a change made in its tick. With a stamp older than
                // that, an unchanged one holds: each file the load reads has its own watch, so an
                // edit in place is reported for the file itself.
                return false;
            }
            if (!same) {
                refreshed.emplace_back(key, now);
            }
        }
        DiskStamp own;
        if (!stampOf(dir, true, own)) {
            return false;
        }
        refreshed.emplace_back(native, own);
    }
    for (const auto& native : reportedFiles_) {
        const fs::path p(native);
        DiskStamp now;
        if (!ours(p) || !stampOf(p, false, now)) {
            return false;
        }
        refreshed.emplace_back(native, now);
        confirmed.push_back(p);
    }
    for (auto& [native, stamp] : refreshed) {
        diskStamps_.insert_or_assign(native, stamp);
    }
    // What the reports made the save cache forget is still true: keep it.
    for (const auto& p : confirmed) {
        saveCache_.confirm(p);
    }
    reportedFiles_.clear();
    reportedDirs_.clear();
    diskChangedSinceLoad_ = false;
    ++ownWritesAbsorbed_;
    return true;
}

void CollectionSession::takeDiskSnapshot() {
    diskStamps_.clear();
    diskNames_.clear();
    haveDiskSnapshot_ = false;
    const auto from = racyFrom();
    // Every path here is built from `root_` (a key) and directory entries: keys already.
    const auto add = [this, from](const fs::path& p, bool directory) {
        DiskStamp stamp;
        if (stampNow(p, directory, stamp, from)) {
            diskStamps_.insert_or_assign(p.native(), stamp);
        }
    };
    const auto walk = [&](const auto& self, const fs::path& dir) -> void {
        add(dir, true);
        auto& names = diskNames_[dir.native()];
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const fs::path& p = it->path();
            names.insert(p.filename().native());
            std::error_code typeEc;
            const auto status = it->symlink_status(typeEc);
            if (typeEc) {
                continue;
            }
            if (fs::is_directory(status)) {
                std::error_code folderEc;
                if (fs::is_regular_file(p / "folder.yaml", folderEc) ||
                    (dir == root_ && p.filename() == "environments")) {
                    self(self, p);
                } else {
                    add(p, true); // a folder.yaml added there changes its time...
                    // ...unless in the tick of that stamp: then its names tell (it is not watched)
                    if (auto plainNames = namesIn(p)) {
                        diskNames_.insert_or_assign(p.native(), std::move(*plainNames));
                    }
                }
            } else if (fs::is_regular_file(status) || fs::is_symlink(status)) {
                add(p, false);
            }
        }
    };
    walk(walk, root_);
    haveDiskSnapshot_ = true;
}

bool CollectionSession::namesMatch(const fs::path& dir) const {
    const auto expected = diskNames_.find(dir.native());
    if (expected == diskNames_.end()) {
        return false;
    }
    const auto names = namesIn(dir);
    return names && *names == expected->second;
}

bool CollectionSession::racyStampHolds(const fs::path& p, bool directory) const {
    if (directory) {
        return namesMatch(p);
    }
    if (!mayBeLoaded(p)) {
        return true; // the load does not read it (e.g. .gitignore): it cannot change the model
    }
    std::string bytes;
    return saveCache_.knows(p) && readBytes(p, bytes) && saveCache_.holds(p, bytes);
}

bool CollectionSession::diskMatchesSnapshot() {
    if (!haveDiskSnapshot_) {
        return false;
    }
    const auto from = racyFrom();
    for (auto& [native, stamp] : diskStamps_) {
        const fs::path p(native);
        DiskStamp now;
        if (!stampNow(p, stamp.directory, now, from) || now.mtime != stamp.mtime ||
            now.size != stamp.size) {
            return false;
        }
        if (stamp.racy) {
            // Taken in the clock tick of a change, maybe: look at what is there.
            if (!racyStampHolds(p, stamp.directory)) {
                if (!stamp.directory) {
                    // Changed in its tick, maybe: the save must not trust what it saw there (e.g.
                    // that it parses).
                    saveCache_.forget(p);
                }
                return false;
            }
            stamp.racy = now.racy; // once old enough, the stamp alone is proof again
        }
    }
    return true;
}

void CollectionSession::scheduleReload() {
    if (saving_) {
        return;
    }
    if (!reloadTimer_.isActive()) {
        reloadTimer_.start();
    }
}

void CollectionSession::markGone() {
    if (gone_) {
        return;
    }
    gone_ = true;
    autosaveTimer_.stop();
    reloadTimer_.stop();
#ifdef _WIN32
    tree_->stop();
    treeFiles_.clear();
    treeDirs_.clear();
#endif
    if (const auto files = watcher_.files(); !files.isEmpty()) {
        watcher_.removePaths(files);
    }
    if (const auto dirs = watcher_.directories(); !dirs.isEmpty()) {
        watcher_.removePaths(dirs);
    }
    watchForReturn();
    reportGone();
}

void CollectionSession::reportGone() {
    const QString message =
        QString("Collection folder %1 is no longer available").arg(QDir::toNativeSeparators(dir_));
    lastSaveError_ = message;
    if (goneReported_) {
        return;
    }
    goneReported_ = true;
    emit problem(message);
}

void CollectionSession::watchForReturn() {
    // Watch the collection directory (if it is still there) and its nearest existing ancestor,
    // so its return (git checkout, a rename back) is noticed.
    QStringList wanted;
    if (QFileInfo(dir_).isDir()) {
        wanted << QFileInfo(dir_).absoluteFilePath();
    }
    for (QDir up(QFileInfo(dir_).absolutePath());;) {
        if (up.exists()) {
            wanted << up.absolutePath();
            break;
        }
        if (!up.cdUp()) {
            break;
        }
    }
    if (const auto files = watcher_.files(); !files.isEmpty()) {
        watcher_.removePaths(files);
    }
    const QStringList watched = watcher_.directories();
    QStringList stale;
    for (const auto& d : watched) {
        if (!wanted.contains(d)) {
            stale << d;
        }
    }
    if (!stale.isEmpty()) {
        watcher_.removePaths(stale);
    }
    QStringList add;
    for (const auto& d : wanted) {
        if (!watched.contains(d)) {
            add << d;
        }
    }
    if (!add.isEmpty()) {
        watcher_.addPaths(add);
    }
}

bool CollectionSession::tryResume() {
    if (!gone_) {
        return true;
    }
    if (!storage::loadCollection(root_).collection) {
        return false;
    }
    gone_ = false;
    goneReported_ = false;
    const bool hadEdits = dirty_;
    reload(); // takes in what is on disk now; pending edits win as usual
    if (gone_) {
        return false;
    }
    if (!dirty_) {
        lastSaveError_.clear(); // nothing waits to be written: the "gone" error is over
    }
    const bool saved = !dirty_ || save(Sync::AlreadyDone);
    const QString where = QDir::toNativeSeparators(dir_);
    if (!hadEdits) {
        emit problem(QString("Collection folder %1 is back").arg(where));
    } else if (saved) {
        emit problem(QString("Collection folder %1 is back; your edits were saved").arg(where));
    }
    return !gone_;
}

void CollectionSession::reload() {
    if (gone_) {
        watchForReturn(); // before looking, so a change made meanwhile is not missed
        tryResume();
        return;
    }
    if (!fs::exists(root_ / "collection.yaml")) {
        markGone();
        return;
    }
    // Fresh watches and stamps before reading, so a change made while we read is not missed.
    rearmWatcher();
    diskChangedSinceLoad_ = false;
    reportedFiles_.clear();
    reportedDirs_.clear();
    takeDiskSnapshot();
    ++fullLoads_;
    auto loaded = storage::loadCollection(root_);
    if (!loaded.collection) {
        haveDiskSnapshot_ = false; // nothing was taken in: look again next time
        const auto error = QString::fromStdString(loaded.error);
        if (error != lastLoadError_) {
            lastLoadError_ = error;
            emit problem(error);
        }
        return;
    }
    lastLoadError_.clear();
    const auto envBefore = snapshotEnvironments();
    QStringList warnings;
    for (const auto& w : loaded.warnings) {
        warnings << QString::fromStdString(w);
    }
    QStringList newWarnings;
    for (const auto& w : warnings) {
        if (!warnings_.contains(w)) {
            newWarnings << w;
        }
    }
    warnings_ = warnings;
    unreadable_ = std::move(loaded.unreadable);
    const core::Collection& disk = *loaded.collection;
    rememberFolderNames(disk);
    if (sameCollection(disk, onDisk_)) {
        // Our own write, or nothing that matters.
    } else if (sameCollection(disk, model_)) {
        // Every pending edit is on disk already (written by another program, or by a save that
        // failed part way): nothing to write, nothing failed.
        onDisk_ = disk;
        const bool hadPending = dirty_;
        pending_.clear();
        dirty_ = false;
        lastSaveError_.clear();
        autosaveTimer_.stop();
        if (hadPending) {
            emit saved();
        }
    } else {
        merge(disk);
    }
    takeInEnvironments(envBefore, loaded.local);
    rearmWatcher();
    for (const auto& w : newWarnings) {
        emit problem(w);
    }
}

void CollectionSession::merge(const core::Collection& disk) {
    rememberFolderNames(model_);
    const RequestMap diskRequests = requestsOf(disk);
    const RequestMap baseRequests = requestsOf(onDisk_);
    const RequestMap localRequests = requestsOf(model_);
    core::Collection merged = disk;
    QStringList messages;
    std::vector<core::ItemPath> changed;

    // Unsaved local edits win; they are written by the next save.
    for (auto it = pending_.begin(); it != pending_.end();) {
        const auto local = localRequests.find(*it);
        if (local == localRequests.end()) {
            it = pending_.erase(it);
            continue;
        }
        const core::RequestItem& mine = *local->second;
        const auto onDisk = diskRequests.find(*it);
        const auto base = baseRequests.find(*it);
        const QString name = QString::fromStdString(mine.name);
        if (onDisk != diskRequests.end()) {
            if (base != baseRequests.end() && *onDisk->second != *base->second &&
                *onDisk->second != mine) {
                messages << name + " changed on disk; your edits were kept";
            }
            *core::findRequest(merged, *it) = mine;
        } else {
            if (isUnreadable(*it)) {
                messages << name + " could not be read on disk; your edits were kept";
            } else if (base != baseRequests.end()) {
                messages << name + " was deleted on disk; your edits were kept";
            }
            reinsert(merged, folderNames_, *it, mine);
        }
        ++it;
    }
    for (const auto& [path, item] : diskRequests) {
        if (pending_.contains(path)) {
            continue;
        }
        if (const auto local = localRequests.find(path);
            local != localRequests.end() && *local->second != *item) {
            changed.push_back(path);
        }
    }

    const bool structureDiffers = !sameStructure(merged, model_);
    model_ = std::move(merged);
    onDisk_ = disk;
    dirty_ = !pending_.empty();
    if (dirty_ && !autosaveTimer_.isActive()) {
        autosaveTimer_.start();
    }
    for (const auto& m : messages) {
        emit problem(m);
    }
    if (structureDiffers) {
        emit structureChanged();
    }
    for (const auto& path : changed) {
        emit requestChangedOnDisk(path);
    }
}

void CollectionSession::unwatch(const core::ItemPath& path, bool isFolder) {
    // An open watch handle can keep Windows from deleting a directory: drop the item's watches.
#ifdef _WIN32
    if (tree_->watching()) {
        return; // the tree watch holds no handle below the root; the next re-arm drops the paths
    }
#endif
    fs::path target = root_;
    for (const auto& slug : path) {
        target /= fromUtf8(slug);
    }
    QStringList drop;
    if (isFolder) {
        const QString prefix = watchPath(target);
        const auto under = [&](const QString& p) {
            return p == prefix || p.startsWith(prefix + '/') || p.startsWith(prefix + '\\');
        };
        for (const auto& p : watcher_.files() + watcher_.directories()) {
            if (under(p)) {
                drop << p;
            }
        }
    } else {
        const QStringList files = watcher_.files();
        for (const char* suffix : {".request.yaml", ".pre.js", ".test.js"}) {
            fs::path f = target;
            f += fromUtf8(suffix);
            if (const QString q = watchPath(f); files.contains(q)) {
                drop << q;
            }
        }
    }
    if (!drop.isEmpty()) {
        watcher_.removePaths(drop);
    }
}

bool CollectionSession::isUnreadable(const core::ItemPath& requestPath) const {
    if (requestPath.empty()) {
        return false;
    }
    fs::path rel;
    for (std::size_t i = 0; i + 1 < requestPath.size(); ++i) {
        rel /= fromUtf8(requestPath[i]);
    }
    rel /= fromUtf8(requestPath.back() + std::string(kRequestSuffix));
    return std::ranges::any_of(unreadable_, [&](const fs::path& u) {
        return u.lexically_normal() == rel.lexically_normal();
    });
}

void CollectionSession::rearmWatcher() {
    if (gone_) {
        return;
    }
    QStringList dirs;
    QStringList files;
    const auto addFile = [&](const fs::path& p) {
        const QString q = watchPath(p);
        if (QFileInfo::exists(q)) {
            files << q;
        }
    };
    const auto walk = [&](const auto& self, const core::Folder& folder,
                          const fs::path& dir) -> void {
        dirs << watchPath(dir);
        addFile(dir / (folder.slug.empty() ? "collection.yaml" : "folder.yaml"));
        if (!folder.slug.empty()) {
            addFile(dir / "folder.local.yaml"); // its current values, edited in place too
        }
        // The folder's (or, at the root, the collection's) scripts: an edit in place changes no
        // directory entry, so only a watch on the file sees it.
        const char* scriptStem = folder.slug.empty() ? "_collection" : "_folder";
        for (const char* suffix : {".pre.js", ".test.js"}) {
            addFile(dir / fromUtf8(std::string(scriptStem) + suffix));
        }
        for (const auto& r : folder.requests) {
            for (const char* suffix : {".request.yaml", ".pre.js", ".test.js"}) {
                addFile(dir / fromUtf8(r.slug + suffix));
            }
        }
        for (const auto& child : folder.folders) {
            self(self, child, dir / fromUtf8(child.slug));
        }
    };
    walk(walk, model_.root, root_);
    for (const auto& rel : unreadable_) {
        addFile(root_ / rel);
    }
    const auto env = watchEnvironmentFiles();
    dirs += env.dirs;
    files += env.files;
    files.removeDuplicates();
#ifdef _WIN32
    // One handle on the root instead of one per directory (see the class comment); if the root
    // cannot be opened, the per-path watches below are better than none.
    if (tree_->watch(root_)) {
        treeFiles_ = QSet<QString>(files.begin(), files.end());
        treeDirs_ = QSet<QString>(dirs.begin(), dirs.end());
        if (const auto all = watcher_.files() + watcher_.directories(); !all.isEmpty()) {
            watcher_.removePaths(all);
        }
        return;
    }
    treeFiles_.clear();
    treeDirs_.clear();
#endif
    // Files are re-added every time: an editor that saves by renaming leaves the old watch on a
    // deleted inode. Directories are only added when missing.
    if (const auto old = watcher_.files(); !old.isEmpty()) {
        watcher_.removePaths(old);
    }
    // A path the watcher still lists could not be dropped (on Windows, the watch thread may have
    // dropped it already, the list follows later): adding it again would be refused, which is not a
    // watch limit.
    const QStringList kept = watcher_.files();
    files.removeIf([&](const QString& f) { return kept.contains(f); });
    QStringList failed;
    // Test only (`refuseWatchForTest`): these are refused as the watcher would at its limit.
    const auto refuseForTest = [this, &failed](QStringList& paths) {
        if (!refusedForTest_.isEmpty()) {
            paths.removeIf([&](const QString& p) {
                const bool refused = refusedForTest_.contains(p);
                if (refused) {
                    failed << p;
                }
                return refused;
            });
        }
    };
    refuseForTest(files);
    if (!files.isEmpty()) {
        failed += watcher_.addPaths(files);
    }
    const QSet<QString> wanted(dirs.begin(), dirs.end());
    const QStringList watchedList = watcher_.directories();
    const QSet<QString> watchedDirs(watchedList.begin(), watchedList.end());
    QStringList staleDirs;
    for (const auto& d : watchedList) {
        if (!wanted.contains(d)) {
            staleDirs << d;
        }
    }
    if (!staleDirs.isEmpty()) {
        watcher_.removePaths(staleDirs);
    }
    QStringList newDirs;
    for (const auto& d : dirs) {
        if (!watchedDirs.contains(d) && QFileInfo(d).isDir()) {
            newDirs << d;
        }
    }
    refuseForTest(newDirs);
    if (!newDirs.isEmpty()) {
        failed += watcher_.addPaths(newDirs);
    }
    reportRefusedWatches(failed);
}

void CollectionSession::reportRefusedWatches(const QStringList& failed) {
    // A path that vanished meanwhile is not a problem, nor one the watcher already has. One that
    // still exists and is not watched was refused: because the app may not read it (named, once
    // per path) or, when it can be read, because the watch limit was hit (said once).
    const QStringList watchedFiles = watcher_.files();
    const QStringList watchedNow = watcher_.directories();
    bool limitHit = false;
    for (const QString& p : failed) {
        const QFileInfo info(p);
        if (!info.exists() || watchedFiles.contains(p) || watchedNow.contains(p)) {
            continue;
        }
        if (info.isReadable()) {
            limitHit = true;
            continue;
        }
        const QString rel = QDir(watchPath(root_)).relativeFilePath(p);
        if (!unwatchableReported_.contains(rel)) {
            unwatchableReported_.insert(rel);
            emit problem(
                QString("Cannot watch %1; changes made outside the app may be missed").arg(rel));
        }
    }
    if (limitHit && !watchLimitReported_) {
        watchLimitReported_ = true;
        emit problem("Too many files to watch; changes made outside the app may be missed");
    }
}

} // namespace mr::ui
