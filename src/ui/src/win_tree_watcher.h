/// @file
/// Internal, Windows only: watches a whole directory tree through one handle on its root.
#pragma once

#include <QObject>
#include <QString>
#include <atomic>
#include <filesystem>
#include <thread>

namespace mr::ui::detail {

/// Watches every file and directory below one root with a single recursive
/// `ReadDirectoryChangesW` on the root, so no directory below it is held open: other programs
/// (Explorer, git) can rename or delete the collection's folders while it is open, which
/// `QFileSystemWatcher` (one change-notification handle per directory) prevents on Windows.
///
/// A worker thread waits for changes; each is delivered on the watcher's own thread (queued),
/// so `blockSignals` drops reports as it does for `QFileSystemWatcher`. Reports, as absolute paths
/// with `/` separators:
/// - an entry added, removed or renamed: `changed(<its directory>, true)`;
/// - a file written: `changed(<the file>, false)` (writes to directories are not reported).
///
/// When the system drops changes (its buffer overflowed) or the root can no longer be watched
/// (it was removed or renamed), `overflowed` is emitted: anything may have changed.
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
    /// still running). False when @p root cannot be opened.
    bool watch(const std::filesystem::path& root);
    /// Stops watching (waits for the worker thread) and closes the handle on the root.
    void stop();
    /// True while a tree is watched.
    [[nodiscard]] bool watching() const { return worker_.joinable(); }
    /// The root watched (empty when none).
    [[nodiscard]] const std::filesystem::path& root() const { return root_; }

  signals:
    /// Something changed at @p path: a directory's entries (when @p directory) or a file's bytes.
    void changed(QString path, bool directory);
    /// Changes were lost or the root went away: look at everything again.
    void overflowed();

  private:
    void run();

    std::filesystem::path root_;
    /// The handle on the root (a `HANDLE`, opened for overlapped reads).
    void* dir_ = nullptr;
    /// Set (a `HANDLE` to a manual-reset event) to make the worker stop.
    void* stopEvent_ = nullptr;
    /// Set by the worker when it ended on its own (the root went away).
    std::atomic<bool> ended_{false};
    std::thread worker_;
};

} // namespace mr::ui::detail
