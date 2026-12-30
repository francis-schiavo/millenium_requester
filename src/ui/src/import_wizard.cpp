#include "mr/ui/import_wizard.h"

#include "import_into_open.h"
#include "manual_window.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/openapi/import.h"
#include "mr/openapi/spec.h"
#include "mr/storage/store.h"
#include "mr/ui/collection_session.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QRadioButton>
#include <QString>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>
#include <QWizardPage>
#include <QtConcurrent>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

/// A page whose Next / Finish button follows `complete`.
class Page : public QWizardPage {
  public:
    std::function<bool()> complete;
    [[nodiscard]] bool isComplete() const override { return !complete || complete(); }
    void refresh() { emit completeChanged(); }
};

void countItems(const core::Folder& folder, std::size_t& requests, std::size_t& folders) {
    requests += folder.requests.size();
    for (const core::Folder& sub : folder.folders) {
        ++folders;
        countItems(sub, requests, folders);
    }
}

QString counted(std::size_t n, const char* singular, const char* plural) {
    return QString("%1 %2").arg(n).arg(n == 1 ? singular : plural);
}

/// @p text as an absolute path: a relative one resolves against the home folder, not against
/// whatever the working directory happens to be.
QString absolutePath(const QString& text) {
    return QDir::isRelativePath(text) ? QDir::home().filePath(text) : text;
}

std::filesystem::path pathOf(const QString& text) { return {absolutePath(text).toStdU16String()}; }

} // namespace

struct ImportWizard::State {
    QFutureWatcher<detail::ReadOutcome> reader;
    QFutureWatcher<storage::SaveResult> writer;
    std::optional<openapi::ImportResult> result;
    /// The file `result` was read from.
    QString readFile;
    QString writingDir;
    bool reading = false;
    /// Cancel was pressed while reading: the result that arrives is dropped.
    bool readCancelled = false;
    /// Stops the running read; shared with the worker, which may outlive the wizard.
    std::shared_ptr<std::atomic<bool>> readCancel;
    bool writing = false;
    /// The import succeeded; Finish may close the wizard.
    bool done = false;
    Page* source = nullptr;
    Page* destination = nullptr;
    QPushButton* browseFile = nullptr;
    QPushButton* browseFolder = nullptr;
    /// What an import into the open collection leaves out (`intoOpenNotes`).
    QLabel* intoOpenNote = nullptr;
};

ImportWizard::ImportWizard(CollectionSession* openSession, QWidget* parent)
    : QWizard(parent), state_(std::make_unique<State>()), openSession_(openSession),
      file_(new QLineEdit), status_(new QLabel), error_(new QLabel), title_(new QLabel),
      summary_(new QLabel), warnings_(new QListWidget), newCollection_(new QRadioButton),
      intoOpen_(new QRadioButton), destination_(new QLineEdit), writing_(new QLabel) {
    setHelpTopic(this, QStringLiteral("08-openapi.md"));
    setObjectName("importWizard");
    setWindowTitle("Import OpenAPI");
    setWizardStyle(QWizard::ClassicStyle); // the Windows 2000 look
    setOption(QWizard::NoBackButtonOnStartPage);

    // Source
    auto* source = new Page;
    state_->source = source;
    source->setTitle("Source");
    source->setSubTitle("Choose an OpenAPI 3.0 or 3.1 file (YAML or JSON).");
    source->complete = [this] { return !state_->reading; };
    file_->setObjectName("importFile");
    state_->browseFile = new QPushButton("Browse…");
    state_->browseFile->setObjectName("importBrowseFile");
    auto* fileRow = new QHBoxLayout;
    fileRow->addWidget(new QLabel("File:"));
    fileRow->addWidget(file_, 1);
    fileRow->addWidget(state_->browseFile);
    status_->setObjectName("importStatus");
    error_->setObjectName("importError");
    error_->setStyleSheet("color: #c00000");
    error_->setWordWrap(true);
    auto* sourceLayout = new QVBoxLayout(source);
    sourceLayout->addLayout(fileRow);
    sourceLayout->addWidget(status_);
    sourceLayout->addWidget(error_);
    sourceLayout->addStretch(1);
    connect(state_->browseFile, &QPushButton::clicked, this, [this] {
        const QString chosen = QFileDialog::getOpenFileName(
            this, "Import OpenAPI", file_->text().isEmpty() ? QDir::homePath() : file_->text(),
            "OpenAPI (*.yaml *.yml *.json)");
        if (!chosen.isEmpty()) {
            file_->setText(chosen);
        }
    });
    connect(file_, &QLineEdit::textChanged, this, [this] {
        state_->result.reset(); // read again on Next
        error_->clear();
    });

    // Preview
    auto* preview = new Page;
    preview->setTitle("Preview");
    title_->setObjectName("importTitle");
    summary_->setObjectName("importSummary");
    warnings_->setObjectName("importWarnings");
    auto* previewLayout = new QVBoxLayout(preview);
    previewLayout->addWidget(title_);
    previewLayout->addWidget(summary_);
    previewLayout->addWidget(new QLabel("Warnings:"));
    previewLayout->addWidget(warnings_, 1);

    // Destination
    auto* destination = new Page;
    state_->destination = destination;
    destination->setTitle("Destination");
    destination->complete = [this] { return !state_->writing; };
    newCollection_->setObjectName("importNewCollection");
    newCollection_->setText("New collection in:");
    newCollection_->setChecked(true);
    destination_->setObjectName("importDestination");
    state_->browseFolder = new QPushButton("Browse…");
    state_->browseFolder->setObjectName("importBrowseFolder");
    auto* folderRow = new QHBoxLayout;
    folderRow->addSpacing(20);
    folderRow->addWidget(destination_, 1);
    folderRow->addWidget(state_->browseFolder);
    intoOpen_->setObjectName("importIntoOpen");
    if (openSession_ != nullptr) {
        intoOpen_->setText(QString("Into the open collection \"%1\"")
                               .arg(QString::fromStdString(openSession_->collection().name)));
    } else {
        intoOpen_->setText("Into the open collection");
        intoOpen_->setEnabled(false);
    }
    state_->intoOpenNote = new QLabel;
    state_->intoOpenNote->setObjectName("importIntoOpenNote");
    state_->intoOpenNote->setWordWrap(true);
    state_->intoOpenNote->setVisible(false);
    writing_->setObjectName("importWriting");
    auto* destinationLayout = new QVBoxLayout(destination);
    destinationLayout->addWidget(newCollection_);
    destinationLayout->addLayout(folderRow);
    destinationLayout->addWidget(intoOpen_);
    destinationLayout->addWidget(state_->intoOpenNote);
    destinationLayout->addWidget(writing_);
    destinationLayout->addStretch(1);
    connect(newCollection_, &QRadioButton::toggled, this, [this](bool on) {
        destination_->setEnabled(on && !state_->writing);
        state_->browseFolder->setEnabled(on && !state_->writing);
        refreshIntoOpenNote();
    });
    connect(state_->browseFolder, &QPushButton::clicked, this, [this] {
        const QString chosen = QFileDialog::getExistingDirectory(
            this, "New collection - choose an empty folder or create one", destination_->text());
        if (!chosen.isEmpty()) {
            destination_->setText(chosen);
        }
    });

    setPage(SourcePage, source);
    setPage(PreviewPage, preview);
    setPage(DestinationPage, destination);
    setStartId(SourcePage);
    connect(this, &QWizard::currentIdChanged, this, [this] { refreshIntoOpenNote(); });

    connect(&state_->reader, &QFutureWatcher<detail::ReadOutcome>::finished, this,
            [this] { finishReading(); });
    connect(&state_->writer, &QFutureWatcher<storage::SaveResult>::finished, this,
            [this] { finishWriting(); });
}

ImportWizard::~ImportWizard() {
    // A running worker owns copies of everything it uses; it stops early and finishes into nothing.
    if (state_->readCancel) {
        state_->readCancel->store(true);
    }
    state_->reader.disconnect(this);
    state_->writer.disconnect(this);
}

bool ImportWizard::validateCurrentPage() {
    switch (currentId()) {
    case SourcePage:
        if (state_->reading) {
            return false;
        }
        if (state_->result && state_->readFile == file_->text()) {
            return true;
        }
        startReading();
        return false;
    case DestinationPage:
        if (state_->done) {
            return true;
        }
        if (state_->writing || !state_->result) {
            return false;
        }
        if (intoOpen_->isChecked()) {
            return importIntoOpen();
        }
        if (destination_->text().trimmed().isEmpty()) {
            showError("Choose a folder for the new collection");
            return false;
        }
        startWriting(destination_->text().trimmed());
        return false;
    default:
        return true;
    }
}

void ImportWizard::reject() {
    if (state_->writing) {
        return; // half a collection would be left behind
    }
    if (state_->reading) {
        state_->reading = false;
        state_->readCancelled = true;
        if (state_->readCancel) {
            state_->readCancel->store(true);
        }
        status_->clear();
        setBusy(false);
    }
    QWizard::reject();
}

void ImportWizard::setBusy(bool busy) {
    file_->setEnabled(!busy);
    state_->browseFile->setEnabled(!busy);
    newCollection_->setEnabled(!busy);
    intoOpen_->setEnabled(!busy && openSession_ != nullptr);
    destination_->setEnabled(!busy && newCollection_->isChecked());
    state_->browseFolder->setEnabled(!busy && newCollection_->isChecked());
    if (QAbstractButton* cancel = button(QWizard::CancelButton)) {
        cancel->setEnabled(!state_->writing);
    }
    if (QAbstractButton* back = button(QWizard::BackButton)) {
        back->setEnabled(!busy && currentId() != SourcePage);
    }
    state_->source->refresh();
    state_->destination->refresh();
}

void ImportWizard::startReading() {
    const QString file = file_->text().trimmed();
    error_->clear();
    if (file.isEmpty()) {
        error_->setText("Choose an OpenAPI file");
        return;
    }
    state_->reading = true;
    state_->readCancelled = false;
    state_->readFile = file_->text();
    status_->setText("Reading…");
    setBusy(true);
    state_->readCancel = std::make_shared<std::atomic<bool>>(false);
    state_->reader.setFuture(QtConcurrent::run([path = pathOf(file), cancel = state_->readCancel] {
        return detail::readSpec(path, *cancel);
    }));
}

void ImportWizard::finishReading() {
    if (state_->readCancelled) {
        state_->readCancelled = false;
        return; // Cancel was pressed meanwhile
    }
    detail::ReadOutcome out = state_->reader.result();
    state_->reading = false;
    status_->clear();
    setBusy(false);
    if (!out.result) {
        error_->setText(QString::fromStdString(out.error));
        return;
    }
    const core::Collection& c = out.result->collection;
    const QString name = QString::fromStdString(c.name);
    title_->setText(QString("%1 (OpenAPI %2)").arg(name, QString::fromStdString(out.version)));
    std::size_t requests = 0;
    std::size_t folders = 0;
    countItems(c.root, requests, folders);
    summary_->setText(counted(requests, "request", "requests") + " in " +
                      counted(folders, "folder", "folders"));
    warnings_->clear();
    for (const openapi::Problem& p : out.warnings) {
        const QString message = QString::fromStdString(p.message);
        warnings_->addItem(p.where.empty() ? message
                                           : QString::fromStdString(p.where) + ": " + message);
    }
    destination_->setText(QDir::home().filePath(QString::fromStdString(core::slugify(c.name))));
    state_->result = std::move(out.result);
    next();
}

void ImportWizard::startWriting(const QString& chosen) {
    const QString dir = absolutePath(chosen);
    const std::optional<openapi::ImportResult>& result = state_->result;
    if (!result) {
        return;
    }
    core::Collection collection = result->collection;
    state_->writing = true;
    state_->writingDir = dir;
    writing_->setText("Writing…");
    setBusy(true);
    state_->writer.setFuture(
        QtConcurrent::run([path = pathOf(dir), collection = std::move(collection)] {
            return storage::writeNewCollection(path, collection);
        }));
}

void ImportWizard::finishWriting() {
    const storage::SaveResult saved = state_->writer.result();
    state_->writing = false;
    writing_->clear();
    setBusy(false);
    if (!saved.ok) {
        // A failed write removes what it wrote (storage::writeNewCollection); only a file that
        // could not be removed stays, and the error names it.
        if (saved.error == storage::kChooseEmptyFolder) {
            showError(QString::fromStdString(saved.error)); // refused: nothing was written
            return;
        }
        QString error = QString::fromStdString(saved.error);
        if (error.endsWith('.')) {
            error.chop(1); // the message adds its own full stop
        }
        QString text = "Could not write the collection: " + error;
        text += saved.written.empty() ? QString(". Nothing was left in the folder.") : QString(".");
        showError(text);
        return;
    }
    state_->done = true;
    emit collectionWritten(state_->writingDir);
    accept();
}

bool ImportWizard::importIntoOpen() {
    CollectionSession* session = openSession_;
    const std::optional<openapi::ImportResult>& result = state_->result;
    if (!result) {
        return false;
    }
    if (session == nullptr) {
        showError("The collection was closed");
        return false;
    }
    const detail::IntoOpenOutcome out = detail::importIntoOpen(*session, *result, {});
    if (!out.path) {
        showError(out.error);
        return false;
    }
    state_->done = true;
    emit folderImported(session, *out.path, out.notes.join(' '));
    return true;
}

QStringList ImportWizard::intoOpenNotes() const {
    const CollectionSession* session = openSession_;
    const std::optional<openapi::ImportResult>& result = state_->result;
    if (!result || session == nullptr) {
        return {};
    }
    return detail::intoOpenNotes(*session, *result);
}

void ImportWizard::refreshIntoOpenNote() {
    const QStringList notes = intoOpen_->isChecked() ? intoOpenNotes() : QStringList();
    state_->intoOpenNote->setText(notes.join('\n'));
    state_->intoOpenNote->setVisible(!notes.isEmpty());
}

void ImportWizard::showError(const QString& text) {
    auto* box =
        new QMessageBox(QMessageBox::Warning, "Import OpenAPI", text, QMessageBox::Ok, this);
    box->setObjectName("importErrorBox");
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open(); // window-modal without blocking
}

} // namespace mr::ui
