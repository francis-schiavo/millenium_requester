/// @file
/// File › Import OpenAPI…: a wizard that reads an OpenAPI 3.0/3.1 file and writes it as a new
/// collection or as a folder of an open one.
#pragma once

#include "mr/core/collection.h"

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWizard>
#include <cstdint>
#include <memory>

class QLabel;
class QLineEdit;
class QListWidget;
class QRadioButton;

namespace mr::ui {

class CollectionSession;

/// The Import OpenAPI wizard (object name `importWizard`, title `Import OpenAPI`):
///
/// 1. **Source**: `File:` (`importFile`) and `Browse…`. Next reads and maps the file on a worker
///    thread (`mr::openapi::loadSpec` + `importSpec`); meanwhile `importStatus` reads `Reading…`,
///    Next is disabled and Cancel closes the wizard (the result is then ignored). An error stays
///    on this page in red (`importError`).
/// 2. **Preview**: `<title> (OpenAPI <version>)` (`importTitle`), `<N> requests in <M> folders`
///    (`importSummary`) and the warnings as `where: message` (`importWarnings`).
/// 3. **Destination**: `New collection in:` (`importNewCollection`) with a folder
///    (`importDestination`, default `<home>/<slug of the title>`), or `Into the open collection
///    "<name>"` (`importIntoOpen`, enabled only when a collection was given). Finish writes a new
///    collection with `storage::writeNewCollection` on a worker thread (Cancel is ignored
///    meanwhile) and emits `collectionWritten`; or imports a folder named after the title through
///    `CollectionSession::importFolder` on the UI thread (the spec's collection auth becomes the
///    folder's, so requests that inherit get it; environments are not imported) and emits
///    `folderImported`. A credential (secret) variable of the spec whose name the collection
///    already declares anywhere (its variables, an environment, a local-only current value) is
///    renamed with a `_<n>` suffix (`bearer_token_2`), and the imported auth follows, so the
///    collection's credentials are never sent to the spec's server. While `importIntoOpen` is
///    chosen, `importIntoOpenNote` lists what that leaves out: `Kept the collection's value for:
///    <names>.` (variables the collection already declares win over the spec's), `The
///    environment's value is used for: <names>.` (names an environment declares), `Renamed
///    credential variables the collection already uses: <old> to <new>.` and, when the spec has
///    servers, `The spec's servers are not added as environments; use Import as a new collection
///    to get them.`. A failure is shown in a
///    message box (`importErrorBox`) and the wizard stays open; nothing written is ever deleted.
///
/// No script is created or run.
class ImportWizard : public QWizard {
    Q_OBJECT
  public:
    /// Page ids.
    enum PageId : std::uint8_t { SourcePage = 0, PreviewPage = 1, DestinationPage = 2 };

    /// Builds the wizard; `openSession` (may be null) is offered as the import target.
    explicit ImportWizard(CollectionSession* openSession, QWidget* parent = nullptr);
    /// Destroys the wizard; a worker still running finishes into nothing.
    ~ImportWizard() override;

    ImportWizard(const ImportWizard&) = delete;
    ImportWizard& operator=(const ImportWizard&) = delete;
    ImportWizard(ImportWizard&&) = delete;
    ImportWizard& operator=(ImportWizard&&) = delete;

    /// Source: starts reading (returns false until the file is read); Destination: starts the
    /// import (returns false until it is done).
    bool validateCurrentPage() override;

    /// Closes the wizard, except while a new collection is being written. A read in progress is
    /// dropped.
    void reject() override;

  signals:
    /// A new collection was written to `dir`; the window should open it.
    void collectionWritten(QString dir);
    /// A folder was imported into `session` at `path`; `notes` repeats the Destination page's note
    /// (empty when nothing was left out).
    void folderImported(mr::ui::CollectionSession* session, mr::core::ItemPath path, QString notes);

  private:
    struct State;

    void startReading();
    void finishReading();
    void startWriting(const QString& dir);
    void finishWriting();
    bool importIntoOpen();
    void showError(const QString& text);
    [[nodiscard]] QStringList intoOpenNotes() const;
    void refreshIntoOpenNote();
    void setBusy(bool busy);

    std::unique_ptr<State> state_;
    QPointer<CollectionSession> openSession_;
    QLineEdit* file_;
    QLabel* status_;
    QLabel* error_;
    QLabel* title_;
    QLabel* summary_;
    QListWidget* warnings_;
    QRadioButton* newCollection_;
    QRadioButton* intoOpen_;
    QLineEdit* destination_;
    QLabel* writing_;
};

} // namespace mr::ui
