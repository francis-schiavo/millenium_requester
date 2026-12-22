#include "send_pipeline.h"

#include "mr/ui/request_controller.h"
#include "send_prepare.h"

#include <QThread>
#include <QThreadPool>
#include <cstddef>
#include <utility>

namespace mr::ui::detail {

namespace {

constexpr std::size_t kPipelineStackBytes = std::size_t{8} * 1024 * 1024;

template <class T> void append(std::vector<T>& to, std::vector<T>&& from) {
    to.insert(to.end(), std::make_move_iterator(from.begin()), std::make_move_iterator(from.end()));
}

} // namespace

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
    input.secretNames = context.secretNames;
    input.cookies = context.cookies;
    input.preScripts = context.preScripts;
    input.testScripts = context.testScripts;
    input.scopeValues = context.scopeValues;
    input.storedValues = context.storedValues;
    input.hasEnvironment = context.hasEnvironment;
    input.limits = context.limits;
    return input;
}

PipelineResult runPipeline(PipelineInput input, const std::shared_ptr<http::CancelToken>& token) {
    PipelineResult result;
    const scripting::CancelCheck cancelled = [token] { return token->isCancelled(); };
    core::Request request = std::move(input.request);
    core::ScopeValues scopes = std::move(input.scopeValues);
    scopes.local.clear();

    if (!input.preScripts.empty()) {
        scripting::PreRequestInput pre;
        pre.request = std::move(request);
        pre.scopes = std::move(scopes);
        pre.stored = input.storedValues;
        pre.hasEnvironment = input.hasEnvironment;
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

    PreparedRequest prepared =
        prepareRequest(request, core::toScopes(scopes), input.auth, input.options,
                       input.collectionDir, input.secretNames);
    if (QString refusal = refusalMessage(prepared); !refusal.isEmpty()) {
        result.error = std::move(refusal);
        return result;
    }
    http::SendOptions sendOptions = toSendOptions(prepared.options);
    sendOptions.cookies = std::move(input.cookies);
    result.sent = std::move(prepared.request);
    result.wasSent = true;
    http::SendResult sent = http::send(result.sent, sendOptions, *token);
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
        tests.response = *sent.response; // a copy: the script input is consumed
        tests.scopes = std::move(scopes);
        tests.stored = std::move(input.storedValues);
        tests.hasEnvironment = input.hasEnvironment;
        scripting::TestsOutput out =
            scripting::runTests(input.testScripts, std::move(tests), input.limits, cancelled);
        append(result.tests, std::move(out.results));
        append(result.console, std::move(out.console));
        append(result.edits, std::move(out.edits));
    }
    result.response = std::move(sent.response);
    return result;
}

} // namespace mr::ui::detail
