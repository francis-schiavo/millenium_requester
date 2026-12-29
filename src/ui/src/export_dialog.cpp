#include "mr/ui/export_dialog.h"

#include "manual_window.h"
#include "mr/core/collection.h"
#include "mr/openapi/export.h"
#include "mr/openapi/spec.h"
#include "mr/storage/archive.h"
#include "mr/storage/store.h"
#include "mr/ui/collection_session.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

/// What an export on the worker thread gives.
struct ExportOutcome {
    std::string error;
    std::vector<openapi::Problem> warnings;
};

/// The format that writes a collection zip.
const QString kZipFormat = QStringLiteral("Collection (zip)");

/// Most warnings listed in the message box; the rest are counted.
constexpr qsizetype kWarningLines = 20;

} // namespace

struct ExportDialog::State {
    QFutureWatcher<ExportOutcome> watcher;
    QString file;
    bool running = false;
};

ExportDialog::ExportDialog(CollectionSession* session, core::ItemPath folder, QWidget* parent)
    : QDialog(parent), state_(std::make_unique<State>()), session_(session),
      folder_(std::move(folder)), subject_(new QLabel), format_(new QComboBox),
      exportButton_(new QPushButton("Export…")) {
    setHelpTopic(this, QStringLiteral("08-openapi.md"));
    setObjectName("exportDialog");
    setWindowTitle("Export");
    QString name;
    if (session != nullptr) {
        if (folder_.empty()) {
            name = QString::fromStdString(session->collection().name);
        } else if (const core::Folder* f = core::findFolder(session->collection(), folder_)) {
            name = QString::fromStdString(f->name);
        }
    }
    subject_->setObjectName("exportSubject");
    subject_->setText(name);
    format_->setObjectName("exportFormat");
    format_->addItems({"YAML", "JSON", kZipFormat});
    exportButton_->setObjectName("exportButton");
    exportButton_->setDefault(true);

    auto* form = new QFormLayout;
    form->addRow("Export:", subject_);
    form->addRow("Format:", format_);
    auto* buttons = new QDialogButtonBox;
    buttons->addButton(exportButton_, QDialogButtonBox::AcceptRole);
    cancelButton_ = buttons->addButton(QDialogButtonBox::Cancel);
    cancelButton_->setObjectName("exportCancel");
    connect(exportButton_, &QPushButton::clicked, this, [this] { chooseFile(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);

    connect(&state_->watcher, &QFutureWatcher<ExportOutcome>::finished, this, [this] { finish(); });
}

ExportDialog::~ExportDialog() {
    state_->watcher.disconnect(this); // a running export finishes into nothing
}

QString ExportDialog::defaultFileName() const {
    if (format_->currentText() == kZipFormat) {
        if (session_ == nullptr) {
            return "collection.zip";
        }
        return QString::fromStdString(storage::zipSlug(session_->collection(), folder_)) + ".zip";
    }
    std::string slug;
    if (!folder_.empty()) {
        slug = folder_.back();
    } else if (session_ != nullptr) {
        slug = core::slugify(session_->collection().name);
    } else {
        slug = "collection";
    }
    return QString::fromStdString(slug) + ".openapi." +
           (format_->currentText() == "JSON" ? "json" : "yaml");
}

void ExportDialog::chooseFile() {
    const QString format = format_->currentText();
    QString filter = "OpenAPI YAML (*.yaml *.yml)";
    QString suffix = "yaml";
    if (format == "JSON") {
        filter = "OpenAPI JSON (*.json)";
        suffix = "json";
    } else if (format == kZipFormat) {
        filter = "Zip archive (*.zip)";
        suffix = "zip";
    }
    auto* dialog =
        new QFileDialog(this, "Export", QDir::home().filePath(defaultFileName()), filter);
    dialog->setObjectName("exportFileDialog");
    dialog->setAcceptMode(QFileDialog::AcceptSave); // confirms an overwrite
    // Added to a typed name without one, before the overwrite question.
    dialog->setDefaultSuffix(suffix);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& file) {
        if (!file.isEmpty()) {
            exportTo(file);
        }
    });
    dialog->open();
}

void ExportDialog::reject() {
    if (state_->running) {
        return; // the file is being written; the dialog closes when it is done
    }
    QDialog::reject();
}

void ExportDialog::exportTo(const QString& chosen) {
    // A relative path resolves against the home folder, not the working directory.
    const QString file = QDir::isRelativePath(chosen) ? QDir::home().filePath(chosen) : chosen;
    if (state_->running) {
        return;
    }
    if (session_ == nullptr) {
        auto* box = new QMessageBox(QMessageBox::Warning, "Export", "The collection was closed",
                                    QMessageBox::Ok, this);
        box->setObjectName("exportErrorBox");
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open();
        return;
    }
    state_->running = true;
    state_->file = file;
    exportButton_->setEnabled(false);
    cancelButton_->setEnabled(false);
    format_->setEnabled(false);
    const auto path = std::filesystem::path(file.toStdU16String());
    if (format_->currentText() == kZipFormat) {
        // The model is copied here, on the UI thread; the worker touches no session.
        state_->watcher.setFuture(
            QtConcurrent::run([collection = session_->collection(), folder = folder_, path] {
                ExportOutcome out;
                if (!storage::exportCollectionZip(collection, folder, path, out.error) &&
                    out.error.empty()) {
                    out.error = "Could not write the file";
                }
                return out;
            }));
        return;
    }
    const openapi::Format format =
        format_->currentText() == "JSON" ? openapi::Format::Json : openapi::Format::Yaml;
    // The model is copied here, on the UI thread; the worker touches no session.
    state_->watcher.setFuture(
        QtConcurrent::run([collection = session_->collection(), folder = folder_, format, path] {
            openapi::ExportResult result = openapi::exportSpec(collection, folder, format);
            ExportOutcome out;
            out.warnings = std::move(result.warnings);
            std::string error;
            if (!storage::writeFileAtomically(path, result.text, error)) {
                out.error = error.empty() ? "Could not write the file" : error;
            }
            return out;
        }));
}

void ExportDialog::finish() {
    const ExportOutcome out = state_->watcher.result();
    state_->running = false;
    exportButton_->setEnabled(true);
    cancelButton_->setEnabled(true);
    format_->setEnabled(true);
    if (!out.error.empty()) {
        auto* box = new QMessageBox(QMessageBox::Warning, "Export",
                                    "Could not export: " + QString::fromStdString(out.error),
                                    QMessageBox::Ok, this);
        box->setObjectName("exportErrorBox");
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open();
        return;
    }
    if (!out.warnings.empty()) {
        QStringList lines;
        for (const openapi::Problem& p : out.warnings) {
            if (lines.size() == kWarningLines) {
                lines << QString("… and %1 more")
                             .arg(static_cast<qsizetype>(out.warnings.size()) - kWarningLines);
                break;
            }
            const QString message = QString::fromStdString(p.message);
            lines << (p.where.empty() ? message : QString::fromStdString(p.where) + ": " + message);
        }
        // The dialog closes now; the box outlives it.
        auto* box = new QMessageBox(QMessageBox::Information, "Export",
                                    "Exported to " + QDir::toNativeSeparators(state_->file) +
                                        ", but not everything could be exported:",
                                    QMessageBox::Ok, parentWidget());
        box->setObjectName("exportWarningsBox");
        box->setInformativeText(lines.join('\n'));
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open();
    }
    emit exported(state_->file);
    accept();
}

} // namespace mr::ui
