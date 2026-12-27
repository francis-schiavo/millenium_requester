#include "mr/ui/history_store.h"

#include "mr/core/history.h"
#include "mr/storage/app_data.h"

#include <QMutexLocker>
#include <QObject>
#include <QString>
#include <cstddef>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

HistoryStore::HistoryStore(std::filesystem::path dataDir, storage::HistoryLimits limits,
                           QObject* parent)
    : QObject(parent), dataDir_(std::move(dataDir)), limits_(limits) {
    connect(this, &HistoryStore::writeFailed, this, &HistoryStore::problem, Qt::QueuedConnection);
    connect(
        this, &HistoryStore::fileTrimmed, this,
        [this] {
            if (loaded_ ||
                loading_) { // nobody has asked to see the history yet: nothing to refresh
                startLoad();
            }
        },
        Qt::QueuedConnection);
    connect(this, &HistoryStore::readFinished, this, &HistoryStore::takeResult,
            Qt::QueuedConnection);
    pool_.setMaxThreadCount(1); // one writer: entries reach the file in the order they were added
}

HistoryStore::~HistoryStore() { pool_.waitForDone(); }

std::filesystem::path HistoryStore::file() const { return storage::historyFile(dataDir_); }

void HistoryStore::flush() { pool_.waitForDone(); }

void HistoryStore::add(core::HistoryEntry entry) {
    storage::redactHistoryEntry(entry);
    storage::limitHistoryBody(entry, limits_);
    if (loading_) {
        pending_.push_back(entry);
    }
    if (loaded_) {
        entries_.push_back(entry);
        if (entries_.size() > limits_.maxEntries) {
            entries_.erase(entries_.begin(),
                           entries_.begin() +
                               static_cast<std::ptrdiff_t>(entries_.size() - limits_.maxEntries));
        }
    }
    pool_.start([this, dataDir = dataDir_, limits = limits_, e = std::move(entry)] {
        std::string error;
        bool trimmed = false;
        if (!storage::appendHistory(dataDir, e, limits, error, &trimmed)) {
            // The store outlives its pool (the destructor waits), so `this` is valid here.
            if (!writeFailing_.exchange(true)) {
                emit writeFailed(QString::fromStdString(error)); // queued: emitted off-thread
            }
        } else {
            writeFailing_ = false;
            if (trimmed) {
                emit fileTrimmed(); // the file lost its oldest entries: read it again
            }
        }
    });
    emit entryAdded();
}

void HistoryStore::requestLoad() {
    if (!loaded_ && !loading_) {
        startLoad();
    }
}

void HistoryStore::startLoad() {
    if (loading_) {
        reloadAgain_ = true; // the read under way may predate this trim
        return;
    }
    loading_ = true;
    pending_.clear();
    pool_.start([this, handover = handover_, dataDir = dataDir_, generation = generation_] {
        std::string error;
        std::vector<core::HistoryEntry> read = storage::loadHistory(dataDir, error);
        {
            const QMutexLocker lock(&handover->mutex);
            handover->result = std::move(read);
            handover->error = QString::fromStdString(error);
            handover->generation = generation;
        }
        emit readFinished();
    });
}

void HistoryStore::takeResult() {
    std::vector<core::HistoryEntry> read;
    QString error;
    int generation = 0;
    {
        const QMutexLocker lock(&handover_->mutex);
        read = std::move(handover_->result);
        error = handover_->error;
        generation = handover_->generation;
    }
    loading_ = false;
    const bool again = std::exchange(reloadAgain_, false);
    if (generation != generation_) {
        return; // cleared meanwhile: what was read is gone
    }
    entries_ = std::move(read);
    entries_.insert(entries_.end(), pending_.begin(), pending_.end());
    pending_.clear();
    if (entries_.size() > limits_.maxEntries) {
        entries_.erase(entries_.begin(),
                       entries_.begin() +
                           static_cast<std::ptrdiff_t>(entries_.size() - limits_.maxEntries));
    }
    loaded_ = true;
    if (!error.isEmpty() && !reported_) {
        reported_ = true; // unreadable lines stay in the file: say so once, not on every re-read
        emit problem(error);
    }
    emit loaded();
    if (again) {
        startLoad();
    }
}

void HistoryStore::clear() {
    ++generation_;
    entries_.clear();
    pending_.clear();
    loaded_ = true; // empty now, whatever the file held
    pool_.start([this, dataDir = dataDir_] {
        std::string error;
        if (!storage::clearHistory(dataDir, error)) {
            emit writeFailed(QString::fromStdString(error));
        }
    });
    emit cleared();
}

} // namespace mr::ui
