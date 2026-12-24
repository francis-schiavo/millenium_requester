#include "sample_copy.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QThread>
#include <atomic>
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

/// `setSampleMoveFailureForTesting`: the move that fails (1-based), 0 for none.
std::atomic<int> failingMove{0};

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

/// Removes `path` (a file or a directory tree) that `copySamples` created.
void removeOurs(const QString& path) {
    const QFileInfo info(path);
    if (info.isDir() && !info.isSymLink()) {
        QDir(path).removeRecursively();
    } else {
        QFile::remove(path);
    }
}

/// Renames `from` to `to` (never over an existing entry), retrying for up to about 0.5 s while
/// the file system refuses (Windows: a virus scanner or indexer holds a file open). `move` counts
/// the moves for the test hook.
bool moveWithRetry(const QString& from, const QString& to, int move) {
    if (move == failingMove.load()) {
        return false;
    }
    constexpr int kAttempts = 10;
    constexpr unsigned long kPauseMs = 50;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        if (QFileInfo::exists(to)) {
            return false;
        }
        if (QDir().rename(from, to)) {
            return true;
        }
        QThread::msleep(kPauseMs);
    }
    return false;
}

} // namespace

void setSampleMoveFailureForTesting(int nth) { failingMove.store(nth); }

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

std::optional<QString> copySamples(const QString& targetDir) {
    const QString target = QDir::cleanPath(QFileInfo(targetDir).absoluteFilePath());
    const QFileInfo info(target);
    const bool existed = info.exists() || info.isSymLink();
    if (existed && (!info.isDir() || info.isSymLink() ||
                    !QDir(target).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                                          QDir::System))) {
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
        if (auto error = copyOne(file, staging)) {
            removeOurs(staging);
            return error;
        }
    }
    int moves = 0;
    if (!existed) {
        if (!moveWithRetry(staging, target, ++moves)) {
            removeOurs(staging);
            return failure(QDir::toNativeSeparators(target) +
                           ": cannot move the samples into place");
        }
        return std::nullopt;
    }
    QStringList moved;
    const QStringList entries = QDir(staging).entryList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const QString& entry : entries) {
        const QString to = target + "/" + entry;
        if (!moveWithRetry(staging + "/" + entry, to, ++moves)) {
            for (const QString& done : moved) {
                removeOurs(done);
            }
            removeOurs(staging);
            return failure(QDir::toNativeSeparators(target) +
                           ": cannot move the samples into place");
        }
        moved << to;
    }
    // Empty now; a leftover (a locked, empty directory) is ignored by loading.
    removeOurs(staging);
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
