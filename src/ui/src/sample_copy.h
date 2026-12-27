/// @file
/// Internal: File › Open Sample Collection: copies the sample collection bundled as Qt resources
/// (`:/samples/collection`) into a folder the user chose.
#pragma once

#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>
#include <optional>

class QWidget;

namespace mr::ui::detail {

/// The refusal for a target folder that is not empty (or is a file).
inline constexpr const char* kSamplesNeedEmptyFolder = "Choose an empty folder for the samples";

/// The refusal for a target that holds only `.samples-<random>` staging directories left by an
/// earlier attempt; `%1` is the first one's name.
inline constexpr const char* kSamplesLeftoverHint =
    "Choose an empty folder for the samples (it holds %1 from an earlier attempt; delete it first)";

/// The result of a copy stopped through its `cancel` flag (the window closed meanwhile).
inline constexpr const char* kSamplesCopyCancelled = "Could not copy the samples: cancelled";

/// The most time, in milliseconds, spent retrying refused moves in one `copySamples`.
inline constexpr int kSampleMoveRetryMs = 1000;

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
/// directory is renamed to `targetDir` (a new one); a move the file system refuses (as Windows
/// does while a scanner has a file open) is retried, for at most `kSampleMoveRetryMs` across all
/// moves. On any failure only what the copy wrote is removed: the bundle's files below the
/// entries already moved in and below the staging directory, then those directories bottom-up if
/// they are empty; anything else (a file someone put there meanwhile) stays. A target whose only
/// entries are staging directories of an earlier attempt is refused with
/// `kSamplesLeftoverHint`. When `cancel` (may be null) becomes true, the copy stops before its
/// next file or move and removes what it wrote, as on a failure (`kSamplesCopyCancelled`).
/// Returns the error text (`Could not copy the samples: ...` or a refusal), or nothing on success.
/// Any thread (File › Open Sample Collection runs it on a worker thread).
std::optional<QString> copySamples(const QString& targetDir,
                                   const std::atomic<bool>* cancel = nullptr);

/// Test hook: makes the `nth` move of the next `copySamples` calls fail (1 = the first move;
/// 0 = none, the default), after calling `beforeFailing` (may be empty). Process-wide.
void setSampleMoveFailureForTesting(int nth, std::function<void()> beforeFailing = {});

/// Test hook: makes the copy wait `ms` milliseconds before each file it writes (0, the default,
/// for none), so a test can watch a slow copy. Process-wide.
void setSampleCopyDelayForTesting(int ms);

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
