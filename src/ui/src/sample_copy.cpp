#include "sample_copy.h"

#include <QByteArray>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QIODevice>
#include <QRandomGenerator>
#include <QThread>
#include <algorithm>
#include <atomic>
#include <functional>
#include <optional>
#include <utility>

namespace mr::ui::detail {

namespace {

SampleFolderChooser& folderChooser() {
    static SampleFolderChooser chooser;
    return chooser;
}

QString failure(const QString& reason) { return "Could not copy the samples: " + reason; }

/// Copies the resource file `relative` into `root`; the error text, or nothing.
std::optional<QString> copyOne(const QString& relative, const QString& root) {
    QFile in(QString::fromLatin1(kSamplesResourceDir) + "/" + relative);
    if (!in.open(QIODevice::ReadOnly)) {
        return failure(relative + ": " + in.errorString());
    }
    const QByteArray bytes = in.readAll();
    const QString path = root + "/" + relative;
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return failure(QDir::toNativeSeparators(QFileInfo(path).absolutePath()) +
                       ": cannot create the folder");
    }
    // Not QFile::copy: a copy of a resource file is read-only.
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return failure(QDir::toNativeSeparators(path) + ": " + out.errorString());
    }
    if (out.write(bytes) != bytes.size() || !out.flush()) {
        return failure(QDir::toNativeSeparators(path) + ": " + out.errorString());
    }
    out.close();
    return std::nullopt;
}

/// `setSampleMoveFailureForTesting`: the move that fails (1-based), 0 for none, and what runs
/// just before it fails.
struct MoveFailure {
    int nth = 0;
    std::function<void()> beforeFailing;
};

MoveFailure& moveFailure() {
    static MoveFailure failure;
    return failure;
}

/// `setSampleCopyDelayForTesting`.
std::atomic<int>& copyDelayMs() {
    static std::atomic<int> delay{0};
    return delay;
}

/// Creates a new directory `<base><random>` with the default permissions (not owner-only like a
/// mkdtemp directory); its path, or empty when none could be created.
QString makeStagingDir(const QString& base) {
    for (int attempt = 0; attempt < 16; ++attempt) {
        const QString path = base + QString::number(QRandomGenerator::global()->generate64(), 36);
        if (!QFileInfo::exists(path) && QDir().mkdir(path)) {
            return path;
        }
    }
    return {};
}

/// Removes what the copy wrote below `root`: the bundle files `files` (paths relative to the
/// bundle root) whose first segment is in `tops` (all of them when `tops` is empty), then their
/// directories bottom-up and `root` itself when `removeRoot`, each only if empty. Anything else
/// below `root` is kept.
void removeWritten(const QString& root, const QStringList& files, bool removeRoot,
                   const QStringList& tops = {}) {
    QStringList dirs;
    for (const QString& file : files) {
        const QString top = file.section('/', 0, 0);
        if (!tops.isEmpty() && !tops.contains(top)) {
            continue;
        }
        QFile::remove(root + "/" + file);
        for (QString dir = QFileInfo(file).path(); dir != "." && !dir.isEmpty();
             dir = QFileInfo(dir).path()) {
            if (!dirs.contains(dir)) {
                dirs << dir;
            }
        }
    }
    // Deepest first, so a parent is tried after its children.
    std::ranges::sort(
        dirs, [](const QString& a, const QString& b) { return a.count('/') > b.count('/'); });
    for (const QString& dir : dirs) {
        QDir().rmdir(root + "/" + dir);
    }
    if (removeRoot) {
        QDir().rmdir(root);
    }
}

/// Renames `from` to `to` (never over an existing entry). A refused rename is retried every
/// 50 ms (Windows: a virus scanner or indexer holds a file open) while `retrying` has run less
/// than `kSampleMoveRetryMs`. `move` counts the moves for the test hook.
bool moveWithRetry(const QString& from, const QString& to, int move,
                   const QElapsedTimer& retrying) {
    if (move == moveFailure().nth) {
        if (moveFailure().beforeFailing) {
            moveFailure().beforeFailing();
        }
        return false;
    }
    constexpr unsigned long kPauseMs = 50;
    while (true) {
        if (QFileInfo::exists(to)) {
            return false;
        }
        if (QDir().rename(from, to)) {
            return true;
        }
        if (retrying.elapsed() >= kSampleMoveRetryMs) {
            return false;
        }
        QThread::msleep(kPauseMs);
    }
}

/// The first `.samples-*` staging directory of an earlier attempt when `dir` holds nothing
/// else; empty otherwise.
QString leftoverStaging(const QString& dir) {
    const QStringList entries = QDir(dir).entryList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    if (entries.isEmpty()) {
        return {};
    }
    for (const QString& entry : entries) {
        const QFileInfo info(dir + "/" + entry);
        if (!entry.startsWith(".samples-") || !info.isDir() || info.isSymLink()) {
            return {};
        }
    }
    return entries.front();
}

} // namespace

void setSampleCopyDelayForTesting(int ms) { copyDelayMs() = ms; }

void setSampleMoveFailureForTesting(int nth, std::function<void()> beforeFailing) {
    moveFailure() = {.nth = nth, .beforeFailing = std::move(beforeFailing)};
}

QStringList sampleFiles() {
    const QString root = QString::fromLatin1(kSamplesResourceDir);
    QStringList files;
    QDirIterator it(root, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        files << QDir(root).relativeFilePath(it.next());
    }
    files.sort();
    return files;
}

std::optional<QString> copySamples(const QString& targetDir, const std::atomic<bool>* cancel) {
    const auto cancelled = [cancel] { return cancel != nullptr && cancel->load(); };
    const QString target = QDir::cleanPath(QFileInfo(targetDir).absoluteFilePath());
    const QFileInfo info(target);
    const bool existed = info.exists() || info.isSymLink();
    if (existed && (!info.isDir() || info.isSymLink() ||
                    !QDir(target).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                                          QDir::System))) {
        if (const QString leftover = leftoverStaging(target); !leftover.isEmpty()) {
            return QString::fromLatin1(kSamplesLeftoverHint).arg(leftover);
        }
        return QString::fromLatin1(kSamplesNeedEmptyFolder);
    }
    const QString parent = info.absolutePath();
    if (!existed && !QFileInfo(parent).isDir()) {
        return failure(QDir::toNativeSeparators(parent) + " does not exist");
    }
    const QStringList files = sampleFiles();
    if (files.isEmpty()) {
        return failure("the bundled samples are missing");
    }
    // An existing folder is the user's: stage inside it and never remove or replace it.
    const QString stagingBase =
        existed ? target + "/.samples-" : parent + "/." + info.fileName() + "-samples-";
    const QString staging = makeStagingDir(stagingBase);
    if (staging.isEmpty()) {
        return failure(QDir::toNativeSeparators(existed ? target : parent) +
                       ": cannot create a folder there");
    }
    for (const QString& file : files) {
        if (const int delay = copyDelayMs().load(); delay > 0) {
            QThread::msleep(static_cast<unsigned long>(delay));
        }
        if (cancelled()) {
            removeWritten(staging, files, true);
            return QString::fromLatin1(kSamplesCopyCancelled);
        }
        if (auto error = copyOne(file, staging)) {
            removeWritten(staging, files, true);
            return error;
        }
    }
    if (cancelled()) {
        removeWritten(staging, files, true);
        return QString::fromLatin1(kSamplesCopyCancelled);
    }
    QElapsedTimer retrying;
    retrying.start();
    int moves = 0;
    const auto moveFailed = [&target] {
        return failure(QDir::toNativeSeparators(target) + ": cannot move the samples into place");
    };
    if (!existed) {
        if (!moveWithRetry(staging, target, ++moves, retrying)) {
            removeWritten(staging, files, true);
            return moveFailed();
        }
        return std::nullopt;
    }
    QStringList moved;
    const QStringList entries = QDir(staging).entryList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const QString& entry : entries) {
        const bool stop = cancelled();
        if (stop ||
            !moveWithRetry(staging + "/" + entry, target + "/" + entry, ++moves, retrying)) {
            if (!moved.isEmpty()) {
                removeWritten(target, files, false, moved);
            }
            removeWritten(staging, files, true);
            return stop ? QString::fromLatin1(kSamplesCopyCancelled) : moveFailed();
        }
        moved << entry;
    }
    // Empty now; a leftover (a locked, empty directory) is ignored by loading.
    QDir().rmdir(staging);
    return std::nullopt;
}

void setSampleFolderChooser(SampleFolderChooser chooser) { folderChooser() = std::move(chooser); }

QString chooseSampleFolder(QWidget* parent) {
    if (const SampleFolderChooser& chooser = folderChooser()) {
        return chooser(parent);
    }
    return QFileDialog::getExistingDirectory(
        parent, "Open Sample Collection - choose an empty folder or create one");
}

} // namespace mr::ui::detail
