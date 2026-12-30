/// @file
/// Internal: the worker-thread pipeline of a send, shared by the request editor and the runner:
/// pre-request scripts, request preparation, `http::send`, test scripts.
#pragma once

#include "mr/core/cookies.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/http/client.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"

#include <QString>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class QThreadPool;

namespace mr::ui {

struct SendContext;

namespace detail {

class TokenBroker;

/// Everything one send needs, by value, so the worker shares nothing with the UI thread.
struct PipelineInput {
    /// The request as typed (`{{placeholders}}` unresolved).
    core::Request request;
    /// The effective auth (`Inherit` counts as none).
    core::Auth auth;
    /// The effective options.
    core::Options options;
    /// Collection folder for relative file paths; empty for scratch requests.
    QString collectionDir;
    /// Folder names for `ParentDir` (`SendContext::folderNames`); empty for scratch requests.
    std::vector<std::string> folderNames;
    /// Secret variables declared in some scope that have no value on this machine.
    std::vector<std::string> secretNames;
    /// The part of `secretNames` declared by a folder above the request.
    std::vector<std::string> folderSecretNames;
    /// The jar's cookies the transfer starts with.
    std::vector<core::Cookie> cookies;
    /// Pre-request scripts in run order (collection, folders outermost first, request).
    std::vector<scripting::ScriptSource> preScripts;
    /// Test scripts in the same order.
    std::vector<scripting::ScriptSource> testScripts;
    /// Effective values of every scope when Send was pressed (`local` empty).
    core::ScopeValues scopeValues;
    /// Stored values only (no current values, secrets absent): what `unset` falls back to.
    core::ScopeValues storedValues;
    /// True when an environment is active.
    bool hasEnvironment = false;
    /// Time and memory limit per script.
    scripting::ScriptLimits limits;
    /// The OAuth 2.0 tokens (never null after `pipelineInput`).
    std::shared_ptr<TokenBroker> tokens;
    /// `core::ownerKey` of the item whose auth applies.
    std::string authOwner;
    /// That item for messages.
    std::string authOwnerLabel;
    /// The environment active when Send was pressed (`""` for none).
    std::string environmentSlug;
    /// Test seam: called on the worker with the response the test scripts read, just before
    /// they run. Unset in the app.
    std::function<void(const core::Response&)> onTestsStart;
};

/// What a send produced.
struct PipelineResult {
    /// The response, when the request was sent and completed.
    std::optional<core::Response> response;
    /// The jar after the transfer (only with a response).
    std::vector<core::Cookie> cookies;
    /// Why there is no response: `Cancelled`, a refusal, a pre-request script error or the
    /// transfer's error. Empty with a response.
    QString error;
    /// Results of `test()` calls: pre-request ones first, then those of the test scripts
    /// (including a failed `Script error` entry for each test script that threw).
    std::vector<scripting::TestResult> tests;
    /// Console lines of every script that ran, in order.
    std::vector<scripting::ConsoleLine> console;
    /// Every current-value edit the scripts made, in order (also those made before an error or
    /// a cancel).
    std::vector<core::VariableEdit> edits;
    /// The request as it was handed to `http::send` (resolved, auth applied), except that an
    /// `Authorization` header added by the OAuth 2.0 step shows `Bearer ••••••` (`kMaskedToken`);
    /// the test scripts see this. Empty when it was not sent.
    core::Request sent;
    /// True when `http::send` was called (the request may still have failed or been cancelled).
    bool wasSent = false;
    /// `Fetched a new access token`, `Refreshed the access token` or empty.
    QString tokenNote;
};

/// What the OAuth 2.0 access token shows as everywhere but on the wire (test scripts' `req`,
/// `PipelineResult::sent`): the header reads `Authorization: Bearer ••••••`.
inline constexpr std::string_view kMaskedToken =
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

/// What the OAuth 2.0 step of a send or of Copy as curl found.
struct OAuth2Step {
    /// The access token to send as `Authorization: Bearer`; unset when there is none.
    std::optional<std::string> accessToken;
    /// `Fetched a new access token`, `Refreshed the access token` or empty.
    QString note;
    /// Why there is no token: a refusal (unresolved variable, missing secret), the token
    /// request's message, `No access token: ...` or `Cancelled`. Empty when there is a token, when
    /// the step does not apply, and for a lookup that found none.
    QString error;
    /// True when the step applies: the auth is OAuth 2.0 and the request has no enabled
    /// `Authorization` header of its own.
    bool applies = false;
};

/// The start of the refusal for a function placeholder in an OAuth 2.0 field.
inline constexpr std::string_view kOAuth2FunctionsRefusal =
    "OAuth 2.0 fields cannot use functions: ";

/// The refusal for the function placeholder `text` (without braces) in an OAuth 2.0 field:
/// `kOAuth2FunctionsRefusal` then `{{<text>}}`, `<text>` per `core::shownFunctionText`.
QString oauth2FunctionsRefusal(std::string_view text);

/// OAuth 2.0 settings with their variables resolved, and what did not resolve.
struct ResolvedOAuth2 {
    /// The settings, every field that was resolved holding its value.
    core::OAuth2Settings settings;
    /// The refusal (`refusalMessage` wording) for the token URL, client ID, scope and, for
    /// Authorization Code, the auth URL; with `forLogin` also the client secret and callback URL.
    /// Empty when they all resolved.
    QString refusal;
    /// Without `forLogin`: the refusal for the client secret alone (a fetch or refresh needs it,
    /// a valid stored token does not). Empty otherwise.
    QString secretRefusal;
};

/// Resolves the variables of `settings` with `scopes`, as a send does (`forLogin` false) or as Get
/// New Access Token does (`forLogin` true: every field it uses must resolve, the client secret and
/// the callback URL included). Unresolved names in `secretNames` get the missing-secret wording.
/// A function placeholder in any of those fields is refused first, with
/// `OAuth 2.0 fields cannot use functions: {{<text>}}` (`kOAuth2FunctionsRefusal`, `<text>` per
/// `core::shownFunctionText`); functions are never evaluated in OAuth 2.0 fields.
ResolvedOAuth2 resolveOAuth2(const core::OAuth2Settings& settings,
                             const core::VariableScopes& scopes,
                             const std::vector<std::string>& secretNames, bool forLogin);

/// The OAuth 2.0 step, run after the request was prepared: nothing when `auth` is not OAuth 2.0
/// or `prepared` (resolved) has an enabled `Authorization` header (any letter case). Else resolves
/// the token URL, client ID, scope (and the auth URL for Authorization Code) with `scopes`; an
/// unresolved one is refused with `refusalMessage`'s wording (secrets per `input.secretNames`).
/// Then asks `input.tokens` for a token (`TokenBroker::obtain`): a valid matching token is used
/// even when the client secret does not resolve; a fetch or refresh needs it.
/// @param prepared the prepared request
/// @param auth the effective auth as typed
/// @param scopes the variables to resolve the settings with (after the pre-request scripts)
/// @param input the send's broker, owner, owner label, environment and secret names
/// @param options transport options of the token request
/// @param allowFetch false for Copy as curl: lookup only, and no refusal for unresolved names
/// @param cancel stops a wait for another send's fetch and the token request
OAuth2Step oauth2Step(const core::Request& prepared, const core::Auth& auth,
                      const core::VariableScopes& scopes, const PipelineInput& input,
                      const http::SendOptions& options, bool allowFetch,
                      const http::CancelToken& cancel);

/// Adds `Authorization: Bearer <accessToken>` to `request` unless an enabled `Authorization`
/// header is already there. Returns false, adding nothing, when the token holds CR, LF or NUL.
bool addBearer(core::Request& request, const std::string& accessToken);

/// The message for a pre-request script that stopped the send:
/// `Pre-request script error (<origin>, line N): <message>` (without `, line N` when the line is
/// unknown).
QString preRequestErrorMessage(const scripting::ScriptError& error);

/// Runs one send on the calling thread, which must be a worker thread with at least 4 MiB of
/// stack (see `pipelinePool`). One `core::FunctionContext` (`input.folderNames`, the instant the
/// pipeline starts) serves the whole send: the pre-request scripts, the placeholders and the test
/// scripts. Then: the pre-request scripts (`scripting::runPreRequest`), then
/// `prepareRequest` with `core::toScopes` of the scopes after the scripts, the refusal check
/// (`refusalMessage`), the OAuth 2.0 step (`oauth2Step`; its error stops the send), `http::send`
/// and, only with a response, the test scripts
/// (`scripting::runTests`, which see the pre-request `vars`). A pre-request error or a cancel
/// stops before the request is sent. Cancelling `token` stops a script at its next interrupt
/// check and the transfer as `http::send` does.
PipelineResult runPipeline(PipelineInput input, const std::shared_ptr<http::CancelToken>& token);

/// The thread pool sends run in: 8 MiB of stack per thread (scripts need at least 4 MiB) and at
/// most `QThread::idealThreadCount()` threads.
QThreadPool& pipelinePool();

/// The pipeline input for sending `request` with `context` (scripts, scopes, limits, auth,
/// options, cookies).
PipelineInput pipelineInput(const core::Request& request, const SendContext& context);

} // namespace detail
} // namespace mr::ui
