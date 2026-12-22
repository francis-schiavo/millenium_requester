#include "mr/ui/collection_session.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <algorithm>
#include <cctype>
#include <map>
#include <mr/storage/store.h>
#include <string_view>
#include <utility>

namespace mr::ui {

namespace {

namespace fs = std::filesystem;

/// Name of the placeholder requests that reserve the slugs of unreadable files.
constexpr std::string_view kReservedMarker = "\x01reserved";
constexpr std::string_view kRequestSuffix = ".request.yaml";

fs::path toPath(const QString& s) { return {s.toStdU16String()}; }

QString toQString(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }

std::string utf8(const fs::path& p) {
    const auto s = p.u8string();
    return {s.begin(), s.end()};
}

fs::path fromUtf8(const std::string& s) { return {std::u8string(s.begin(), s.end())}; }

bool sameIgnoringAsciiCase(std::string_view a, std::string_view b) {
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

/// The folder with its children sorted by slug, so two loads compare equal whatever the order
/// of their vectors.
core::Folder normalized(core::Folder f) {
    std::ranges::sort(f.folders, {}, &core::Folder::slug);
    std::ranges::sort(f.requests, {}, &core::RequestItem::slug);
    for (auto& child : f.folders) {
        child = normalized(std::move(child));
    }
    return f;
}

bool sameCollection(const core::Collection& a, const core::Collection& b) {
    return a.name == b.name && normalized(a.root) == normalized(b.root);
}

using RequestMap = std::map<core::ItemPath, const core::RequestItem*>;

void collectRequests(const core::Folder& f, const core::ItemPath& prefix, RequestMap& out) {
    for (const auto& r : f.requests) {
        auto p = prefix;
        p.push_back(r.slug);
        out.emplace(std::move(p), &r);
    }
    for (const auto& child : f.folders) {
        auto p = prefix;
        p.push_back(child.slug);
        collectRequests(child, p, out);
    }
}

RequestMap requestsOf(const core::Collection& c) {
    RequestMap out;
    collectRequests(c.root, {}, out);
    return out;
}

bool startsWith(const core::ItemPath& path, const core::ItemPath& prefix) {
    return path.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), path.begin());
}

/// Puts `item` (taken from `from` at `path`) back into `into`, recreating missing folders.
void reinsert(core::Collection& into, const core::Collection& from, const core::ItemPath& path,
              const core::RequestItem& item) {
    core::ItemPath folderPath;
    core::Folder* parent = &into.root;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        folderPath.push_back(path[i]);
        core::Folder* next = core::findFolder(into, folderPath);
        if (next == nullptr) {
            core::Folder created;
            created.slug = path[i];
            const core::Folder* original = core::findFolder(from, folderPath);
            created.name = original != nullptr ? original->name : path[i];
            parent->order.push_back(created.slug);
            parent->folders.push_back(std::move(created));
            next = &parent->folders.back();
        }
        parent = next;
    }
    if (std::ranges::find(parent->order, item.slug) == parent->order.end()) {
        parent->order.push_back(item.slug);
    }
    parent->requests.push_back(item);
}

} // namespace

CollectionSession::CollectionSession(QString dir, core::Collection model, QStringList warnings,
                                     std::vector<fs::path> unreadable)
    : dir_(std::move(dir)), root_(toPath(dir_)), model_(std::move(model)), onDisk_(model_),
      warnings_(std::move(warnings)), unreadable_(std::move(unreadable)) {
    autosaveTimer_.setSingleShot(true);
    autosaveTimer_.setInterval(kAutosaveDelay);
    connect(&autosaveTimer_, &QTimer::timeout, this, &CollectionSession::autosave);
    reloadTimer_.setSingleShot(true);
    reloadTimer_.setInterval(kReloadDelay);
    connect(&reloadTimer_, &QTimer::timeout, this, &CollectionSession::reload);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, &CollectionSession::scheduleReload);
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this,
            &CollectionSession::scheduleReload);
    rearmWatcher();
}

CollectionSession::~CollectionSession() {
    if (dirty_ && !gone_) {
        blockSignals(true);
        save();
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
    return std::unique_ptr<CollectionSession>(new CollectionSession(
        dir, std::move(*loaded.collection), warnings, std::move(loaded.unreadable)));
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
    }
}

std::vector<std::string> CollectionSession::reservedSlugs(const core::ItemPath& folder) const {
    std::vector<std::string> slugs;
    for (const auto& rel : unreadable_) {
        core::ItemPath parts;
        for (const auto& part : rel) {
            parts.push_back(utf8(part));
        }
        if (parts.empty()) {
            continue;
        }
        const std::string file = parts.back();
        parts.pop_back();
        if (file == "folder.yaml") {
            if (parts.empty()) {
                continue;
            }
            std::string slug = parts.back();
            parts.pop_back();
            if (parts == folder) {
                slugs.push_back(std::move(slug));
            }
        } else if (file.ends_with(kRequestSuffix) && parts == folder) {
            slugs.push_back(file.substr(0, file.size() - kRequestSuffix.size()));
        }
    }
    return slugs;
}

/// Runs `op` (a core tree operation on `model_` inside `folder`) while placeholder requests
/// occupy the slugs of unreadable files there, so the new slug avoids them.
template <class Op> auto CollectionSession::withReservedSlugs(const core::ItemPath& folder, Op op) {
    if (core::Folder* f = core::findFolder(model_, folder); f != nullptr) {
        for (auto& slug : reservedSlugs(folder)) {
            core::RequestItem placeholder;
            placeholder.slug = std::move(slug);
            placeholder.name = kReservedMarker;
            f->requests.push_back(std::move(placeholder));
        }
    }
    auto result = op();
    if (core::Folder* f = core::findFolder(model_, folder); f != nullptr) {
        std::erase_if(f->requests,
                      [](const core::RequestItem& r) { return r.name == kReservedMarker; });
    }
    return result;
}

std::optional<core::ItemPath> CollectionSession::addRequest(const core::ItemPath& folder,
                                                            const QString& name) {
    syncWithDisk();
    auto path = withReservedSlugs(
        folder, [&] { return core::addRequest(model_, folder, name.toStdString(), {}); });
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
        parent, [&] { return core::addFolder(model_, parent, name.toStdString()); });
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
    auto newPath = withReservedSlugs(
        parent, [&] { return core::renameItem(model_, path, newName.toStdString()); });
    if (!newPath) {
        return std::nullopt;
    }
    if (*newPath != path) {
        std::set<core::ItemPath> remapped;
        for (const auto& p : pending_) {
            if (startsWith(p, path)) {
                core::ItemPath moved = *newPath;
                moved.insert(moved.end(), p.begin() + static_cast<std::ptrdiff_t>(path.size()),
                             p.end());
                remapped.insert(std::move(moved));
            } else {
                remapped.insert(p);
            }
        }
        pending_ = std::move(remapped);
    }
    dirty_ = true;
    // The new files first; the old ones only once the new ones are safely on disk.
    if (save(Sync::AlreadyDone) && *newPath != path) {
        unwatch(path, isFolder);
        const auto removed = storage::removeItemFiles(root_, path, isFolder);
        reportRemoveResult(removed.ok, removed.error, removed.skipped);
        rearmWatcher();
    }
    if (*newPath != path) {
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
    auto copy = withReservedSlugs(parent, [&] { return core::duplicateRequest(model_, path); });
    if (!copy) {
        return std::nullopt;
    }
    pending_.insert(*copy);
    afterStructuralChange();
    return copy;
}

std::optional<core::ItemPath> CollectionSession::restoreRequest(const core::ItemPath& path,
                                                                const core::RequestItem& item) {
    if (path.empty()) {
        return std::nullopt;
    }
    syncWithDisk();
    if (gone_) {
        emit problem(QString("Collection folder %1 is no longer available")
                         .arg(QDir::toNativeSeparators(dir_)));
        return std::nullopt;
    }
    const core::ItemPath folder(path.begin(), path.end() - 1);
    // A missing parent folder is recreated, unless a folder of that slug exists on disk but
    // cannot be read: its files are never overwritten.
    core::ItemPath parent;
    for (const auto& slug : folder) {
        core::ItemPath next = parent;
        next.push_back(slug);
        if (core::findFolder(model_, next) == nullptr &&
            std::ranges::any_of(reservedSlugs(parent), [&](const std::string& reserved) {
                return sameIgnoringAsciiCase(reserved, slug);
            })) {
            emit problem(QString::fromStdString(item.name) + " could not be put back: " +
                         QString::fromStdString(slug) + " could not be read on disk");
            return std::nullopt;
        }
        parent = std::move(next);
    }
    core::RequestItem restored = item;
    restored.slug = path.back();
    core::ItemPath finalPath = path;
    const core::Folder* existing = core::findFolder(model_, folder);
    const auto taken = [&](const std::string& slug) {
        const auto same = [&](const auto& other) {
            return sameIgnoringAsciiCase(other.slug, slug);
        };
        return std::ranges::any_of(existing->folders, same) ||
               std::ranges::any_of(existing->requests, same) ||
               std::ranges::any_of(reservedSlugs(folder), [&](const std::string& reserved) {
                   return sameIgnoringAsciiCase(reserved, slug);
               });
    };
    if (existing != nullptr && taken(restored.slug)) {
        restored.slug = withReservedSlugs(
            folder, [&] { return core::uniqueSlug(*core::findFolder(model_, folder), item.name); });
        finalPath.back() = restored.slug;
    }
    reinsert(model_, onDisk_, finalPath, restored);
    pending_.insert(finalPath);
    dirty_ = true;
    save(Sync::AlreadyDone);
    if (finalPath != path) {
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
        reportRemoveResult(removed.ok, removed.error, removed.skipped);
        save(Sync::AlreadyDone);
    }
    emit itemRemoved(path);
    emit structureChanged();
    return true;
}

bool CollectionSession::flush() {
    if (gone_) {
        emit problem(QString("Collection folder %1 is no longer available")
                         .arg(QDir::toNativeSeparators(dir_)));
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
        emit problem("Kept files not made by Millenium Requester: " + names.join(", "));
    }
}

void CollectionSession::syncWithDisk() {
    if (gone_) {
        return;
    }
    reloadTimer_.stop();
    reload();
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
    const auto result = storage::saveCollection(root_, model_);
    saving_ = false;
    if (!result.ok) {
        if (!fs::exists(root_ / "collection.yaml")) {
            markGone();
            return false;
        }
        emit problem(QString::fromStdString(result.error));
        // Part of it may have been written: know what is on disk now.
        if (auto loaded = storage::loadCollection(root_); loaded.collection) {
            onDisk_ = std::move(*loaded.collection);
        }
        rearmWatcher();
        return false;
    }
    onDisk_ = model_;
    pending_.clear();
    dirty_ = false;
    rearmWatcher();
    emit saved();
    return true;
}

void CollectionSession::autosave() {
    if (dirty_) {
        save();
    }
}

void CollectionSession::scheduleReload() {
    if (gone_ || saving_) {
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
    if (const auto files = watcher_.files(); !files.isEmpty()) {
        watcher_.removePaths(files);
    }
    if (const auto dirs = watcher_.directories(); !dirs.isEmpty()) {
        watcher_.removePaths(dirs);
    }
    emit problem(
        QString("Collection folder %1 is no longer available").arg(QDir::toNativeSeparators(dir_)));
}

void CollectionSession::reload() {
    if (gone_) {
        return;
    }
    if (!fs::exists(root_ / "collection.yaml")) {
        markGone();
        return;
    }
    // Fresh watches before reading, so a change made while we read is not missed.
    rearmWatcher();
    auto loaded = storage::loadCollection(root_);
    if (!loaded.collection) {
        const auto error = QString::fromStdString(loaded.error);
        if (error != lastLoadError_) {
            lastLoadError_ = error;
            emit problem(error);
        }
        return;
    }
    lastLoadError_.clear();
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
    if (sameCollection(disk, onDisk_)) {
        // Our own write, or nothing that matters.
    } else if (sameCollection(disk, model_)) {
        onDisk_ = disk;
        pending_.clear();
        dirty_ = false;
        autosaveTimer_.stop();
    } else {
        merge(disk);
    }
    rearmWatcher();
    for (const auto& w : newWarnings) {
        emit problem(w);
    }
}

void CollectionSession::merge(const core::Collection& disk) {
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
            reinsert(merged, model_, *it, mine);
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

    const bool structureDiffers = !sameCollection(merged, model_);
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
    fs::path target = root_;
    for (const auto& slug : path) {
        target /= fromUtf8(slug);
    }
    QStringList drop;
    if (isFolder) {
        const QString prefix = toQString(target);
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
            if (const QString q = toQString(f); files.contains(q)) {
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
        const QString q = toQString(p);
        if (QFileInfo::exists(q)) {
            files << q;
        }
    };
    const auto walk = [&](const auto& self, const core::Folder& folder,
                          const fs::path& dir) -> void {
        dirs << toQString(dir);
        addFile(dir / (folder.slug.empty() ? "collection.yaml" : "folder.yaml"));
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
    // Files are re-added every time: an editor that saves by renaming leaves the old watch on a
    // deleted inode. Directories are only added when missing.
    if (const auto old = watcher_.files(); !old.isEmpty()) {
        watcher_.removePaths(old);
    }
    QStringList failed;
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
    if (!newDirs.isEmpty()) {
        failed += watcher_.addPaths(newDirs);
    }
    // A path that vanished meanwhile is not a watch limit; one that still exists is.
    const bool limitHit =
        std::ranges::any_of(failed, [](const QString& p) { return QFileInfo::exists(p); });
    if (limitHit && !watchLimitReported_) {
        watchLimitReported_ = true;
        emit problem("Too many files to watch; changes made outside the app may be missed");
    }
}

} // namespace mr::ui
