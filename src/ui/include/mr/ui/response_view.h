/// @file
/// The response of a request: status, timings, size, HTTP version, body views and headers.
#pragma once

#include "mr/core/model.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"

#include <QFutureWatcher>
#include <QImage>
#include <QList>
#include <QWidget>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTabWidget;

namespace mr::ui {

class CodeEditor;
class PreparedDocument;
class ConsoleView;
class TestResultsView;

/// Shows one response. Tabs `Response` (body) and `Headers (n)`; at the right of the tab row the
/// OAuth 2.0 token note (`tokenNoteLabel`), the coloured status (`statusLabel`), the total time
/// with the phases in its tooltip (`timeLabel`), the size (`sizeLabel`) and the HTTP version
/// (`versionLabel`).
///
/// The body is shown as Pretty (JSON), Raw, Hex (the first 64 KiB) or Image (`image/*`),
/// chosen in `bodyModeCombo`; JSON starts as Pretty, binary as Hex, images as Image. A body above
/// the highlight limit is shown raw and unhighlighted until the user presses
/// `forceHighlightButton` and answers its question with yes. At most 8 MiB of text go into the
/// editor, cut at a character boundary; lines are wrapped for display above 256 KB. Decoding
/// images and pretty-printing a body above 256 KB run on a worker thread.
class ResponseView : public QWidget {
    Q_OBJECT
  public:
    /// Creates an empty view.
    explicit ResponseView(QWidget* parent = nullptr);

    /// Waits for no worker: results of a running decode or format are dropped.
    ~ResponseView() override;

    /// Shows `response` (copied), replacing whatever was shown. Emits `statusMessage` when the
    /// response was truncated.
    void showResponse(const core::Response& response);

    /// Re-renders the shown response when the highlight limit changed since it was shown (the
    /// body mode goes back to its default). Does nothing otherwise.
    void refreshLimit();

    /// Shows `message` in the body area instead of a response and clears status, timings and
    /// headers.
    void showError(const QString& message);

    /// Shows the `test()` results in the Test Results tab (`testResultsView`; its label counts
    /// passed/total). Independent of the response: the results of a send that failed show too.
    void showTests(const std::vector<scripting::TestResult>& results);

    /// Shows the script console lines in the Console tab (`consoleView`).
    void showConsole(const std::vector<scripting::ConsoleLine>& lines);

    /// Back to the empty state (the test results and the console too).
    void clear();

    /// Shows `note` (`Fetched a new access token`, `Refreshed the access token`; empty hides
    /// it) in `tokenNoteLabel`, left of the status. Cleared by `showError` and `clear`.
    void showTokenNote(const QString& note);

    /// Replaces the question Highlight anyway asks before it highlights a body above the limit
    /// (`Highlighting <size> may pause the app for a few seconds. Highlight anyway?`): `ask`
    /// gets the question and returns true for yes. Without a call, a `QMessageBox::question`
    /// asks. A test seam.
    void setHighlightConfirmation(std::function<bool(const QString& question)> ask);

  signals:
    /// A message for the status bar ("Response truncated at 200 MB").
    void statusMessage(QString message);

  private:
    enum class Mode : std::uint8_t { Pretty, Raw, Hex, Image };

    /// The pretty form made on a worker, ready for the editor.
    struct PrettyText {
        /// False when the body could not be formatted (too large or not JSON).
        bool formatted = false;
        /// The pretty text, long lines wrapped for display, as a document built where the text
        /// was formatted.
        std::shared_ptr<PreparedDocument> document;
        /// Blocks that start at a display-only newline.
        QList<int> continuationBlocks;
    };

    void buildModes();
    void render();
    void renderImage();
    void showModeNote(const QStringList& notes);
    void onModeChanged();
    void forceHighlight();
    void onImageDecoded();
    void onPrettyDone();
    void showRawBody(QStringList& notes);
    void showPretty(const PrettyText& pretty);
    void fillHeaders(const std::vector<core::Header>& headers);
    void resetLabels();
    [[nodiscard]] Mode currentMode() const;
    [[nodiscard]] bool prettyAvailable() const;

    std::shared_ptr<const core::Response> response_;
    std::function<bool(const QString&)> confirmHighlight_;
    bool binary_ = false;
    bool json_ = false;
    bool image_ = false;
    bool forced_ = false;
    bool imageFailed_ = false;
    std::size_t shownLimit_ = 0;
    QImage decoded_;
    QTabWidget* tabs_;
    QLabel* tokenNoteLabel_;
    QLabel* statusLabel_;
    QLabel* timeLabel_;
    QLabel* sizeLabel_;
    QLabel* versionLabel_;
    QComboBox* modeCombo_;
    QPushButton* forceButton_;
    QLabel* noteLabel_;
    QStackedWidget* stack_;
    CodeEditor* editor_;
    QLabel* imageLabel_;
    QTableWidget* headersTable_;
    TestResultsView* testsView_;
    ConsoleView* consoleView_;
    QFutureWatcher<QImage> imageWatcher_;
    QFutureWatcher<PrettyText> prettyWatcher_;
};

} // namespace mr::ui
