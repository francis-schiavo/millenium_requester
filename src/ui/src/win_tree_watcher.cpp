#include "win_tree_watcher.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <QDir>
#include <QMetaObject>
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

/// @p p with `/` separators and nothing doubled (the spelling `detail::watchPath` gives).
QString slashed(const std::filesystem::path& p) {
    return QDir::cleanPath(QString::fromStdWString(p.wstring()));
}

} // namespace

TreeWatcher::TreeWatcher(QObject* parent) : QObject(parent) {}

TreeWatcher::~TreeWatcher() { stop(); }

bool TreeWatcher::watch(const std::filesystem::path& root) {
    if (watching() && !ended_.load() && root == root_) {
        return true;
    }
    stop();
    HANDLE dir = ::CreateFileW(
        root.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (dir == INVALID_HANDLE_VALUE) {
        return false;
    }
    HANDLE stopEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stopEvent == nullptr) {
        ::CloseHandle(dir);
        return false;
    }
    root_ = root;
    dir_ = dir;
    stopEvent_ = stopEvent;
    ended_.store(false);
    worker_ = std::thread([this] { run(); });
    return true;
}

void TreeWatcher::stop() {
    if (worker_.joinable()) {
        ::SetEvent(static_cast<HANDLE>(stopEvent_));
        worker_.join();
    }
    if (dir_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(dir_));
        dir_ = nullptr;
    }
    if (stopEvent_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
    }
    root_.clear();
}

void TreeWatcher::run() {
    const auto dir = static_cast<HANDLE>(dir_);
    const auto stopEvent = static_cast<HANDLE>(stopEvent_);
    const std::filesystem::path root = root_;
    // Delivered on the watcher's thread; dropped if the watcher is destroyed first (it joins this
    // thread before that, so nothing posted here outlives it unseen).
    const auto post = [this](QString path, bool directory) {
        QMetaObject::invokeMethod(
            this, [this, path = std::move(path), directory] { emit changed(path, directory); },
            Qt::QueuedConnection);
    };
    const auto lost = [this] {
        QMetaObject::invokeMethod(this, [this] { emit overflowed(); }, Qt::QueuedConnection);
    };
    std::vector<DWORD> buffer(kBufferBytes / sizeof(DWORD)); // DWORD-aligned, as required
    OVERLAPPED overlapped{};
    overlapped.hEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (overlapped.hEvent == nullptr) {
        ended_.store(true);
        lost();
        return;
    }
    for (;;) {
        ::ResetEvent(overlapped.hEvent);
        if (::ReadDirectoryChangesW(dir, buffer.data(), kBufferBytes, TRUE, kFilter, nullptr,
                                    &overlapped, nullptr) == FALSE) {
            ended_.store(true);
            lost();
            break;
        }
        const std::array<HANDLE, 2> waits{overlapped.hEvent, stopEvent};
        if (::WaitForMultipleObjects(static_cast<DWORD>(waits.size()), waits.data(), FALSE,
                                     INFINITE) != WAIT_OBJECT_0) {
            ::CancelIoEx(dir, &overlapped);
            DWORD ignored = 0;
            ::GetOverlappedResult(dir, &overlapped, &ignored, TRUE);
            break;
        }
        DWORD bytes = 0;
        if (::GetOverlappedResult(dir, &overlapped, &bytes, FALSE) == FALSE) {
            const DWORD error = ::GetLastError();
            lost();
            if (error == ERROR_NOTIFY_ENUM_DIR) {
                continue; // too many changes at once: they were dropped, the watch goes on
            }
            ended_.store(true); // the root went away (or is unreachable)
            break;
        }
        if (bytes == 0) {
            lost(); // the buffer overflowed
            continue;
        }
        const auto* base = reinterpret_cast<const std::byte*>(buffer.data());
        for (DWORD offset = 0;;) {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(base + offset);
            const std::wstring name(info->FileName, info->FileNameLength / sizeof(WCHAR));
            const std::filesystem::path full = root / name;
            if (info->Action == FILE_ACTION_MODIFIED) {
                const DWORD attributes = ::GetFileAttributesW(full.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES ||
                    (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    post(slashed(full), false);
                }
            } else {
                post(slashed(full.parent_path()), true);
            }
            if (info->NextEntryOffset == 0) {
                break;
            }
            offset += info->NextEntryOffset;
        }
    }
    ::CloseHandle(overlapped.hEvent);
}

} // namespace mr::ui::detail
