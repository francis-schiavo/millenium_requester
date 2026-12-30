/// @file
/// Runs HTTP requests off the UI thread and reports results on it.
#pragma once

#include "mr/core/cookies.h"
#include "mr/core/environment.h"
#include "mr/core/history.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"

#include <QFutureWatcher>
#include <QObject>
#include <QString>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mr::ui {

namespace detail {
struct PipelineResult;
class TokenBroker;
} // namespace detail

/// What applies to a request besides its own fields: the auth and options it inherits, the
/// collection folder its relative file paths are relative to, the variables, the scripts around
/// it and where their variable edits go. Captured when Send or Copy as curl is pressed.
struct SendContext {
    /// The effective auth (`core::effectiveAuth`); `Inherit` is treated as none.
    core::Auth auth;
    /// The effective options (`core::effectiveOptions`); unset fields get the defaults.
    core::Options options;
    /// Collection folder for relative file paths; empty for scratch requests (paths used as given).
    QString collectionDir;
    /// What `ParentDir` sees: tree display names from the folder holding the request up to the
    /// collection name (last); empty for scratch and History tabs.
    std::vector<std::string> folderNames;
    /// The effective values of every scope (active environment, collection, globals; `local`
    /// empty), captured when Send or Copy as curl was pressed; later changes do not affect a
    /// request in flight. Send resolves with `core::toScopes` of these values after the
    /// pre-request scripts, Copy as curl with `core::toScopes(scopeValues)`.
    core::ScopeValues scopeValues;
    /// The stored values only (no current values, secrets absent): what a script's `unset` falls
    /// back to.
    core::ScopeValues storedValues;
    /// True when an environment is active (`env.set` throws otherwise).
    bool hasEnvironment = false;
    /// Pre-request scripts in run order: collection, folders outermost first, request. Empty for
    /// none.
    std::vector<scripting::ScriptSource> preScripts;
    /// Test scripts in the same order.
    std::vector<scripting::ScriptSource> testScripts;
    /// Time and memory limit per script (`scripts/timeLimitMs`, `scripts/memoryLimitMb`).
    scripting::ScriptLimits limits;
    /// Secret variables declared in some scope that have no value on this machine.
    std::vector<std::string> secretNames;
    /// The part of `secretNames` declared by a folder above the request.
    std::vector<std::string> folderSecretNames;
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
    /// Called once on the UI thread when a send that started ends (response, error or cancel),
    /// before the result signals, with every variable edit the scripts made, in order. Bound when
    /// Send is pressed to that moment's collection and environment. Returns why saving failed
    /// (empty when it worked): the controller adds it to the console as an `[error]` line with
    /// origin `Variables`. Empty function: edits are dropped.
    std::function<std::string(std::vector<core::VariableEdit>)> applyEdits;
    /// The OAuth 2.0 tokens of the collection (or of the scratch tabs); used when the effective
    /// auth is OAuth 2.0. Null: a memory-only broker is made for the one send.
    std::shared_ptr<detail::TokenBroker> tokens;
    /// `core::ownerKey` of the item whose auth applies (`core::effectiveAuthSource`).
    std::string authOwner;
    /// That item for messages: `collection`, `folder "<name>"` or `request`.
    std::string authOwnerLabel = "request";
    /// The environment active when Send was pressed (`""` for none): a token fetched for this
    /// send is saved under it, even if the environment is switched meanwhile.
    std::string environmentSlug;
};

/// Runs scripts, resolves variables and sends one request at a time on a worker thread and delivers
/// the outcome as signals on the thread that owns the controller. Never blocks that thread, except
/// in the destructor, which cancels and waits for a request still in flight.
class RequestController : public QObject {
    Q_OBJECT
  public:
    /// Creates an idle controller.
    explicit RequestController(QObject* parent = nullptr);

    /// Calls `settle()`.
    ~RequestController() override;

    /// Cancels the request in flight, waits for its worker to finish and applies the variable
    /// edits its scripts made (`SendContext::applyEdits`); nothing else is delivered (no signal).
    /// Does nothing when idle. For teardown only: the controller must not be used afterwards
    /// (no result of that send is ever delivered, so a caller would wait for one).
    void settle();

    RequestController(const RequestController&) = delete;
    RequestController& operator=(const RequestController&) = delete;

    /// Sends `request` with `context`. Without pre-request scripts the request is prepared first
    /// (`detail::prepareRequest` with `core::toScopes(context.scopeValues)`): an unresolved
    /// variable or a missing secret emits `failed` with `detail::refusalMessage` at once and
    /// nothing starts. Otherwise emits `started()` and runs `detail::runPipeline` (pre-request
    /// scripts, preparation, refusal check, `http::send`, test scripts) on a worker thread of
    /// `detail::pipelinePool`. When it ends: `context.applyEdits`, `testsFinished`,
    /// `consoleOutput`, `tokenNoted`, `cookiesReceived` (with a response), then `finished` or
    /// `failed`. Ignored while busy.
    void send(const core::Request& request, const SendContext& context);

    /// Cancels the request in flight, if any; `failed` is then emitted with "Cancelled".
    void cancel();

    /// True from `started()` until `finished` or `failed` has been emitted.
    [[nodiscard]] bool isBusy() const;

    /// True when the last send that ended reached `http::send` (false when a refusal, a
    /// pre-request script error or a cancel during the scripts stopped it first).
    [[nodiscard]] bool lastWasSent() const { return lastWasSent_; }

  signals:
    /// A request was handed to the worker thread.
    void started();
    /// The `test()` results of the send that ended (empty without scripts). Emitted before
    /// `finished` or `failed`.
    void testsFinished(std::vector<mr::scripting::TestResult> results);
    /// The console lines of the scripts of the send that ended (empty without scripts). Emitted
    /// before `finished` or `failed`.
    void consoleOutput(std::vector<mr::scripting::ConsoleLine> lines);
    /// The request completed; `cookies` is the jar it ended with. Emitted just before `finished`.
    void cookiesReceived(std::vector<mr::core::Cookie> cookies);
    /// `Fetched a new access token`, `Refreshed the access token` or empty: what the send did
    /// to get its OAuth 2.0 token. Emitted once per send that started, before `finished` or
    /// `failed`.
    void tokenNoted(QString note);
    /// The request completed with an HTTP response.
    void finished(mr::core::Response response);
    /// The request was not sent or did not complete; `message` is human readable.
    void failed(QString message);

  private:
    void onFinished();

    /// Held by pointer: `detail::PipelineResult` is internal (complete in the source only).
    std::unique_ptr<QFutureWatcher<detail::PipelineResult>> watcher_;
    std::shared_ptr<http::CancelToken> token_;
    std::function<std::string(std::vector<core::VariableEdit>)> applyEdits_;
    bool busy_ = false;
    bool lastWasSent_ = false;
};

} // namespace mr::ui
