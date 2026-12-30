#include "mr/ui/request_controller.h"

#include "mr/core/cookies.h"
#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/core/model.h"
#include "mr/http/client.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "send_pipeline.h"
#include "send_prepare.h"

#include <QFutureWatcher>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QtConcurrent>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

RequestController::RequestController(QObject* parent)
    : QObject(parent), watcher_(std::make_unique<QFutureWatcher<detail::PipelineResult>>()) {
    qRegisterMetaType<mr::core::Response>("mr::core::Response");
    qRegisterMetaType<std::vector<mr::core::Cookie>>("std::vector<mr::core::Cookie>");
    qRegisterMetaType<std::vector<mr::scripting::TestResult>>(
        "std::vector<mr::scripting::TestResult>");
    qRegisterMetaType<std::vector<mr::scripting::ConsoleLine>>(
        "std::vector<mr::scripting::ConsoleLine>");
    connect(watcher_.get(), &QFutureWatcher<detail::PipelineResult>::finished, this,
            &RequestController::onFinished);
}

RequestController::~RequestController() { settle(); }

void RequestController::settle() {
    if (!busy_) {
        return;
    }
    if (token_) {
        token_->cancel();
    }
    // Detach first so no slot runs meanwhile, then wait for the worker.
    watcher_->disconnect(this);
    watcher_->waitForFinished();
    busy_ = false;
    token_.reset();
    // A send that ends early (its tab or window closed) does not lose what its scripts set: the
    // edits still go to the collection they were bound to (a closed collection has dropped its
    // own handle). Nothing else is delivered.
    if (const auto apply = std::exchange(applyEdits_, {}); apply) {
        apply(watcher_->result().edits);
    }
}

void RequestController::send(const core::Request& request, const SendContext& context) {
    if (busy_) {
        return;
    }
    if (context.preScripts.empty()) {
        // Nothing can change the variables before the request is prepared: refuse at once. The
        // function values made here are dropped; the send makes its own with its own instant.
        core::FunctionContext functions;
        functions.folderNames = context.folderNames;
        functions.now = std::chrono::system_clock::now();
        const detail::PreparedRequest prepared = detail::prepareRequest(
            request, core::toScopes(context.scopeValues), context.auth, context.options,
            context.collectionDir, context.secretNames, &functions);
        if (const QString refusal = detail::refusalMessage(prepared, context.folderSecretNames);
            !refusal.isEmpty()) {
            lastWasSent_ = false;
            emit testsFinished({});
            emit consoleOutput({});
            emit failed(refusal);
            return;
        }
    }
    busy_ = true;
    applyEdits_ = context.applyEdits;
    token_ = std::make_shared<http::CancelToken>();
    watcher_->setFuture(
        QtConcurrent::run(&detail::pipelinePool(), [input = detail::pipelineInput(request, context),
                                                    token = token_]() mutable {
            return detail::runPipeline(std::move(input), token);
        }));
    emit started();
}

void RequestController::cancel() {
    if (busy_ && token_) {
        token_->cancel();
    }
}

bool RequestController::isBusy() const { return busy_; }

void RequestController::onFinished() {
    detail::PipelineResult result = watcher_->result();
    busy_ = false;
    token_.reset();
    lastWasSent_ = result.wasSent;
    // Edits first, so whatever reacts to the result already sees the new values.
    if (const auto apply = std::exchange(applyEdits_, {}); apply) {
        if (std::string problem = apply(std::move(result.edits)); !problem.empty()) {
            result.console.push_back({.level = scripting::LogLevel::Error,
                                      .text = std::move(problem),
                                      .origin = "Variables"});
        }
    }
    emit testsFinished(std::move(result.tests));
    emit consoleOutput(std::move(result.console));
    emit tokenNoted(result.tokenNote);
    if (result.response) {
        emit cookiesReceived(std::move(result.cookies));
        emit finished(std::move(*result.response));
    } else {
        emit failed(result.error);
    }
}

} // namespace mr::ui
