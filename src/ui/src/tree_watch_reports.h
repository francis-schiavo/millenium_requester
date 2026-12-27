/// @file
/// Internal: what one change reported by a recursive directory watch (Windows
/// `ReadDirectoryChangesW`, see `win_tree_watcher.h`) means as watcher reports. Platform-free, so
/// it is tested everywhere.
#pragma once

#include <QDir>
#include <QString>
#include <cstdint>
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

/// The reports for a change of kind @p change of the entry @p relative (as the system names it,
/// `\` or `/` separators) below @p root; @p isDirectory says whether the entry is a directory now
/// (only looked at for `Modified`). A write to a file reports the file; a write to a directory
/// nothing. An entry added, removed or renamed reports its directory, and the entry itself as a
/// file: a file replaced by a rename (as editors save) is reported for itself too, even when its
/// directory's reports are not wanted.
inline std::vector<TreeReport> treeReports(const QString& root, const QString& relative,
                                           TreeChange change, bool isDirectory) {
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

} // namespace mr::ui::detail
