/// @file
/// Internal: what one change reported by a recursive directory watch (Windows
/// `ReadDirectoryChangesW`, see `win_tree_watcher.h`) means as watcher reports. Platform-free, so
/// it is tested everywhere.
#pragma once

#include <QDir>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace mr::ui::detail {

/// The kind of one change (the `FILE_ACTION_*` values).
enum class TreeChange : std::uint8_t { Added, Removed, Modified, RenamedOld, RenamedNew };

/// One report, as `QFileSystemWatcher` would give it: `path` (absolute, `/` separators) is a
/// directory whose entries changed (`directory`) or a file whose bytes changed.
struct TreeReport {
    /// The path reported.
    QString path;
    /// True for a directory's entries, false for a file.
    bool directory = false;

    /// Member-wise comparison.
    bool operator==(const TreeReport&) const = default;
};

/// True when @p relative (`\` or `/` separators) is a `.git` entry or lies below one, at any
/// depth (a submodule's `.git` too), ASCII case-insensitively as Windows names match: git's own
/// files, never the collection's (`.gitignore` and `a.git.yaml` are not).
inline bool isGitPath(const QString& relative) {
    QString rel = relative;
    rel.replace('\\', '/');
    const QStringList parts = rel.split('/');
    return std::ranges::any_of(parts, [](const QString& part) {
        return part.compare(QLatin1String(".git"), Qt::CaseInsensitive) == 0;
    });
}

/// The reports for a change of kind @p change of the entry @p relative (as the system names it,
/// `\` or `/` separators) below @p root; @p isDirectory says whether the entry is a directory now
/// (only looked at for `Modified`). Nothing for a `.git` entry or anything below one
/// (`isGitPath`): a collection that is a git repository would otherwise send every change git
/// makes. A write to a file reports the file; a write to a directory
/// nothing. An entry added, removed or renamed reports its directory, and the entry itself as a
/// file: a file replaced by a rename (as editors save) is reported for itself too, even when its
/// directory's reports are not wanted.
inline std::vector<TreeReport> treeReports(const QString& root, const QString& relative,
                                           TreeChange change, bool isDirectory) {
    if (isGitPath(relative)) {
        return {};
    }
    QString rel = relative;
    rel.replace('\\', '/');
    const QString full = QDir::cleanPath(root + '/' + rel);
    if (change == TreeChange::Modified) {
        if (isDirectory) {
            return {};
        }
        return {TreeReport{.path = full, .directory = false}};
    }
    const qsizetype slash = full.lastIndexOf('/');
    const QString parent = slash <= 0 ? full.left(slash + 1) : full.left(slash);
    return {TreeReport{.path = parent, .directory = true},
            TreeReport{.path = full, .directory = false}};
}

/// When `TreeWatcher` tries the recursive watch of its root again (platform-free, so it is tested
/// everywhere). A watch is refused when its first read is refused, or when it ends before it
/// delivered any change (a file system that takes the read but never completes one: retrying it
/// at every rearm would reload in a loop). A root refused once (a share blip) is tried again at
/// the next rearm; refused `kMaxRefusals` times in a row, it is watched per folder until the
/// collection is reopened (a new session, a new watcher). A watch that delivered changes proves
/// the root can be watched: its refusals are forgotten, so a root that only lost its watch later
/// (it went away, the wait failed) is tried again at every rearm.
class TreeWatchRetries {
  public:
    /// Refusals in a row after which the root is not tried again.
    static constexpr int kMaxRefusals = 2;

    /// Whether a tree watch of @p root may be tried now.
    [[nodiscard]] bool mayTry(const std::filesystem::path& root) const {
        return root != root_ || refusals_ < kMaxRefusals;
    }
    /// A watch of @p root was refused (see the class comment). True when this refusal gives up
    /// on @p root for good (say so once, then).
    bool refused(const std::filesystem::path& root) {
        if (root != root_) {
            root_ = root;
            refusals_ = 0;
        }
        ++refusals_;
        return refusals_ == kMaxRefusals;
    }
    /// A watch of @p root delivered changes: its earlier refusals are forgotten.
    void delivered(const std::filesystem::path& root) {
        if (root == root_) {
            refusals_ = 0;
        }
    }

  private:
    std::filesystem::path root_;
    int refusals_ = 0;
};

} // namespace mr::ui::detail
