#include "collection_wiring_scripts.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/mcp/protocol.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "send_pipeline.h"
#include "tools.h"

#include <QFuture>
#include <QSettings>
#include <QtConcurrent>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace mr::mcp {

namespace {

using nlohmann::json;

const char* levelName(scripting::LogLevel level) {
    switch (level) {
    case scripting::LogLevel::Info:
        return "info";
    case scripting::LogLevel::Warn:
        return "warn";
    case scripting::LogLevel::Error:
        return "error";
    case scripting::LogLevel::Log:
        break;
    }
    return "log";
}

json consoleJson(const std::vector<scripting::ConsoleLine>& lines) {
    json out = json::array();
    for (const auto& l : lines) {
        out.push_back({{"level", levelName(l.level)}, {"text", l.text}});
    }
    return out;
}

json testsJson(const std::vector<scripting::TestResult>& tests) {
    json out = json::array();
    for (const auto& t : tests) {
        out.push_back({{"name", t.name}, {"passed", t.passed}, {"message", t.message}});
    }
    return out;
}

json errorJson(const scripting::ScriptError& e) {
    return {{"message", e.message}, {"line", e.line}};
}

/// The sample response of a tests check: `response` of the call, else 200 with `{}` as JSON.
core::Response sampleResponse(const json& args) {
    core::Response r;
    r.status = 200;
    r.reason = "OK";
    r.httpVersion = "HTTP/1.1";
    r.headers = {{.name = "Content-Type", .value = "application/json", .enabled = true}};
    r.body = "{}";
    const auto it = args.find("response");
    if (it == args.end() || !it->is_object()) {
        return r;
    }
    r.status = it->value("status", 200);
    if (it->contains("headers") && (*it)["headers"].is_object()) {
        r.headers.clear();
        for (const auto& [name, value] : (*it)["headers"].items()) {
            r.headers.push_back(
                {.name = name,
                 .value = value.is_string() ? value.get<std::string>() : value.dump(),
                 .enabled = true});
        }
    }
    if (it->contains("body")) {
        const json& body = (*it)["body"];
        r.body = body.is_string() ? body.get<std::string>() : body.dump();
    }
    return r;
}

/// Scopes holding only the call's `variables` (as the active environment); nothing from the
/// collection.
core::ScopeValues callScopes(const json& args) {
    core::ScopeValues scopes;
    scopes.environment.emplace();
    if (const auto it = args.find("variables"); it != args.end() && it->is_object()) {
        for (const auto& [name, value] : it->items()) {
            (*scopes.environment)[name] =
                value.is_string() ? value.get<std::string>() : value.dump();
        }
    }
    return scopes;
}

} // namespace

void addCheckTools(Server& server, McpContext& context) {
    server.addTool(
        {.name = "check_script",
         .description =
             "Runs a pre-request (`pre`) or test (`tests`) script in the app's sandbox, without "
             "the network and without any value of the collection: `variables` (name: value) "
             "are the only variables it sees (as env), `response` ({status, headers, body}) the "
             "sample a tests script gets (default 200 with body {}). Returns errors with line "
             "numbers, console output and test results.",
         .inputSchema = {{"type", "object"},
                         {"properties",
                          {{"kind", {{"type", "string"}, {"enum", {"pre", "tests"}}}},
                           {"text", {{"type", "string"}}},
                           {"variables", {{"type", "object"}}},
                           {"response", {{"type", "object"}}}}},
                         {"required", {"kind", "text"}}}},
        [&context](const json& args) {
            const std::string kind = args.value("kind", std::string());
            if (kind != "pre" && kind != "tests") {
                throw ToolError(R"("kind" must be "pre" or "tests")");
            }
            const std::vector<scripting::ScriptSource> scripts = {
                {.origin = kind == "pre" ? "Pre-request" : "Tests",
                 .fileName = kind == "pre" ? "check.pre.js" : "check.test.js",
                 .code = args.value("text", std::string())}};
            const scripting::ScriptLimits limits = ui::detail::scriptLimits(&context.settings());
            core::Request request;
            request.url = "https://example.invalid/";
            const core::ScopeValues scopes = callScopes(args);
            json out;
            if (kind == "pre") {
                scripting::PreRequestInput in;
                in.request = request;
                in.scopes = scopes;
                in.stored = core::ScopeValues{};
                in.hasEnvironment = true;
                const auto run = [&] {
                    return scripting::runPreRequest(scripts, std::move(in), limits,
                                                    [] { return false; });
                };
                const scripting::PreRequestOutput r =
                    QtConcurrent::run(&ui::detail::pipelinePool(), run).result();
                out = {{"ok", !r.run.error.has_value()},
                       {"console", consoleJson(r.run.console)},
                       {"tests", testsJson(r.tests)}};
                if (r.run.error) {
                    out["error"] = errorJson(*r.run.error);
                }
            } else {
                scripting::TestsInput in;
                in.sentRequest = request;
                in.response = sampleResponse(args);
                in.scopes = scopes;
                in.stored = core::ScopeValues{};
                in.hasEnvironment = true;
                const auto run = [&] {
                    return scripting::runTests(scripts, std::move(in), limits,
                                               [] { return false; });
                };
                const scripting::TestsOutput r =
                    QtConcurrent::run(&ui::detail::pipelinePool(), run).result();
                out = {{"ok", r.errors.empty()},
                       {"console", consoleJson(r.console)},
                       {"tests", testsJson(r.results)}};
                if (!r.errors.empty()) {
                    out["error"] = errorJson(r.errors.front());
                }
            }
            return ToolResult{.structured = out, .text = "", .isError = false};
        });
}

} // namespace mr::mcp
