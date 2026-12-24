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
/// written into a new temporary sibling directory (`.<name>-samples-XXXXXX`), byte-identical to
/// the bundle, which is then renamed to `targetDir`; on any failure the temporary directory is
/// removed and an empty `targetDir` that existed before is left in place, so no partial
/// collection remains. Returns the error text, or nothing on success. UI thread or any thread.
std::optional<QString> copySamples(const QString& targetDir);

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
