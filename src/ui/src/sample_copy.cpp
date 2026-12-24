#include "sample_copy.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QTemporaryDir>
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

} // namespace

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
    if (!QFileInfo(parent).isDir()) {
        return failure(QDir::toNativeSeparators(parent) + " does not exist");
    }
    const QStringList files = sampleFiles();
    if (files.isEmpty()) {
        return failure("the bundled samples are missing");
    }
    QTemporaryDir staging(parent + "/." + info.fileName() + "-samples-XXXXXX");
    if (!staging.isValid()) {
        return failure(QDir::toNativeSeparators(parent) + ": " + staging.errorString());
    }
    for (const QString& file : files) {
        if (auto error = copyOne(file, staging.path())) {
            return error; // `staging` removes what was written
        }
    }
    if (existed && !QDir().rmdir(target)) {
        return failure(QDir::toNativeSeparators(target) + ": cannot replace the empty folder");
    }
    if (!QDir().rename(staging.path(), target)) {
        if (existed) {
            QDir().mkdir(target); // put the user's empty folder back
        }
        return failure(QDir::toNativeSeparators(target) + ": cannot move the samples into place");
    }
    staging.setAutoRemove(false);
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
