/// @file
/// Internal: File › Open Sample Collection: copies the sample collection bundled as Qt resources
/// (`:/samples/collection`) into a folder the user chose.
#pragma once

#include <QString>
#include <QStringList>
#include <functional>
#include <optional>

class QWidget;

namespace mr::ui::detail {

/// The refusal for a target folder that is not empty (or is a file).
inline constexpr const char* kSamplesNeedEmptyFolder = "Choose an empty folder for the samples";

/// The resource directory of the bundled sample collection.
inline constexpr const char* kSamplesResourceDir = ":/samples/collection";

/// The slug of the sample environment that is active after the copy (`Mock server`).
inline constexpr const char* kSamplesEnvironment = "mock-server";

/// The bundled sample files, relative to `kSamplesResourceDir` with `/` separators, sorted.
QStringList sampleFiles();

/// Copies the bundled sample collection into `targetDir`, which must not exist or be an empty
/// directory (else `Choose an empty folder for the samples`, nothing written). The files are
/// written byte-identical to the bundle into a new staging directory with normal permissions:
/// inside an existing empty `targetDir` (`.samples-<random>`; nothing outside it is touched, and
/// the folder itself is never removed or replaced), else beside it (`.<name>-samples-<random>`).
/// Then each top-level entry is moved into `targetDir` (an existing one), or the staging
/// directory is renamed to `targetDir` (a new one); each move is retried for a short while (under
/// a second in all) when the file system refuses it, as Windows does while a scanner has a file
/// open. On any failure the entries already moved in and the staging directory are removed, so
/// `targetDir` is left as it was. Returns the error text (`Could not copy the samples: ...`), or
/// nothing on success. UI thread or any thread.
std::optional<QString> copySamples(const QString& targetDir);

/// Test hook: makes the `nth` move of the next `copySamples` calls fail (1 = the first move;
/// 0 = none, the default). Process-wide.
void setSampleMoveFailureForTesting(int nth);

/// Asks for the folder File › Open Sample Collection copies into; returns an empty string when
/// the user cancels. `parent` parents the dialog.
using SampleFolderChooser = std::function<QString(QWidget* parent)>;

/// Replaces the folder dialog of File › Open Sample Collection, process-wide (tests use it so no
/// dialog opens). An empty function restores the default, `QFileDialog::getExistingDirectory`.
/// UI thread.
void setSampleFolderChooser(SampleFolderChooser chooser);

/// Asks for the target folder with the chooser `setSampleFolderChooser` set. UI thread.
QString chooseSampleFolder(QWidget* parent);

} // namespace mr::ui::detail
