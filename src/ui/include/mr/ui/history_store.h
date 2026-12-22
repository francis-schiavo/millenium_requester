/// @file
/// The request history of the app: kept in memory, written by a background thread.
#pragma once

#include "mr/core/history.h"
#include "mr/storage/app_data.h"

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <filesystem>
#include <vector>

namespace mr::ui {

/// Holds the history (oldest first) and appends every new entry to `<dataDir>/history/` on a
/// single background thread, so writes never block the UI and stay in order. The file is read
/// once, the first time the entries are asked for. Used on the UI thread only.
class HistoryStore : public QObject {
    Q_OBJECT
  public:
    /// The history lives under `dataDir` (`AppPaths::dataDir`); nothing is read or created yet.
    explicit HistoryStore(std::filesystem::path dataDir, storage::HistoryLimits limits = {},
                          QObject* parent = nullptr);

    /// Waits for the writes still queued.
    ~HistoryStore() override;

    HistoryStore(const HistoryStore&) = delete;
    HistoryStore& operator=(const HistoryStore&) = delete;
    HistoryStore(HistoryStore&&) = delete;
    HistoryStore& operator=(HistoryStore&&) = delete;

    /// Records `entry` (its response body cut to the limit) and queues it for writing. Emits
    /// `entryAdded`.
    void add(core::HistoryEntry entry);

    /// The entries, oldest first, within the limits. The first call reads the file (after the
    /// writes already queued); a file with unreadable lines is reported once through `problem`.
    /// Valid until the next `add` or `clear`.
    [[nodiscard]] const std::vector<core::HistoryEntry>& entries();

    /// Forgets every entry and empties the file (on the writer thread, after earlier writes).
    /// Emits `cleared`.
    void clear();

    /// Waits until everything queued is on disk.
    void flush();

    /// The history file.
    [[nodiscard]] std::filesystem::path file() const;

  signals:
    /// `add` recorded an entry (already at the end of `entries()` if they were loaded).
    void entryAdded();
    /// `clear` was called.
    void cleared();
    /// A write failed or the file had unreadable lines; a one-line message for the status bar.
    void problem(QString message);

  private:
    /// Emitted by the writer thread; forwarded to `problem` on the UI thread.
    Q_SIGNAL void writeFailed(QString message);

    std::filesystem::path dataDir_;
    storage::HistoryLimits limits_;
    std::vector<core::HistoryEntry> entries_;
    bool loaded_ = false;
    QThreadPool pool_;
};

} // namespace mr::ui
