// Built on Windows only (src/ui/CMakeLists.txt). The guard keeps the CI's clang-tidy pass, which
// reads every src/*.cpp on Linux, from parsing <windows.h>.
#ifdef _WIN32

#include "win_tree_watcher.h"

#include "tree_watch_reports.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <QDebug>
#include <QDir>
#include <QString>
#include <array>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>

namespace mr::ui::detail {

namespace {

/// Names added, removed or renamed (files and directories), and file writes.
constexpr DWORD kFilter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                          FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE |
                          FILE_NOTIFY_CHANGE_CREATION;

/// The buffer for one batch of changes: 64 KB, the most `ReadDirectoryChangesW` takes for a
/// network share.
constexpr DWORD kBufferBytes = 64 * 1024;

/// Starts the next read of changes into @p buffer; false when the system refuses it.
bool issueRead(HANDLE dir, std::vector<DWORD>& buffer, OVERLAPPED& overlapped) {
    ::ResetEvent(overlapped.hEvent);
    return ::ReadDirectoryChangesW(dir, buffer.data(), kBufferBytes, TRUE, kFilter, nullptr,
                                   &overlapped, nullptr) != FALSE;
}

/// The `TreeChange` of a `FILE_ACTION_*` value.
TreeChange changeOf(DWORD action) {
    switch (action) {
    case FILE_ACTION_ADDED:
        return TreeChange::Added;
    case FILE_ACTION_REMOVED:
        return TreeChange::Removed;
    case FILE_ACTION_RENAMED_OLD_NAME:
        return TreeChange::RenamedOld;
    case FILE_ACTION_RENAMED_NEW_NAME:
        return TreeChange::RenamedNew;
    default:
        return TreeChange::Modified;
    }
}

/// Says, in the log, that @p root is not watched as a tree any more (the caller watches per folder
/// until the collection is reopened); once per root, when `TreeWatchRetries` gives up on it.
void warnRefused(const std::filesystem::path& root) {
    qWarning().noquote() << QString("Cannot watch the folder tree of %1; changes are watched per "
                                    "folder instead")
                                .arg(QDir::toNativeSeparators(
                                    QString::fromStdU16String(root.u16string())));
}

} // namespace

struct TreeWatcher::Io {
    /// One batch of changes; DWORD-aligned, as required.
    std::vector<DWORD> buffer = std::vector<DWORD>(kBufferBytes / sizeof(DWORD));
    OVERLAPPED overlapped{};
};

TreeWatcher::TreeWatcher(QObject* parent) : QObject(parent) {}

TreeWatcher::~TreeWatcher() { stop(); }

bool TreeWatcher::watch(const std::filesystem::path& root) {
    if (watching() && !ended_.load() && root == root_) {
        return true;
    }
    // The watch ending now: one that delivered changes shows the root can be watched; one that
    // ended before it delivered any counts as refused (see `TreeWatchRetries`).
    if (watching()) {
        if (delivered_.load()) {
            retries_.delivered(root_);
        } else if (ended_.load() && retries_.refused(root_)) {
            warnRefused(root_);
        }
    }
    stop();
    if (!retries_.mayTry(root)) {
        return false; // the caller falls back to per-path watches
    }
    HANDLE dir = ::CreateFileW(
        root.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (dir == INVALID_HANDLE_VALUE) {
        return false;
    }
    dir_ = dir;
    stopEvent_ = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    io_ = std::make_unique<Io>();
    io_->overlapped.hEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    // The first read is issued here: changes made from now on are buffered by the system, and a
    // file system that refuses the watch is known before anyone relies on it.
    if (stopEvent_ == nullptr || io_->overlapped.hEvent == nullptr ||
        !issueRead(dir, io_->buffer, io_->overlapped)) {
        release();
        if (retries_.refused(root)) {
            warnRefused(root);
        }
        return false;
    }
    root_ = root;
    ended_.store(false);
    delivered_.store(false);
    worker_ = std::thread([this] { run(); });
    return true;
}

void TreeWatcher::stop() {
    if (worker_.joinable()) {
        ::SetEvent(static_cast<HANDLE>(stopEvent_));
        worker_.join();
    }
    release();
    root_.clear();
}

void TreeWatcher::release() {
    if (io_ != nullptr) {
        if (io_->overlapped.hEvent != nullptr) {
            ::CloseHandle(io_->overlapped.hEvent);
        }
        io_.reset();
    }
    if (dir_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(dir_));
        dir_ = nullptr;
    }
    if (stopEvent_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
    }
}

void TreeWatcher::run() {
    const auto dir = static_cast<HANDLE>(dir_);
    const auto stopEvent = static_cast<HANDLE>(stopEvent_);
    const QString root = QDir::cleanPath(QString::fromStdWString(root_.wstring()));
    std::vector<DWORD>& buffer = io_->buffer;
    OVERLAPPED& overlapped = io_->overlapped;
    // Emitted here, on the worker: the receivers connect queued (the watcher joins this thread
    // before it goes, so nothing is emitted afterwards).
    const auto lost = [this] { emit overflowed(); };
    // A read is in flight on entry (issued by `watch`) and after every turn of the loop.
    for (;;) {
        const std::array<HANDLE, 2> waits{overlapped.hEvent, stopEvent};
        const DWORD woke = ::WaitForMultipleObjects(static_cast<DWORD>(waits.size()), waits.data(),
                                                    FALSE, INFINITE);
        if (woke != WAIT_OBJECT_0) {
            ::CancelIoEx(dir, &overlapped);
            DWORD ignored = 0;
            ::GetOverlappedResult(dir, &overlapped, &ignored, TRUE);
            if (woke != WAIT_OBJECT_0 + 1) {
                ended_.store(true); // the wait itself failed: reports would stop silently
                lost();
            }
            break;
        }
        DWORD bytes = 0;
        if (::GetOverlappedResult(dir, &overlapped, &bytes, FALSE) == FALSE) {
            const DWORD error = ::GetLastError();
            lost();
            if (error != ERROR_NOTIFY_ENUM_DIR) {
                ended_.store(true); // the root went away (or is unreachable)
                break;
            }
            // Too many changes at once: they were dropped, the watch goes on.
        } else if (bytes == 0) {
            lost(); // the buffer overflowed
        } else {
            const auto* base = reinterpret_cast<const std::byte*>(buffer.data());
            for (DWORD offset = 0;;) {
                const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(base + offset);
                const QString name = QString::fromWCharArray(
                    info->FileName, static_cast<qsizetype>(info->FileNameLength / sizeof(WCHAR)));
                const TreeChange change = changeOf(info->Action);
                // git's own files (`.git` and below): never the collection's, not passed on.
                const bool git = isGitPath(name);
                bool isDirectory = false;
                if (!git && change == TreeChange::Modified) {
                    const std::filesystem::path full = root_ / name.toStdWString();
                    const DWORD attributes = ::GetFileAttributesW(full.c_str());
                    isDirectory = attributes != INVALID_FILE_ATTRIBUTES &&
                                  (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                }
                if (!git) {
                    for (const TreeReport& report : treeReports(root, name, change, isDirectory)) {
                        emit changed(report.path, report.directory);
                    }
                }
                if (info->NextEntryOffset == 0) {
                    break;
                }
                offset += info->NextEntryOffset;
            }
            delivered_.store(true);
        }
        if (!issueRead(dir, buffer, overlapped)) {
            ended_.store(true);
            lost();
            break;
        }
    }
}

} // namespace mr::ui::detail

#endif // _WIN32
