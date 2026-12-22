/// @file
/// The request history of the app: kept in memory, written by a background thread.
#pragma once

#include "mr/core/history.h"
#include "mr/storage/app_data.h"

#include <QMutex>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <atomic>
#include <filesystem>
#include <memory>
#include <vector>

namespace mr::ui {

/// Holds the history (oldest first) and appends every new entry to `<dataDir>/history/` on a
/// single background thread, so writes never block the UI and stay in order. The file is read on
/// that same thread (`requestLoad`) and handed over with the `loaded` signal; nothing here waits
/// for the disk. When the writer trims the file the store reloads it, so the entries shown match
/// the file. Used on the UI thread only. Two app instances share the file best-effort: a trim
/// can lose the other's concurrent append.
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

    /// Records `entry` (credentials removed, response body cut to the limit) and queues it for
    /// writing. Emits `entryAdded`.
    void add(core::HistoryEntry entry);

    /// Starts reading the file on the writer thread (after the writes already queued), unless
    /// that already happened or is under way. `loaded` follows on the UI thread.
    void requestLoad();

    /// True once the file has been read (or `clear` was called).
    [[nodiscard]] bool isLoaded() const { return loaded_; }

    /// The entries, oldest first; empty until `isLoaded`. Valid until the next `add`, `clear` or
    /// `loaded`.
    [[nodiscard]] const std::vector<core::HistoryEntry>& entries() const { return entries_; }

    /// Forgets every entry and empties the file (on the writer thread, after earlier writes).
    /// Emits `cleared`.
    void clear();

    /// Waits until everything queued is on disk (blocks; for shutdown and tests).
    void flush();

    /// The history file.
    [[nodiscard]] std::filesystem::path file() const;

  signals:
    /// `add` recorded an entry (already at the end of `entries()` if they were loaded).
    void entryAdded();
    /// The entries were read (or re-read after the file was trimmed); `entries()` is current.
    void loaded();
    /// `clear` was called.
    void cleared();
    /// A write failed or the file had unreadable lines; a one-line message for the status bar.
    void problem(QString message);

  private:
    /// Emitted by the writer thread; forwarded to `problem` on the UI thread.
    Q_SIGNAL void writeFailed(QString message);
    /// Emitted by the writer thread when the file was trimmed.
    Q_SIGNAL void fileTrimmed();
    /// Emitted by the writer thread when a read finished (result in `result_`).
    Q_SIGNAL void readFinished();

    void startLoad();
    void takeResult();

    std::filesystem::path dataDir_;
    storage::HistoryLimits limits_;
    std::vector<core::HistoryEntry> entries_;
    bool loaded_ = false;
    bool loading_ = false;
    /// The last write failed and was reported; cleared by the next write that succeeds, so a
    /// disk that stays full is reported once, not at every request. Touched by the writer thread.
    std::atomic<bool> writeFailing_{false};
    /// The unreadable-lines message was shown already.
    bool reported_ = false;
    /// The file was trimmed while a read was under way: read once more.
    bool reloadAgain_ = false;
    /// Entries added while a read is under way: the read does not see them.
    std::vector<core::HistoryEntry> pending_;
    /// Bumped by `clear`: a read that started before it is dropped.
    int generation_ = 0;
    QThreadPool pool_;

    /// What the writer thread hands to the UI thread after a read.
    struct Handover {
        QMutex mutex;
        std::vector<core::HistoryEntry> result;
        QString error;
        int generation = 0;
    };
    std::shared_ptr<Handover> handover_ = std::make_shared<Handover>();
};

} // namespace mr::ui
