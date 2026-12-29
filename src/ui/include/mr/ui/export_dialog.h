/// @file
/// Export…: writes a collection or one of its folders as an OpenAPI 3.1 file or a collection zip.
#pragma once

#include "mr/core/collection.h"

#include <QDialog>
#include <QPointer>
#include <QString>
#include <memory>

class QComboBox;
class QLabel;
class QPushButton;

namespace mr::ui {

class CollectionSession;

/// The Export dialog (object name `exportDialog`, title `Export`): `Export:` with the collection
/// or folder name (`exportSubject`), `Format:` `YAML` / `JSON` / `Collection (zip)`
/// (`exportFormat`) and `Export…` (`exportButton`), which asks for a file in a save dialog
/// (`exportFileDialog`: it confirms an overwrite and adds `.yaml` / `.json` / `.zip` to a name
/// without a suffix) and calls `exportTo`. Unsaved edits are included: the session's model is
/// exported.
class ExportDialog : public QDialog {
    Q_OBJECT
  public:
    /// Exports `folder` (empty: the whole collection) of `session`.
    ExportDialog(CollectionSession* session, core::ItemPath folder, QWidget* parent = nullptr);
    /// Destroys the dialog; an export still running finishes into nothing.
    ~ExportDialog() override;

    ExportDialog(const ExportDialog&) = delete;
    ExportDialog& operator=(const ExportDialog&) = delete;
    ExportDialog(ExportDialog&&) = delete;
    ExportDialog& operator=(ExportDialog&&) = delete;

    /// `<slug>.openapi.yaml` or `.json` per the chosen format: the folder's slug, or the slug of
    /// the collection name; `storage::zipSlug` + `.zip` for `Collection (zip)`.
    [[nodiscard]] QString defaultFileName() const;

    /// Maps the model with `openapi::exportSpec` and writes `file` with
    /// `storage::writeFileAtomically` (or, for `Collection (zip)`, writes the zip with
    /// `storage::exportCollectionZip`), on a worker thread. Then shows the warnings, if any,
    /// in a message box (`exportWarningsBox`, parented to the dialog's parent), emits `exported`
    /// and closes; a failure shows `exportErrorBox` and the dialog stays open.
    void exportTo(const QString& file);

    /// Closes the dialog, except while an export is running (Cancel is disabled meanwhile).
    void reject() override;

  signals:
    /// `file` was written.
    void exported(QString file);

  private:
    struct State;

    void chooseFile();
    void finish();

    std::unique_ptr<State> state_;
    QPointer<CollectionSession> session_;
    core::ItemPath folder_;
    QLabel* subject_;
    QComboBox* format_;
    QPushButton* exportButton_;
    QPushButton* cancelButton_ = nullptr;
};

} // namespace mr::ui
