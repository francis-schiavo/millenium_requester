/// @file
/// The Run Folder / Run Collection window: sends the requests of a folder one by one and lists
/// the results per request and per test.
#pragma once

#include "mr/core/collection.h"
#include "mr/ui/request_controller.h"

#include <QPointer>
#include <QString>
#include <QWidget>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QLabel;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace mr::ui {

class CollectionSession;

/// A non-modal window (object name `runnerWindow`) that runs every request below a folder (or of
/// the whole collection) through the script pipeline, one at a time, and shows one row per request
/// (`METHOD  name`, status, time, tests passed/total) with a child row per test. The environment
/// and the cookie jar are those of the collection when the run starts; after each request its
/// variable edits and cookies are applied, so the next one sees them. Errors do not stop the run;
/// `Stop` cancels the request in flight and marks the rest `Not run`. Runs are not recorded in
/// the history. Requests come from the session's model, unsaved editor edits included.
class RunnerWindow : public QWidget {
    Q_OBJECT
  public:
    /// Builds the `SendContext` of the request `item` at the given path for the given environment
    /// (see `CollectionWiring::contextFor`).
    using ContextProvider = std::function<SendContext(
        const core::ItemPath&, const core::RequestItem&, const std::optional<std::string>&)>;

    /// Opens the window for `folder` of `session` (empty path: the whole collection) and starts
    /// the run. The window deletes itself when closed; it closes itself when the session goes.
    RunnerWindow(CollectionSession* session, core::ItemPath folder, ContextProvider provider,
                 QWidget* parent = nullptr);

    /// Cancels a request in flight and waits for it.
    ~RunnerWindow() override;

    RunnerWindow(const RunnerWindow&) = delete;
    RunnerWindow& operator=(const RunnerWindow&) = delete;
    RunnerWindow(RunnerWindow&&) = delete;
    RunnerWindow& operator=(RunnerWindow&&) = delete;

    /// Starts a new run with the active environment of the collection now; ignored while running.
    void start();

    /// Points the window at `folder` and starts a run; ignored while running.
    void runFolder(core::ItemPath folder);

    /// True from the start of a run until its last row is settled.
    [[nodiscard]] bool isRunning() const { return running_; }

  protected:
    /// Stops a run in progress.
    void closeEvent(QCloseEvent* event) override;

  private:
    enum class RowState : std::uint8_t { Waiting, Running, Done, Cancelled, NotRun };

    /// Follows a move or rename: remaps the folder and every plan entry under `from` to `to`.
    void onItemMoved(const core::ItemPath& from, const core::ItemPath& to);
    void step();
    void finishRow(const QString& status, const QString& time, const QString& message);
    int addTests(QTreeWidgetItem* row);
    void onFinished(const core::Response& response);
    void onFailed(const QString& message);
    void settle(RowState state);
    void stop();
    void endRun();
    void updateSummary();
    [[nodiscard]] QString environmentName() const;

    QPointer<CollectionSession> session_;
    core::ItemPath folder_;
    ContextProvider provider_;
    RequestController controller_;
    QTreeWidget* results_;
    QLabel* summary_;
    QPushButton* stopButton_;
    QPushButton* againButton_;
    std::optional<std::string> env_;
    std::vector<core::ItemPath> plan_;
    std::vector<QTreeWidgetItem*> rows_;
    std::vector<RowState> states_;
    std::vector<scripting::TestResult> tests_;
    std::vector<scripting::ConsoleLine> console_;
    /// `Fetched a new access token` or `Refreshed the access token` for the request in flight
    /// (`RequestController::tokenNoted`); its row's tooltip.
    QString tokenNote_;
    std::vector<core::Cookie> cookies_;
    std::function<void(const std::vector<core::Cookie>&)> storeCookies_;
    std::size_t index_ = 0;
    bool running_ = false;
    bool stopped_ = false;
    int passed_ = 0;
    int total_ = 0;
    int errors_ = 0;
};

} // namespace mr::ui
