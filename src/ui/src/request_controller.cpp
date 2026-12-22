#include "mr/ui/request_controller.h"

#include <QtConcurrent>
#include <string>
#include <utility>
#include <vector>

Q_DECLARE_METATYPE(mr::core::Response)

namespace mr::ui {

RequestController::RequestController(QObject* parent) : QObject(parent) {
    qRegisterMetaType<mr::core::Response>("mr::core::Response");
    connect(&watcher_, &QFutureWatcher<http::SendResult>::finished, this,
            &RequestController::onFinished);
}

RequestController::~RequestController() {
    if (token_) {
        token_->cancel();
    }
    // Detach first so no slot runs during destruction, then wait for the worker.
    watcher_.disconnect(this);
    watcher_.waitForFinished();
}

void RequestController::send(const core::Request& request, const core::VariableScopes& scopes) {
    if (busy_) {
        return;
    }
    std::vector<std::string> unresolved;
    core::Request resolved = core::resolveRequest(request, scopes, unresolved);
    if (!unresolved.empty()) {
        QString names;
        for (const std::string& name : unresolved) {
            names += (names.isEmpty() ? "" : ", ") + QString::fromStdString(name);
        }
        emit failed("Unresolved variable: " + names);
        return;
    }
    busy_ = true;
    token_ = std::make_shared<http::CancelToken>();
    watcher_.setFuture(QtConcurrent::run(
        [req = std::move(resolved), token = token_]() { return http::send(req, {}, *token); }));
    emit started();
}

void RequestController::cancel() {
    if (busy_ && token_) {
        token_->cancel();
    }
}

bool RequestController::isBusy() const { return busy_; }

void RequestController::onFinished() {
    http::SendResult result = watcher_.result();
    busy_ = false;
    token_.reset();
    if (result.error == http::ErrorKind::None && result.response) {
        emit finished(std::move(*result.response));
    } else if (result.error == http::ErrorKind::Cancelled) {
        emit failed("Cancelled");
    } else {
        emit failed(QString::fromStdString(result.message));
    }
}

} // namespace mr::ui
