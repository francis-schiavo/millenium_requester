/// @file
/// Runs HTTP requests off the UI thread and reports results on it.
#pragma once

#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"

#include <QFutureWatcher>
#include <QObject>
#include <QString>
#include <memory>

namespace mr::ui {

/// Resolves variables, sends one request at a time on a worker thread and delivers the outcome
/// as signals on the thread that owns the controller. Never blocks that thread, except in the
/// destructor, which cancels and waits for a request still in flight.
class RequestController : public QObject {
    Q_OBJECT
  public:
    /// Creates an idle controller.
    explicit RequestController(QObject* parent = nullptr);

    /// Cancels a request in flight and waits for its worker to finish.
    ~RequestController() override;

    RequestController(const RequestController&) = delete;
    RequestController& operator=(const RequestController&) = delete;

    /// Resolves `{{variables}}` in `request` using `scopes`. If names stay unresolved, emits
    /// `failed("Unresolved variable: a, b")` and sends nothing. Otherwise emits `started()` and
    /// sends in the background. Ignored while busy.
    void send(const core::Request& request, const core::VariableScopes& scopes);

    /// Cancels the request in flight, if any; `failed` is then emitted with "Cancelled".
    void cancel();

    /// True from `started()` until `finished` or `failed` has been emitted.
    [[nodiscard]] bool isBusy() const;

  signals:
    /// A request was handed to the worker thread.
    void started();
    /// The request completed with an HTTP response.
    void finished(mr::core::Response response);
    /// The request was not sent or did not complete; `message` is human readable.
    void failed(QString message);

  private:
    void onFinished();

    QFutureWatcher<http::SendResult> watcher_;
    std::shared_ptr<http::CancelToken> token_;
    bool busy_ = false;
};

} // namespace mr::ui
