#include "mr/ui/history_store.h"

#include <cstddef>
#include <string>
#include <utility>

namespace mr::ui {

HistoryStore::HistoryStore(std::filesystem::path dataDir, storage::HistoryLimits limits,
                           QObject* parent)
    : QObject(parent), dataDir_(std::move(dataDir)), limits_(limits) {
    connect(this, &HistoryStore::writeFailed, this, &HistoryStore::problem, Qt::QueuedConnection);
    pool_.setMaxThreadCount(1); // one writer: entries reach the file in the order they were added
}

HistoryStore::~HistoryStore() { pool_.waitForDone(); }

std::filesystem::path HistoryStore::file() const { return storage::historyFile(dataDir_); }

void HistoryStore::flush() { pool_.waitForDone(); }

void HistoryStore::add(core::HistoryEntry entry) {
    storage::limitHistoryBody(entry, limits_);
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
        if (!storage::appendHistory(dataDir, e, limits, error)) {
            // The store outlives its pool (the destructor waits), so `this` is valid here.
            emit writeFailed(QString::fromStdString(error)); // queued: emitted off-thread
        }
    });
    emit entryAdded();
}

const std::vector<core::HistoryEntry>& HistoryStore::entries() {
    if (!loaded_) {
        pool_.waitForDone(); // what was added before the first look is on disk before it is read
        std::string error;
        entries_ = storage::loadHistory(dataDir_, error);
        loaded_ = true;
        if (!error.empty()) {
            emit problem(QString::fromStdString(error));
        }
    }
    return entries_;
}

void HistoryStore::clear() {
    entries_.clear();
    loaded_ = true; // empty now, whatever the file held
    pool_.start([this, dataDir = dataDir_] {
        std::string error;
        if (!storage::clearHistory(dataDir, error)) {
            emit writeFailed(QString::fromStdString(error)); // queued: emitted off-thread
        }
    });
    emit cleared();
}

} // namespace mr::ui
