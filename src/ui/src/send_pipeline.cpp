#include "send_pipeline.h"

#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/core/inherit.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "mr/ui/request_controller.h"
#include "send_prepare.h"
#include "token_broker.h"

#include <QThread>
#include <QThreadPool>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui::detail {

namespace {

constexpr std::size_t kPipelineStackBytes = std::size_t{8} * 1024 * 1024;

template <class T> void append(std::vector<T>& to, std::vector<T>&& from) {
    to.insert(to.end(), std::make_move_iterator(from.begin()), std::make_move_iterator(from.end()));
}

bool isAuthorization(const std::string& name) {
    static constexpr std::string_view kName = "authorization";
    return std::ranges::equal(name, kName, [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == b;
    });
}

/// Resolves `text` into itself, adding its unresolved names to `unresolved` (each once).
void resolveField(std::string& text, const core::VariableScopes& scopes,
                  std::vector<std::string>& unresolved) {
    core::Resolved r = core::resolveVariables(text, scopes);
    for (std::string& name : r.unresolved) {
        if (std::ranges::find(unresolved, name) == unresolved.end()) {
            unresolved.push_back(std::move(name));
        }
    }
    text = std::move(r.text);
}

/// Notes in `found` the first function placeholder of `text`, unless one was found already.
void findFunction(const std::string& text, std::optional<std::string>& found) {
    if (found) {
        return;
    }
    for (const core::Placeholder& placeholder : core::findPlaceholders(text)) {
        if (core::isFunctionName(placeholder.name)) {
            found = placeholder.name;
            return;
        }
    }
}

/// The refusal for `unresolved` names (secrets among `secretNames`), or empty when there is none.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the names, then which of them are secrets
QString unresolvedRefusal(std::vector<std::string> unresolved,
                          const std::vector<std::string>& secretNames) {
    PreparedRequest names;
    for (const std::string& name : unresolved) {
        if (std::ranges::find(secretNames, name) != secretNames.end()) {
            names.missingSecrets.push_back(name);
        }
    }
    names.unresolved = std::move(unresolved);
    return refusalMessage(names);
}

} // namespace

QString oauth2FunctionsRefusal(std::string_view text) {
    return QString::fromUtf8(kOAuth2FunctionsRefusal.data(),
                             static_cast<qsizetype>(kOAuth2FunctionsRefusal.size())) +
           "{{" + QString::fromStdString(core::shownFunctionText(text)) + "}}";
}

ResolvedOAuth2 resolveOAuth2(const core::OAuth2Settings& settings,
                             const core::VariableScopes& scopes,
                             const std::vector<std::string>& secretNames, bool forLogin) {
    ResolvedOAuth2 out;
    out.settings = settings;
    std::vector<std::string> unresolved;
    resolveField(out.settings.tokenUrl, scopes, unresolved);
    resolveField(out.settings.clientId, scopes, unresolved);
    resolveField(out.settings.scope, scopes, unresolved);
    if (out.settings.grant == core::OAuth2Grant::AuthorizationCode) {
        resolveField(out.settings.authUrl, scopes, unresolved);
    }
    std::vector<std::string> secretUnresolved;
    if (forLogin) {
        resolveField(out.settings.clientSecret, scopes, unresolved);
        if (out.settings.grant == core::OAuth2Grant::AuthorizationCode) {
            resolveField(out.settings.callbackUrl, scopes, unresolved);
        }
    } else {
        resolveField(out.settings.clientSecret, scopes, secretUnresolved);
    }
    out.refusal = unresolvedRefusal(std::move(unresolved), secretNames);
    out.secretRefusal = unresolvedRefusal(std::move(secretUnresolved), secretNames);
    // Functions are never evaluated here (a token must match the same settings on every send):
    // a function placeholder in a field this resolves is refused, before anything else.
    std::optional<std::string> function;
    const bool code = settings.grant == core::OAuth2Grant::AuthorizationCode;
    findFunction(settings.tokenUrl, function);
    findFunction(settings.clientId, function);
    findFunction(settings.scope, function);
    if (code) {
        findFunction(settings.authUrl, function);
    }
    findFunction(settings.clientSecret, function);
    if (forLogin && code) {
        findFunction(settings.callbackUrl, function);
    }
    if (function) {
        out.refusal = oauth2FunctionsRefusal(*function);
    }
    return out;
}

OAuth2Step oauth2Step(const core::Request& prepared, const core::Auth& auth,
                      const core::VariableScopes& scopes, const PipelineInput& input,
                      const http::SendOptions& options, bool allowFetch,
                      const http::CancelToken& cancel) {
    OAuth2Step step;
    if (auth.kind != core::AuthKind::OAuth2 || input.tokens == nullptr ||
        std::ranges::any_of(prepared.headers, [](const core::Header& h) {
            return h.enabled && isAuthorization(h.name);
        })) {
        return step;
    }
    step.applies = true;
    // Only what matching a stored token needs must resolve here; the client secret only matters
    // for a fetch or refresh, and the callback URL only for a login.
    ResolvedOAuth2 resolved = resolveOAuth2(auth.oauth2, scopes, input.secretNames, false);
    if (!resolved.refusal.isEmpty()) {
        if (allowFetch) {
            step.error = std::move(resolved.refusal);
        }
        return step;
    }
    TokenBroker::Need need;
    need.owner = input.authOwner;
    need.ownerLabel = input.authOwnerLabel;
    need.environment = input.environmentSlug;
    need.resolved = std::move(resolved.settings);
    need.options = options;
    need.allowFetch = allowFetch;
    need.secretRefusal = std::move(resolved.secretRefusal);
    TokenBroker::Outcome outcome = input.tokens->obtain(need, cancel);
    if (outcome.token) {
        step.accessToken = std::move(outcome.token->accessToken);
    }
    step.note = std::move(outcome.note);
    step.error = std::move(outcome.error);
    return step;
}

bool addBearer(core::Request& request, const std::string& accessToken) {
    if (accessToken.find_first_of(std::string("\r\n\0", 3)) != std::string::npos) {
        return false;
    }
    core::Auth bearer;
    bearer.kind = core::AuthKind::Bearer;
    bearer.token = accessToken;
    core::applyAuth(request, bearer);
    return true;
}

QString preRequestErrorMessage(const scripting::ScriptError& error) {
    QString where = QString::fromStdString(error.origin);
    if (error.line > 0) {
        where += QString(", line %1").arg(error.line);
    }
    return QString("Pre-request script error (%1): %2")
        .arg(where, QString::fromStdString(error.message));
}

QThreadPool& pipelinePool() {
    static QThreadPool pool;
    static const bool configured = [] {
        pool.setStackSize(static_cast<uint>(kPipelineStackBytes));
        pool.setMaxThreadCount(QThread::idealThreadCount());
        return true;
    }();
    static_cast<void>(configured);
    return pool;
}

PipelineInput pipelineInput(const core::Request& request, const SendContext& context) {
    PipelineInput input;
    input.request = request;
    input.auth = context.auth;
    input.options = context.options;
    input.collectionDir = context.collectionDir;
    input.folderNames = context.folderNames;
    input.secretNames = context.secretNames;
    input.folderSecretNames = context.folderSecretNames;
    input.cookies = context.cookies;
    input.preScripts = context.preScripts;
    input.testScripts = context.testScripts;
    input.scopeValues = context.scopeValues;
    input.storedValues = context.storedValues;
    input.hasEnvironment = context.hasEnvironment;
    input.limits = context.limits;
    input.tokens = context.tokens != nullptr ? context.tokens : makeTokenBroker({});
    input.authOwner = context.authOwner;
    input.authOwnerLabel = context.authOwnerLabel;
    input.environmentSlug = context.environmentSlug;
    return input;
}

PipelineResult runPipeline(PipelineInput input, const std::shared_ptr<http::CancelToken>& token) {
    PipelineResult result;
    const scripting::CancelCheck cancelled = [token] { return token->isCancelled(); };
    core::Request request = std::move(input.request);
    core::ScopeValues scopes = std::move(input.scopeValues);
    scopes.local.clear();
    // One context for the whole send: every Timestamp of the scripts and placeholders is the same
    // instant.
    core::FunctionContext functions;
    functions.folderNames = std::move(input.folderNames);
    functions.now = std::chrono::system_clock::now();

    if (!input.preScripts.empty()) {
        scripting::PreRequestInput pre;
        pre.request = std::move(request);
        pre.scopes = std::move(scopes);
        pre.stored = input.storedValues;
        pre.hasEnvironment = input.hasEnvironment;
        pre.functions = functions;
        scripting::PreRequestOutput out =
            scripting::runPreRequest(input.preScripts, std::move(pre), input.limits, cancelled);
        append(result.console, std::move(out.run.console));
        append(result.tests, std::move(out.tests));
        append(result.edits, std::move(out.edits));
        if (out.run.error) {
            result.error = token->isCancelled() ? QString("Cancelled")
                                                : preRequestErrorMessage(*out.run.error);
            return result;
        }
        request = std::move(out.request);
        scopes = std::move(out.scopes);
    }
    if (token->isCancelled()) {
        result.error = "Cancelled";
        return result;
    }

    const core::VariableScopes resolveWith = core::toScopes(scopes);
    PreparedRequest prepared = prepareRequest(request, resolveWith, input.auth, input.options,
                                              input.collectionDir, input.secretNames, &functions);
    if (QString refusal = refusalMessage(prepared, input.folderSecretNames); !refusal.isEmpty()) {
        result.error = std::move(refusal);
        return result;
    }
    http::SendOptions sendOptions = toSendOptions(prepared.options);
    const OAuth2Step oauth2 =
        oauth2Step(prepared.request, input.auth, resolveWith, input, sendOptions, true, *token);
    result.tokenNote = oauth2.note;
    if (token->isCancelled()) {
        result.error = "Cancelled";
        return result;
    }
    if (!oauth2.error.isEmpty()) {
        result.error = oauth2.error;
        return result;
    }
    // Only the wire carries the token: everything else (test scripts' `req`, `sent`) sees the
    // header the OAuth 2.0 step added with its value masked.
    core::Request wire = prepared.request;
    if (oauth2.accessToken) {
        if (!addBearer(wire, *oauth2.accessToken)) {
            result.error = "Header \"Authorization\" contains a line break; not sent";
            return result;
        }
        addBearer(prepared.request, std::string(kMaskedToken));
    }
    sendOptions.cookies = std::move(input.cookies);
    result.sent = std::move(prepared.request);
    result.wasSent = true;
    http::SendResult sent = http::send(wire, sendOptions, *token);
    wire = {}; // drop the token as soon as it is not needed
    if (sent.error != http::ErrorKind::None || !sent.response) {
        result.error = sent.error == http::ErrorKind::Cancelled
                           ? QString("Cancelled")
                           : QString::fromStdString(sent.message);
        return result;
    }
    result.cookies = std::move(sent.cookies);

    if (!input.testScripts.empty()) {
        scripting::TestsInput tests;
        tests.sentRequest = result.sent;
        tests.response = std::move(*sent.response); // moved back out of `out` below
        tests.scopes = std::move(scopes);
        tests.stored = std::move(input.storedValues);
        tests.hasEnvironment = input.hasEnvironment;
        tests.functions = std::move(functions);
        if (input.onTestsStart) {
            input.onTestsStart(tests.response);
        }
        scripting::TestsOutput out =
            scripting::runTests(input.testScripts, std::move(tests), input.limits, cancelled);
        append(result.tests, std::move(out.results));
        append(result.console, std::move(out.console));
        append(result.edits, std::move(out.edits));
        *sent.response = std::move(out.response);
    }
    result.response = std::move(sent.response);
    return result;
}

} // namespace mr::ui::detail
