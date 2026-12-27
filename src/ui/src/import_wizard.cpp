#include "mr/ui/import_wizard.h"

#include "manual_window.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"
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
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

/// What reading a spec on the worker thread gives.
struct ReadOutcome {
    std::string error;
    std::optional<openapi::ImportResult> result;
    std::string version;
    std::vector<openapi::Problem> warnings;
};

/// Reads and imports @p file; stops early once @p cancel is set (the result is then dropped).
ReadOutcome readSpec(const std::filesystem::path& file, const std::atomic<bool>& cancel) {
    ReadOutcome out;
    openapi::LoadLimits limits;
    limits.cancel = &cancel;
    openapi::LoadResult loaded = openapi::loadSpec(file, limits);
    if (!loaded.spec || cancel.load()) {
        out.error = loaded.error.empty() ? "Cancelled" : loaded.error;
        return out;
    }
    out.version = loaded.spec->version;
    out.warnings = std::move(loaded.warnings);
    openapi::ImportResult result = openapi::importSpec(*loaded.spec);
    out.warnings.insert(out.warnings.end(), result.warnings.begin(), result.warnings.end());
    out.result = std::move(result);
    return out;
}

/// The text fields of @p auth that may hold `{{placeholders}}` (const when @p auth is).
template <class AuthT> auto authTextFields(AuthT& auth) {
    using Field = std::conditional_t<std::is_const_v<AuthT>, const std::string*, std::string*>;
    return std::vector<Field>{
        &auth.username,        &auth.password,          &auth.token,
        &auth.keyName,         &auth.keyValue,          &auth.oauth2.authUrl,
        &auth.oauth2.tokenUrl, &auth.oauth2.clientId,   &auth.oauth2.clientSecret,
        &auth.oauth2.scope,    &auth.oauth2.callbackUrl};
}

void addAuthPlaceholders(const core::Auth& auth, std::set<std::string, std::less<>>& names) {
    for (const std::string* field : authTextFields(auth)) {
        for (const core::Placeholder& p : core::findPlaceholders(*field)) {
            names.insert(p.name);
        }
    }
}

void addAuthPlaceholders(const core::Folder& folder, std::set<std::string, std::less<>>& names) {
    addAuthPlaceholders(folder.auth, names);
    for (const core::RequestItem& r : folder.requests) {
        addAuthPlaceholders(r.request.auth, names);
    }
    for (const core::Folder& f : folder.folders) {
        addAuthPlaceholders(f, names);
    }
}

/// The placeholder names used in the auth fields of @p imported: its own auth (on the root
/// folder too), its folders' and its requests'.
std::set<std::string, std::less<>> authVariableNames(const core::Collection& imported) {
    std::set<std::string, std::less<>> names;
    addAuthPlaceholders(imported.auth, names);
    addAuthPlaceholders(imported.root, names);
    return names;
}

/// Where the open collection already declares the imported variables, and how the imported
/// auth variables (secrets and every name an imported auth uses) are renamed so that none of them
/// takes a value the collection already has (`bearer_token` -> `bearer_token_2`, `username` ->
/// `username_2`, the importer's `_<n>` suffix scheme).
struct IntoOpenPlan {
    /// Imported auth variable name -> its new name.
    std::map<std::string, std::string, std::less<>> renames;
    /// Non-secret imported names the collection declares (or has a local-only current value of).
    QStringList kept;
    /// Non-secret imported names an environment declares (or has a local-only current value of).
    QStringList fromEnvironment;
};

IntoOpenPlan planIntoOpen(const core::Collection& target, const core::LocalState& local,
                          const core::Collection& imported) {
    std::set<std::string, std::less<>> inCollection;
    std::set<std::string, std::less<>> inEnvironment;
    for (const core::Variable& v : target.variables) {
        inCollection.insert(v.name);
    }
    for (const auto& entry : local.collection) {
        inCollection.insert(entry.first);
    }
    for (const core::Environment& e : target.environments) {
        for (const core::Variable& v : e.variables) {
            inEnvironment.insert(v.name);
        }
    }
    for (const auto& environment : local.environments) {
        for (const auto& entry : environment.second) {
            inEnvironment.insert(entry.first);
        }
    }
    std::set<std::string, std::less<>> taken = inCollection;
    taken.insert(inEnvironment.begin(), inEnvironment.end());
    for (const core::Variable& v : imported.variables) {
        taken.insert(v.name);
    }
    const auto authNames = authVariableNames(imported);
    IntoOpenPlan plan;
    for (const core::Variable& v : imported.variables) {
        const bool declared = inCollection.contains(v.name) || inEnvironment.contains(v.name);
        if ((v.secret || authNames.contains(v.name)) && declared) {
            // Drop a `_<digits>` suffix the importer may have added (`api_key_2`).
            std::string base = v.name;
            std::size_t digits = base.size();
            while (digits > 0 && base[digits - 1] >= '0' && base[digits - 1] <= '9') {
                --digits;
            }
            if (digits < base.size() && digits > 1 && base[digits - 1] == '_') {
                base.resize(digits - 1);
            }
            std::string candidate;
            for (int n = 2;; ++n) {
                candidate = base + "_" + std::to_string(n);
                if (!taken.contains(candidate)) {
                    break;
                }
            }
            taken.insert(candidate);
            plan.renames.emplace(v.name, candidate);
        } else if (inCollection.contains(v.name)) {
            plan.kept << QString::fromStdString(v.name);
        } else if (inEnvironment.contains(v.name)) {
            plan.fromEnvironment << QString::fromStdString(v.name);
        }
    }
    return plan;
}

/// Replaces every `{{old}}` in @p text whose name @p renames maps by `{{new}}`, in one pass.
void renamePlaceholders(std::string& text,
                        const std::map<std::string, std::string, std::less<>>& renames) {
    std::string out;
    std::size_t at = 0;
    for (const core::Placeholder& p : core::findPlaceholders(text)) {
        const auto found = renames.find(p.name);
        if (found == renames.end()) {
            continue;
        }
        out.append(text, at, p.begin - at);
        out += "{{" + found->second + "}}";
        at = p.end;
    }
    out.append(text, at, std::string::npos);
    text = std::move(out);
}

void renamePlaceholders(core::Auth& auth,
                        const std::map<std::string, std::string, std::less<>>& renames) {
    for (std::string* field : authTextFields(auth)) {
        renamePlaceholders(*field, renames);
    }
}

/// Renames the placeholders of every auth in @p folder and below (folders and requests).
void renamePlaceholders(core::Folder& folder,
                        const std::map<std::string, std::string, std::less<>>& renames) {
    renamePlaceholders(folder.auth, renames);
    for (core::RequestItem& r : folder.requests) {
        renamePlaceholders(r.request.auth, renames);
    }
    for (core::Folder& f : folder.folders) {
        renamePlaceholders(f, renames);
    }
}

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
    QFutureWatcher<ReadOutcome> reader;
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

    connect(&state_->reader, &QFutureWatcher<ReadOutcome>::finished, this,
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
    state_->reader.setFuture(QtConcurrent::run(
        [path = pathOf(file), cancel = state_->readCancel] { return readSpec(path, *cancel); }));
}

void ImportWizard::finishReading() {
    if (state_->readCancelled) {
        state_->readCancelled = false;
        return; // Cancel was pressed meanwhile
    }
    ReadOutcome out = state_->reader.result();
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
    const core::Collection& imported = result->collection;
    const QStringList notes = intoOpenNotes(); // before the import adds the variables
    const IntoOpenPlan plan = planIntoOpen(session->collection(), session->localState(), imported);
    core::Folder folder = imported.root;
    folder.name = imported.name;
    // Requests that inherit get the spec's auth, not the open collection's.
    folder.auth = imported.auth;
    folder.defaults = imported.defaults;
    folder.preRequestScript.clear();
    folder.testScript.clear();
    // The spec's credentials never take a value the open collection already has for its own API.
    renamePlaceholders(folder, plan.renames);
    std::vector<core::Variable> variables = imported.variables;
    for (core::Variable& v : variables) {
        if (const auto found = plan.renames.find(v.name); found != plan.renames.end()) {
            v.name = found->second;
        }
    }
    QString problem;
    const QMetaObject::Connection watch =
        connect(session, &CollectionSession::problem, this,
                [&problem](const QString& message) { problem = message; });
    const auto path = session->importFolder({}, std::move(folder), variables);
    disconnect(watch);
    if (!path) {
        showError(QString("Could not import into \"%1\": %2")
                      .arg(QString::fromStdString(session->collection().name),
                           problem.isEmpty() ? QString("the collection folder is not available")
                                             : problem));
        return false;
    }
    state_->done = true;
    emit folderImported(session, *path, notes.join(' '));
    return true;
}

QStringList ImportWizard::intoOpenNotes() const {
    QStringList notes;
    const CollectionSession* session = openSession_;
    const std::optional<openapi::ImportResult>& result = state_->result;
    if (!result || session == nullptr) {
        return notes;
    }
    const core::Collection& imported = result->collection;
    const IntoOpenPlan plan = planIntoOpen(session->collection(), session->localState(), imported);
    if (!plan.kept.isEmpty()) {
        notes << "Kept the collection's value for: " + plan.kept.join(", ") + ".";
    }
    if (!plan.fromEnvironment.isEmpty()) {
        notes << "The environment's value is used for: " + plan.fromEnvironment.join(", ") + ".";
    }
    if (!plan.renames.empty()) {
        QStringList renamed;
        for (const auto& [from, to] : plan.renames) {
            renamed << QString::fromStdString(from) + " to " + QString::fromStdString(to);
        }
        notes << "Renamed auth variables the collection already uses: " + renamed.join(", ") + ".";
    }
    if (!imported.environments.empty()) {
        notes << "The spec's servers are not added as environments; use Import as a new "
                 "collection to get them.";
    }
    return notes;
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
