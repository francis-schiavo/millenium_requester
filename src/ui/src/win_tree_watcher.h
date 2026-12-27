/// @file
/// Internal, Windows only: watches a whole directory tree through one handle on its root.
#pragma once

#include "tree_watch_reports.h"

#include <QObject>
#include <QString>
#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>

namespace mr::ui::detail {

/// Watches every file and directory below one root with a single recursive
/// `ReadDirectoryChangesW` on the root, so no directory below it is held open: other programs
/// (Explorer, git) can rename or delete the collection's folders while it is open, which
/// `QFileSystemWatcher` (one change-notification handle per directory) prevents on Windows.
///
/// `watch` issues the first read of changes itself (so nothing made after it returns is missed,
/// and a file system that refuses the watch makes it return false: the caller falls back); a
/// worker thread then waits for changes and emits the signals there: connect them with a queued
/// connection (and do not use `blockSignals`, which is not safe against that thread). Reports are
/// those of `treeReports`, as absolute paths with `/` separators (nothing for `.git` and below,
/// skipped on the worker thread):
/// - an entry added, removed or renamed: `changed(<its directory>, true)` and
///   `changed(<the entry>, false)`;
/// - a file written: `changed(<the file>, false)` (writes to directories are not reported).
///
/// When the system drops changes (its buffer overflowed) or the root can no longer be watched
/// (it went away, or the wait failed), `overflowed` is emitted: anything may have changed. A root
/// whose first read was refused, or whose watch ended before it ever delivered a change, is tried
/// again at the next `watch`; refused twice in a row, it is not watched again by this watcher
/// (`watch` returns false; `TreeWatchRetries`). A root whose watch delivered changes and ended
/// later is tried again at every `watch`.
///
/// Known limits: the handle follows a renamed root, so renaming the collection folder itself is
/// not reported (the session notices at its next look at the disk). Names come as the system
/// reports them; in rare cases that is an 8.3 short name, which matches no watched path and is
/// dropped. A folder of the collection named `.git` (with a `folder.yaml`) is taken for git's and
/// not reported.
class TreeWatcher : public QObject {
    Q_OBJECT
  public:
    /// A watcher that watches nothing yet.
    explicit TreeWatcher(QObject* parent = nullptr);
    /// Stops watching.
    ~TreeWatcher() override;

    TreeWatcher(const TreeWatcher&) = delete;
    TreeWatcher& operator=(const TreeWatcher&) = delete;
    TreeWatcher(TreeWatcher&&) = delete;
    TreeWatcher& operator=(TreeWatcher&&) = delete;

    /// Watches the tree below @p root (stopping any earlier watch, unless it is of @p root and
    /// still running). False when @p root cannot be opened or watched (see the class comment).
    bool watch(const std::filesystem::path& root);
    /// Stops watching (waits for the worker thread) and closes the handle on the root.
    void stop();
    /// True while a tree is watched.
    [[nodiscard]] bool watching() const { return worker_.joinable(); }
    /// The root watched (empty when none).
    [[nodiscard]] const std::filesystem::path& root() const { return root_; }

  signals:
    /// Something changed at @p path: a directory's entries (when @p directory) or a file's bytes.
    /// Emitted on the worker thread.
    void changed(QString path, bool directory);
    /// Changes were lost or the root went away: look at everything again. Emitted on the worker
    /// thread.
    void overflowed();

  private:
    /// The buffer and the overlapped read (Windows types, defined in the source file).
    struct Io;

    void run();
    /// Closes every handle (the worker has ended).
    void release();

    std::filesystem::path root_;
    /// The handle on the root (a `HANDLE`, opened for overlapped reads).
    void* dir_ = nullptr;
    /// Set (a `HANDLE` to a manual-reset event) to make the worker stop.
    void* stopEvent_ = nullptr;
    /// The read in flight; set by `watch`, used by the worker.
    std::unique_ptr<Io> io_;
    /// Set by the worker when it ended on its own (the root went away).
    std::atomic<bool> ended_{false};
    /// Set once the worker delivered a batch of changes.
    std::atomic<bool> delivered_{false};
    /// The refusals of the root's tree watch: whether `watch` tries it again.
    TreeWatchRetries retries_;
    std::thread worker_;
};

} // namespace mr::ui::detail
