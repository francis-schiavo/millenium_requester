/// @file
/// Runs HTTP requests off the UI thread and reports results on it.
#pragma once

#include "mr/core/cookies.h"
#include "mr/core/history.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"

#include <QFutureWatcher>
#include <QObject>
#include <QString>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mr::ui {

/// What applies to a request besides its own fields: the auth and options it inherits and the
/// collection folder its relative file paths are relative to.
struct SendContext {
    /// The effective auth (`core::effectiveAuth`); `Inherit` is treated as none.
    core::Auth auth;
    /// The effective options (`core::effectiveOptions`); unset fields get the defaults.
    core::Options options;
    /// Collection folder for relative file paths; empty for scratch requests (paths used as given).
    QString collectionDir;
    /// The variables in effect, captured when Send or Copy as curl was pressed (script-local,
    /// active environment, collection, globals); later changes do not affect a request in flight.
    core::VariableScopes scopes;
    /// Secret variables declared in some scope that have no value on this machine.
    std::vector<std::string> secretNames;
    /// The cookies of the jar for this collection and environment, captured when Send or Copy as
    /// curl was pressed; sent where they match.
    std::vector<core::Cookie> cookies;
    /// Called on the UI thread with the jar a response ended with (see `http::SendResult`), to
    /// merge it into the jar the request started from (the jar is fixed when Send is pressed, so
    /// switching the environment mid-flight does not misfile cookies). Empty: nothing is kept.
    std::function<void(const std::vector<core::Cookie>&)> storeCookies;
    /// Called on the UI thread once a request that was sent has ended (with a response, an
    /// error or a cancel), with the entry for the history: the editor fills the time, the request
    /// as typed, the response and the error; the provider's function adds where it came from
    /// (collection, item, environment) and records it. Empty: nothing is recorded.
    std::function<void(core::HistoryEntry)> recordHistory;
};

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

    /// Resolves `{{variables}}` in `request`, `effectiveAuth` and the text options (proxy URL,
    /// certificate paths) using `scopes`. If names stay unresolved, emits
    /// `failed("Unresolved variable: a, b")` and sends nothing. Otherwise adds the credentials
    /// of `effectiveAuth` (an explicit header of the same name wins), makes relative file paths
    /// absolute against `collectionDir`, maps `effectiveOptions` to transport options (the
    /// System proxy mode means libcurl's environment variables), emits `started()` and sends in the
    /// background. Ignored while busy. If an unresolved name is one of `secretNames`, emits
    /// `failed` with the secret message instead (see `detail::unresolvedMessage`). `cookies` start
    /// the transfer's cookie jar.
    void send(const core::Request& request, const core::VariableScopes& scopes,
              const core::Auth& effectiveAuth, const core::Options& effectiveOptions,
              const QString& collectionDir = {}, const std::vector<std::string>& secretNames = {},
              const std::vector<core::Cookie>& cookies = {});

    /// Cancels the request in flight, if any; `failed` is then emitted with "Cancelled".
    void cancel();

    /// True from `started()` until `finished` or `failed` has been emitted.
    [[nodiscard]] bool isBusy() const;

  signals:
    /// A request was handed to the worker thread.
    void started();
    /// The request completed; `cookies` is the jar it ended with. Emitted just before `finished`.
    void cookiesReceived(std::vector<mr::core::Cookie> cookies);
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
