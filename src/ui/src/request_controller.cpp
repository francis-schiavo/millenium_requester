#include "mr/ui/request_controller.h"

#include "mr/core/inherit.h"
#include "send_prepare.h"

#include <QtConcurrent>
#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

void RequestController::send(const core::Request& request, const core::VariableScopes& scopes,
                             const core::Auth& effectiveAuth, const core::Options& effectiveOptions,
                             const QString& collectionDir) {
    if (busy_) {
        return;
    }
    // Order: resolve the request, then its auth and options, then apply the auth.
    std::vector<std::string> unresolved;
    core::Request resolved = core::resolveRequest(request, scopes, unresolved);
    const core::Auth auth = core::resolveAuth(effectiveAuth, scopes, unresolved);
    core::Options options = effectiveOptions;
    for (std::optional<std::string>* text : {&options.proxyUrl, &options.clientCert,
                                             &options.clientKey, &options.clientKeyPassphrase}) {
        if (text->has_value()) {
            core::Resolved r = core::resolveVariables(**text, scopes);
            for (std::string& name : r.unresolved) {
                if (std::ranges::find(unresolved, name) == unresolved.end()) {
                    unresolved.push_back(std::move(name));
                }
            }
            *text = std::move(r.text);
        }
    }
    if (!unresolved.empty()) {
        QString names;
        for (const std::string& name : unresolved) {
            names += (names.isEmpty() ? "" : ", ") + QString::fromStdString(name);
        }
        emit failed("Unresolved variable: " + names);
        return;
    }
    core::applyAuth(resolved, auth);
    detail::absolutizePaths(resolved, collectionDir);
    detail::absolutizePaths(options, collectionDir);
    http::SendOptions sendOptions = detail::toSendOptions(options);
    busy_ = true;
    token_ = std::make_shared<http::CancelToken>();
    watcher_.setFuture(
        QtConcurrent::run([req = std::move(resolved), sendOptions = std::move(sendOptions),
                           token = token_]() mutable {
            // Reads the OS proxy settings only; done here because some platforms may block.
            detail::useSystemProxy(sendOptions, req.url);
            return http::send(req, sendOptions, *token);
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
