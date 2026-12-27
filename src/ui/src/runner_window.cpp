#include "mr/ui/runner_window.h"

#include "manual_window.h"
#include "mr/core/collection.h"
#include "mr/core/cookies.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/request_controller.h"
#include "run_plan.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

enum Column : std::uint8_t { ColRequest, ColStatus, ColTime, ColTests, ColMessage, ColCount };

const QString kDash = QString::fromUtf8("\xE2\x80\x94");

QString milliseconds(std::chrono::microseconds total) {
    return QString("%1 ms").arg(
        std::chrono::duration_cast<std::chrono::milliseconds>(total).count());
}

/// The save problem the pipeline reported as a console line, or empty.
QString variablesProblem(const std::vector<scripting::ConsoleLine>& lines) {
    for (const scripting::ConsoleLine& line : lines) {
        if (line.origin == "Variables" && line.level == scripting::LogLevel::Error) {
            return QString::fromStdString(line.text);
        }
    }
    return {};
}

} // namespace

RunnerWindow::RunnerWindow(CollectionSession* session, core::ItemPath folder,
                           ContextProvider provider, QWidget* parent)
    : QWidget(parent, Qt::Window), session_(session), folder_(std::move(folder)),
      provider_(std::move(provider)), controller_(this) {
    setHelpTopic(this, QStringLiteral("07-run-folder.md"));
    setObjectName("runnerWindow");
    setAttribute(Qt::WA_DeleteOnClose);
    resize(760, 460);
    auto* layout = new QVBoxLayout(this);
    results_ = new QTreeWidget;
    results_->setObjectName("runResults");
    results_->setColumnCount(ColCount);
    results_->setHeaderLabels({"Request", "Status", "Time", "Tests", "Message"});
    results_->setRootIsDecorated(true);
    results_->header()->setSectionResizeMode(ColRequest, QHeaderView::ResizeToContents);
    results_->header()->setStretchLastSection(true);
    layout->addWidget(results_, 1);
    summary_ = new QLabel;
    summary_->setObjectName("runSummary");
    layout->addWidget(summary_);
    auto* buttons = new QHBoxLayout;
    stopButton_ = new QPushButton("&Stop");
    stopButton_->setObjectName("stopButton");
    againButton_ = new QPushButton("Run &Again");
    againButton_->setObjectName("runAgainButton");
    auto* close = new QPushButton("Close");
    close->setObjectName("closeButton");
    buttons->addWidget(stopButton_);
    buttons->addWidget(againButton_);
    buttons->addStretch(1);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(stopButton_, &QPushButton::clicked, this, &RunnerWindow::stop);
    connect(againButton_, &QPushButton::clicked, this, &RunnerWindow::start);
    connect(close, &QPushButton::clicked, this, &QWidget::close);

    connect(&controller_, &RequestController::testsFinished, this,
            [this](std::vector<scripting::TestResult> r) { tests_ = std::move(r); });
    connect(&controller_, &RequestController::consoleOutput, this,
            [this](std::vector<scripting::ConsoleLine> lines) { console_ = std::move(lines); });
    connect(&controller_, &RequestController::cookiesReceived, this,
            [this](const std::vector<core::Cookie>& jar) {
                if (storeCookies_) {
                    storeCookies_(jar);
                }
            });
    connect(&controller_, &RequestController::tokenNoted, this,
            [this](const QString& note) { tokenNote_ = note; });
    connect(&controller_, &RequestController::finished, this, &RunnerWindow::onFinished);
    if (session_ != nullptr) {
        connect(session_, &CollectionSession::itemMoved, this, &RunnerWindow::onItemMoved);
    }
    connect(&controller_, &RequestController::failed, this, &RunnerWindow::onFailed);
    start();
}

RunnerWindow::~RunnerWindow() { controller_.cancel(); }

void RunnerWindow::closeEvent(QCloseEvent* event) {
    if (running_) {
        stop();
    }
    event->accept();
}

QString RunnerWindow::environmentName() const {
    if (session_ == nullptr || !env_) {
        return "No environment";
    }
    for (const core::Environment& e : session_->collection().environments) {
        if (e.slug == *env_) {
            return QString::fromStdString(e.name);
        }
    }
    return QString::fromStdString(*env_);
}

void RunnerWindow::runFolder(core::ItemPath folder) {
    if (!running_) {
        folder_ = std::move(folder);
        start();
    }
}

void RunnerWindow::start() {
    if (running_ || session_ == nullptr) {
        return;
    }
    const core::Folder* folder = core::findFolder(session_->collection(), folder_);
    if (folder == nullptr) {
        summary_->setText("The folder no longer exists");
        return;
    }
    env_ = session_->activeEnvironment();
    const QString name = folder_.empty() ? QString::fromStdString(session_->collection().name)
                                         : QString::fromStdString(folder->name);
    setWindowTitle(QString::fromUtf8("Run: %1 \xE2\x80\x94 %2").arg(name, environmentName()));
    results_->clear();
    rows_.clear();
    states_.clear();
    plan_ = detail::runOrder(*folder, folder_);
    for (const core::ItemPath& path : plan_) {
        const core::RequestItem* item = core::findRequest(session_->collection(), path);
        auto* row = new QTreeWidgetItem(results_);
        row->setText(ColRequest, item != nullptr ? QString::fromStdString(item->request.method +
                                                                          "  " + item->name)
                                                 : QString::fromStdString(path.back()));
        row->setText(ColStatus, "Waiting");
        row->setText(ColTime, kDash);
        row->setText(ColTests, kDash);
        rows_.push_back(row);
        states_.push_back(RowState::Waiting);
    }
    index_ = 0;
    passed_ = total_ = errors_ = 0;
    stopped_ = false;
    running_ = true;
    stopButton_->setEnabled(true);
    againButton_->setEnabled(false);
    updateSummary();
    QTimer::singleShot(0, this, &RunnerWindow::step);
}

void RunnerWindow::onItemMoved(const core::ItemPath& from, const core::ItemPath& to) {
    const auto remap = [&](core::ItemPath& path) {
        if (path.size() < from.size() || !std::equal(from.begin(), from.end(), path.begin())) {
            return false;
        }
        path.erase(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(from.size()));
        path.insert(path.begin(), to.begin(), to.end());
        return true;
    };
    if (remap(folder_) && session_ != nullptr) {
        const core::Folder* folder = core::findFolder(session_->collection(), folder_);
        if (folder != nullptr) {
            setWindowTitle(QString::fromUtf8("Run: %1 \xE2\x80\x94 %2")
                               .arg(QString::fromStdString(folder->name), environmentName()));
        }
    }
    for (std::size_t i = 0; i < plan_.size(); ++i) {
        if (!remap(plan_[i]) || session_ == nullptr || i < index_ || i >= rows_.size()) {
            continue;
        }
        // Rows still waiting show the item's current name.
        const core::RequestItem* item = core::findRequest(session_->collection(), plan_[i]);
        if (item != nullptr) {
            rows_[i]->setText(ColRequest,
                              QString::fromStdString(item->request.method + "  " + item->name));
        }
    }
}

void RunnerWindow::step() {
    if (!running_) {
        return;
    }
    if (stopped_ || session_ == nullptr || index_ >= plan_.size()) {
        endRun();
        return;
    }
    QTreeWidgetItem* row = rows_[index_];
    states_[index_] = RowState::Running;
    row->setText(ColStatus, "Running");
    // What the previous request left must not land on this row, even one that does not run.
    tests_.clear();
    console_.clear();
    tokenNote_.clear();
    const core::RequestItem* item = core::findRequest(session_->collection(), plan_[index_]);
    if (item == nullptr) {
        finishRow("Error", kDash, "The request no longer exists");
        ++errors_;
        settle(RowState::Done);
        return;
    }
    SendContext context = provider_(plan_[index_], *item, env_);
    storeCookies_ = context.storeCookies;
    controller_.send(item->request, context);
}

void RunnerWindow::finishRow(const QString& status, const QString& time, const QString& message) {
    QTreeWidgetItem* row = rows_[index_];
    row->setText(ColStatus, status);
    row->setText(ColTime, time);
    row->setText(ColMessage, message);
    // How the request got its OAuth 2.0 token, when it needed a new one: on the whole row.
    for (int column = 0; column < results_->columnCount(); ++column) {
        row->setToolTip(column, tokenNote_);
    }
}

void RunnerWindow::settle(RowState state) {
    states_[index_] = state;
    ++index_;
    updateSummary();
    QTimer::singleShot(0, this, &RunnerWindow::step);
}

int RunnerWindow::addTests(QTreeWidgetItem* row) {
    int passed = 0;
    for (const scripting::TestResult& t : tests_) {
        auto* child = new QTreeWidgetItem(row);
        child->setText(ColRequest, QString::fromUtf8(t.passed ? "\xE2\x9C\x93 " : "\xE2\x9C\x97 ") +
                                       QString::fromStdString(t.name));
        child->setText(ColMessage, QString::fromStdString(t.message));
        passed += t.passed ? 1 : 0;
    }
    passed_ += passed;
    total_ += static_cast<int>(tests_.size());
    return passed;
}

void RunnerWindow::onFinished(const core::Response& response) {
    QTreeWidgetItem* row = rows_[index_];
    bool scriptCancelled = false;
    if (stopped_) {
        // A script stopped by Stop comes back as a failed `Script error` result.
        for (const scripting::TestResult& t : tests_) {
            scriptCancelled = scriptCancelled ||
                              (!t.passed && t.name == "Script error" && t.message == "Cancelled");
        }
    }
    if (scriptCancelled) {
        finishRow("Cancelled", kDash, "");
        settle(RowState::Cancelled);
        return;
    }
    const int passed = addTests(row);
    finishRow(QString("%1 %2")
                  .arg(response.status)
                  .arg(QString::fromStdString(response.reason))
                  .trimmed(),
              milliseconds(response.timings.total), variablesProblem(console_));
    row->setText(ColTests, QString("%1/%2").arg(passed).arg(tests_.size()));
    row->setExpanded(passed != static_cast<int>(tests_.size()));
    settle(RowState::Done);
}

void RunnerWindow::onFailed(const QString& message) {
    if (message == "Cancelled") {
        finishRow("Cancelled", kDash, "");
        settle(RowState::Cancelled);
        return;
    }
    QString text = message;
    if (const QString problem = variablesProblem(console_); !problem.isEmpty()) {
        text += "; " + problem;
    }
    finishRow("Error", kDash, text);
    // Tests of a pre-request script that ran before the failure still count.
    addTests(rows_[index_]);
    ++errors_;
    settle(RowState::Done);
}

void RunnerWindow::stop() {
    if (!running_) {
        return;
    }
    stopped_ = true;
    controller_.cancel();
}

void RunnerWindow::endRun() {
    for (std::size_t i = index_; i < rows_.size(); ++i) {
        states_[i] = RowState::NotRun;
        rows_[i]->setText(ColStatus, "Not run");
    }
    running_ = false;
    stopButton_->setEnabled(false);
    againButton_->setEnabled(true);
    updateSummary();
}

void RunnerWindow::updateSummary() {
    QString text = QString("%1 %5, %2/%3 tests passed, %4 %6")
                       .arg(plan_.size())
                       .arg(passed_)
                       .arg(total_)
                       .arg(errors_)
                       .arg(plan_.size() == 1 ? "request" : "requests")
                       .arg(errors_ == 1 ? "error" : "errors");
    int notRun = 0;
    for (const RowState s : states_) {
        notRun += s == RowState::NotRun ? 1 : 0;
    }
    if (notRun > 0) {
        text += QString(", %1 not run").arg(notRun);
    }
    summary_->setText(text);
}

} // namespace mr::ui
