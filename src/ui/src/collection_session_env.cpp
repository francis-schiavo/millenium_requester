#include "collection_session_util.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/ui/collection_session.h"

#include <QFileInfo>
#include <QString>
#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <mr/storage/store.h>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace mr::ui {

using namespace detail;

namespace {

constexpr std::string_view kYaml = ".yaml";

std::string lowerAscii(std::string s) {
    for (auto& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

/// A secret has no stored value.
void normalize(std::vector<core::Variable>& variables) {
    for (auto& v : variables) {
        if (v.secret) {
            v.value.clear();
        }
    }
}

} // namespace

CollectionSession::EnvSnapshot CollectionSession::snapshotEnvironments() const {
    return {.variables = model_.variables,
            .environments = model_.environments,
            .local = local_,
            .active = active_};
}

void CollectionSession::restoreEnvironments(const EnvSnapshot& snapshot) {
    model_.variables = snapshot.variables;
    model_.environments = snapshot.environments;
    local_ = snapshot.local;
    active_ = snapshot.active;
}

void CollectionSession::sortEnvironments() {
    std::ranges::sort(model_.environments,
                      [](const core::Environment& a, const core::Environment& b) {
                          const auto la = lowerAscii(a.name);
                          const auto lb = lowerAscii(b.name);
                          return la != lb ? la < lb : a.slug < b.slug;
                      });
}

bool CollectionSession::environmentsWritable() {
    syncWithDisk(); // never write over a change the watcher has not reported yet
    return !gone_;
}

bool CollectionSession::commitEnvironments(const EnvSnapshot& before,
                                           const std::function<void()>& undoDisk) {
    const bool wasDirty = dirty_;
    dirty_ = true;
    if (save(Sync::AlreadyDone)) {
        emit environmentsChanged();
        return true;
    }
    // Nothing unsaved may stay in the model: it would be used for sending. `save` reported why.
    restoreEnvironments(before);
    dirty_ = wasDirty;
    if (undoDisk) {
        undoDisk();
    }
    emit environmentsChanged();
    return false;
}

std::string CollectionSession::freshEnvironmentSlug(const std::string& name,
                                                    const core::Environment* except) const {
    auto taken = storage::environmentNamesInUse(root_);
    for (const auto& env : model_.environments) {
        taken.push_back(lowerAscii(env.slug));
    }
    if (except != nullptr) {
        const std::string exceptLower = lowerAscii(except->slug);
        std::erase_if(taken, [&](const std::string& n) { return n == exceptLower; });
    }
    std::string base = core::slugify(name);
    if (base.empty()) {
        base = "environment";
    }
    std::string slug = base;
    for (int n = 2; std::ranges::find(taken, lowerAscii(slug)) != taken.end(); ++n) {
        slug = base + "-" + std::to_string(n);
    }
    return slug;
}

bool CollectionSession::setActiveEnvironment(std::optional<std::string> slug) {
    if (slug) {
        const auto known = std::ranges::any_of(
            model_.environments, [&](const core::Environment& e) { return e.slug == *slug; });
        if (!known) {
            return false;
        }
    }
    if (slug != active_) {
        active_ = std::move(slug);
        emit environmentsChanged();
    }
    return true;
}

bool CollectionSession::setCurrentValue(const std::optional<std::string>& envSlug,
                                        const std::string& name, std::optional<std::string> value) {
    if (name.empty() || !environmentsWritable()) {
        return false;
    }
    if (envSlug && std::ranges::none_of(model_.environments, [&](const core::Environment& e) {
            return e.slug == *envSlug;
        })) {
        return false;
    }
    const auto before = local_;
    if (value) {
        (envSlug ? local_.environments[*envSlug] : local_.collection)[name] = std::move(*value);
    } else if (envSlug) {
        if (const auto it = local_.environments.find(*envSlug); it != local_.environments.end()) {
            it->second.erase(name); // the entry stays, so saving rewrites the file
        }
    } else {
        local_.collection.erase(name);
    }
    if (local_ == before) {
        return true;
    }
    return saveLocalChange(before);
}

bool CollectionSession::saveLocalChange(const core::LocalState& before) {
    saving_ = true;
    const auto result = storage::saveLocal(root_, local_);
    saving_ = false;
    if (!result.ok) {
        // Some files may have been written: take the state from disk, as the next reload would.
        local_ = before;
        if (auto loaded = storage::loadCollection(root_); loaded.collection) {
            local_ = std::move(loaded.local);
        }
        emit problem(QString::fromStdString(result.error));
        emit environmentsChanged();
        return false;
    }
    if (!result.warning.empty() && !gitignoreReported_) {
        gitignoreReported_ = true;
        emit problem(QString::fromStdString(result.warning));
    }
    emit environmentsChanged();
    return true;
}

bool CollectionSession::updateFolderVariables(const core::ItemPath& path,
                                              std::vector<core::Variable> variables) {
    if (path.empty() || core::findFolder(model_, path) == nullptr) {
        return false;
    }
    syncWithDisk();
    core::Folder* folder = core::findFolder(model_, path);
    if (folder == nullptr) {
        return false;
    }
    normalize(variables);
    if (folder->variables == variables) {
        return true;
    }
    const std::vector<core::Variable> old = folder->variables;
    const bool wasDirty = dirty_;
    folder->variables = std::move(variables);
    if (afterStructuralChange()) {
        emit environmentsChanged();
        return true;
    }
    if (core::Folder* again = core::findFolder(model_, path); again != nullptr) {
        again->variables = old;
    }
    dirty_ = wasDirty;
    emit structureChanged();
    return false;
}

bool CollectionSession::setFolderCurrentValue(const core::ItemPath& path, const std::string& name,
                                              const std::optional<std::string>& value) {
    if (path.empty() || name.empty() || !environmentsWritable() ||
        core::findFolder(model_, path) == nullptr) {
        return false;
    }
    const auto before = local_;
    const std::string key = core::folderKey(path);
    if (value) {
        local_.folders[key][name] = *value;
    } else if (const auto it = local_.folders.find(key); it != local_.folders.end()) {
        it->second.erase(name); // the entry stays, so saving rewrites the file
    }
    if (local_ == before) {
        return true;
    }
    return saveLocalChange(before);
}

void CollectionSession::rekeyFolderLocals(const core::ItemPath& from, const core::ItemPath& to) {
    const std::string oldKey = core::folderKey(from);
    const std::string newKey = core::folderKey(to);
    std::map<std::string, core::LocalValues, std::less<>> moved;
    for (auto it = local_.folders.begin(); it != local_.folders.end();) {
        const std::string& key = it->first;
        if (key == oldKey || key.starts_with(oldKey + "/")) {
            if (!to.empty()) {
                moved.emplace(newKey + key.substr(oldKey.size()), std::move(it->second));
            }
            it = local_.folders.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [key, values] : moved) {
        local_.folders.insert_or_assign(key, std::move(values));
    }
}

bool CollectionSession::applyVariableEdits(const std::optional<std::string>& envSlug,
                                           const std::vector<core::VariableEdit>& edits) {
    const bool any = std::ranges::any_of(edits, [](const core::VariableEdit& e) {
        return e.scope != core::EditScope::Globals && !e.name.empty();
    });
    if (!any || !environmentsWritable()) {
        return !any;
    }
    const bool envKnown =
        envSlug && std::ranges::any_of(model_.environments, [&](const core::Environment& e) {
            return e.slug == *envSlug;
        });
    const auto before = local_;
    for (const core::VariableEdit& edit : edits) {
        if (edit.scope == core::EditScope::Folder && !edit.name.empty()) {
            if (edit.folder.empty() || core::findFolder(model_, edit.folder) == nullptr) {
                emit problem(QString(R"(Not saved: the folder of "%1" changed during the send)")
                                 .arg(QString::fromStdString(edit.name)));
                continue;
            }
            auto& values = local_.folders[core::folderKey(edit.folder)];
            if (edit.value) {
                values[edit.name] = *edit.value;
            } else {
                values.erase(edit.name);
            }
            continue;
        }
        if (edit.name.empty() || edit.scope == core::EditScope::Globals ||
            (edit.scope == core::EditScope::Environment && !envKnown)) {
            continue;
        }
        const bool inEnv = edit.scope == core::EditScope::Environment;
        if (edit.value) {
            (inEnv ? local_.environments[*envSlug] : local_.collection)[edit.name] = *edit.value;
        } else if (!inEnv) {
            local_.collection.erase(edit.name);
        } else if (const auto it = local_.environments.find(*envSlug);
                   it != local_.environments.end()) {
            it->second.erase(edit.name); // the entry stays, so saving rewrites the file
        }
    }
    if (local_ == before) {
        return true;
    }
    return saveLocalChange(before);
}

std::optional<std::string> CollectionSession::addEnvironment(const std::string& name) {
    if (name.empty() || !environmentsWritable()) {
        return std::nullopt;
    }
    const auto before = snapshotEnvironments();
    std::string slug = freshEnvironmentSlug(name, nullptr);
    model_.environments.push_back({.slug = slug, .name = name, .variables = {}});
    sortEnvironments();
    if (!commitEnvironments(before)) {
        return std::nullopt;
    }
    return slug;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): API fixed by the plan (slug, display name)
bool CollectionSession::renameEnvironment(const std::string& slug, const std::string& name,
                                          bool keepSlug) {
    if (name.empty() || !environmentsWritable()) {
        return false;
    }
    const auto it = std::ranges::find(model_.environments, slug, &core::Environment::slug);
    if (it == model_.environments.end()) {
        return false;
    }
    const auto before = snapshotEnvironments();
    std::string newSlug = slug;
    const std::string base = core::slugify(name);
    if (!keepSlug && !base.empty() && base != lowerAscii(slug)) {
        newSlug = freshEnvironmentSlug(name, &*it);
    }
    const bool moves = newSlug != slug;
    if (moves) {
        for (const auto* suffix : {".yaml", ".local.yaml"}) {
            const QString f = watchPath(root_ / "environments" / fromUtf8(slug + suffix));
            if (watcher_.files().contains(f)) {
                watcher_.removePaths({f});
            }
        }
        const auto renamed = storage::renameEnvironmentOnDisk(root_, slug, newSlug);
        saveCache_.clear();
        if (!renamed.ok) {
            rearmWatcher();
            emit problem(QString::fromStdString(renamed.error));
            return false;
        }
        if (const auto local = local_.environments.find(slug); local != local_.environments.end()) {
            local_.environments[newSlug] = std::move(local->second);
            local_.environments.erase(slug);
        }
        if (active_ == slug) {
            active_ = newSlug;
        }
    }
    auto& env = *std::ranges::find(model_.environments, slug, &core::Environment::slug);
    env.slug = newSlug;
    env.name = name;
    sortEnvironments();
    const bool committed = commitEnvironments(before, [&] {
        if (moves) {
            std::ignore = storage::renameEnvironmentOnDisk(root_, newSlug, slug);
            saveCache_.clear();
            rearmWatcher();
        }
    });
    if (committed && moves) {
        emit environmentRenamed(QString::fromStdString(slug), QString::fromStdString(newSlug));
    }
    return committed;
}

std::optional<std::string> CollectionSession::duplicateEnvironment(const std::string& slug) {
    if (!environmentsWritable()) {
        return std::nullopt;
    }
    const auto it = std::ranges::find(model_.environments, slug, &core::Environment::slug);
    if (it == model_.environments.end()) {
        return std::nullopt;
    }
    const auto before = snapshotEnvironments();
    core::Environment copy = *it;
    copy.name = it->name + " copy";
    copy.slug = freshEnvironmentSlug(copy.name, nullptr);
    std::string newSlug = copy.slug;
    model_.environments.push_back(std::move(copy));
    sortEnvironments();
    if (!commitEnvironments(before)) {
        return std::nullopt;
    }
    return newSlug;
}

bool CollectionSession::removeEnvironment(const std::string& slug) {
    if (!environmentsWritable()) {
        return false;
    }
    if (std::ranges::find(model_.environments, slug, &core::Environment::slug) ==
        model_.environments.end()) {
        return false;
    }
    const auto before = snapshotEnvironments();
    std::erase_if(model_.environments, [&](const core::Environment& e) { return e.slug == slug; });
    local_.environments.erase(slug);
    if (active_ == slug) {
        active_.reset();
    }
    if (!commitEnvironments(before)) {
        return false;
    }
    // The model no longer lists it: now delete the files the app manages, nothing else.
    for (const auto* suffix : {".yaml", ".local.yaml"}) {
        const QString f = watchPath(root_ / "environments" / fromUtf8(slug + suffix));
        if (watcher_.files().contains(f)) {
            watcher_.removePaths({f});
        }
    }
    const auto removed = storage::removeEnvironmentFiles(root_, slug);
    saveCache_.clear();
    reportRemoveResult(removed.ok, removed.error, removed.skipped);
    rearmWatcher();
    if (!removed.ok) {
        // A file that could not be deleted brings its environment back: take in what is on disk
        // (the disk did not change, so only a forced reload undoes the model's removal).
        syncWithDisk(SyncMode::Always);
        if (before.active == slug && std::ranges::any_of(model_.environments, [&](const auto& e) {
                return e.slug == slug;
            })) {
            active_ = slug;
        }
        emit environmentsChanged();
        return false;
    }
    return true;
}

bool CollectionSession::updateEnvironmentVariables(const std::string& slug,
                                                   std::vector<core::Variable> variables) {
    if (!environmentsWritable()) {
        return false;
    }
    const auto it = std::ranges::find(model_.environments, slug, &core::Environment::slug);
    if (it == model_.environments.end()) {
        return false;
    }
    normalize(variables);
    if (it->variables == variables) {
        return true;
    }
    const auto before = snapshotEnvironments();
    it->variables = std::move(variables);
    return commitEnvironments(before);
}

bool CollectionSession::updateCollectionVariables(std::vector<core::Variable> variables) {
    if (!environmentsWritable()) {
        return false;
    }
    normalize(variables);
    if (model_.variables == variables) {
        return true;
    }
    const auto before = snapshotEnvironments();
    model_.variables = std::move(variables);
    return commitEnvironments(before);
}

void CollectionSession::takeInEnvironments(const EnvSnapshot& before,
                                           const core::LocalState& disk) {
    bool changed =
        model_.variables != before.variables || model_.environments != before.environments;
    if (local_ != disk) {
        local_ = disk;
        changed = true;
    }
    if (active_ && std::ranges::none_of(model_.environments, [&](const core::Environment& e) {
            return e.slug == *active_;
        })) {
        const auto old = std::ranges::find(before.environments, *active_, &core::Environment::slug);
        const std::string shown = old != before.environments.end() ? old->name : *active_;
        active_.reset();
        changed = true;
        emit problem(QString("Environment \"%1\" no longer exists; using no environment")
                         .arg(QString::fromStdString(shown)));
    }
    if (changed) {
        emit environmentsChanged();
    }
}

CollectionSession::WatchLists CollectionSession::watchEnvironmentFiles() const {
    WatchLists out;
    const auto envDir = root_ / "environments";
    std::error_code ec;
    if (const auto local = root_ / "collection.local.yaml"; fs::is_regular_file(local, ec)) {
        out.files << watchPath(local);
    }
    if (fs::is_symlink(envDir, ec) || !fs::is_directory(envDir, ec) ||
        fs::exists(envDir / "folder.yaml", ec)) {
        return out; // absent, not ours, or an ordinary folder (already walked)
    }
    out.dirs << watchPath(envDir);
    for (fs::directory_iterator it(envDir, ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        const auto name = it->path().filename().u8string();
        const std::string text(name.begin(), name.end());
        if (text.size() > kYaml.size() && text.ends_with(kYaml) && it->is_regular_file(ec)) {
            out.files << watchPath(it->path());
        }
    }
    return out;
}

} // namespace mr::ui
