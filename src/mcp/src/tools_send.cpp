#include "collection_wiring.h"
#include "collection_wiring_scripts.h"
#include "mr/core/collection.h"
#include "mr/core/cookies.h"
#include "mr/core/environment.h"
#include "mr/core/inherit.h"
#include "mr/core/model.h"
#include "mr/http/client.h"
#include "mr/mcp/protocol.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "mr/storage/app_data.h"
#include "mr/ui/app_state.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/cookie_jars.h"
#include "mr/ui/preferences_dialog.h"
#include "mr/ui/request_controller.h"
#include "run_plan.h"
#include "send_pipeline.h"
#include "send_prepare.h"
#include "tools.h"

#include <QFuture>
#include <QSettings>
#include <QString>
#include <QtConcurrent>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::mcp {

namespace {

using nlohmann::json;

/// What an agent gets when an Authorization Code auth has no usable token: only the user can log
/// in (the MCP server opens no listener and no browser).
constexpr auto kNoUsableToken =
    "No usable OAuth 2.0 token; press Get New Access Token in the app first";

/// The app's own message for that case (`TokenBroker::obtain`), which names a button the agent
/// cannot press.
constexpr auto kAppNoTokenPrefix = "No access token: press Get New Access Token";

/// The error of `result` as the agent sees it.
std::string errorText(const ui::detail::PipelineResult& result) {
    std::string text = result.error.toStdString();
    if (text.starts_with(kAppNoTokenPrefix)) {
        return kNoUsableToken;
    }
    return text;
}

/// The most response body `send_request` returns: 256 KiB.
constexpr std::size_t kMcpBodyCap = std::size_t{256} * 1024;

void requireSendAllowed(McpContext& context) {
    context.settings().sync(); // the open app may have changed it meanwhile
    if (!context.settings().value(ui::kAllowAgentSendKey, false).toBool()) {
        throw ToolError(
            "Sending is off. Ask the user to turn on Preferences › Let AI agents send requests");
    }
}

/// The environment of the call: `environment` when given, else the one the app remembers for
/// the collection (none when that one is gone).
std::optional<std::string> environmentFor(McpContext& context, const json& args) {
    const core::Collection& c = context.session().collection();
    const auto exists = [&](const std::string& slug) {
        return std::ranges::any_of(c.environments,
                                   [&](const core::Environment& e) { return e.slug == slug; });
    };
    if (args.contains("environment") && args["environment"].is_string()) {
        std::string slug = args["environment"].get<std::string>();
        if (!exists(slug)) {
            throw ToolError("No environment \"" + slug + "\"");
        }
        return slug;
    }
    std::string remembered = ui::AppState(context.settings())
                                 .activeEnvironment(ui::CollectionWiring::key(context.directory()))
                                 .toStdString();
    if (remembered.empty() || !exists(remembered)) {
        return std::nullopt;
    }
    return remembered;
}

/// What sends read besides the collection: current values, globals and the cookie jar. A run
/// keeps one in memory so each request sees what the earlier ones set, as in the runner; it is
/// never written.
struct Overlay {
    core::LocalState local;
    core::Globals globals;
    std::vector<core::Cookie> cookies;
};

/// The overlay as on disk now.
Overlay currentOverlay(McpContext& context, const std::optional<std::string>& env) {
    ui::CollectionSession& session = context.session();
    Overlay o;
    o.local = session.localState();
    std::string globalsError;
    o.globals = storage::loadGlobals(context.paths().configDir / "globals.yaml", globalsError);
    ui::CookieJars jars(context.paths().dataDir / "cookies");
    o.cookies = jars.jarFor(ui::CollectionWiring::key(session.directory()),
                            QString::fromStdString(env.value_or("")));
    return o;
}

/// Applies the scripts' edits to `o` (memory only), as the app would save them.
void applyEdits(Overlay& o, const std::vector<core::VariableEdit>& edits,
                const std::optional<std::string>& env) {
    for (const core::VariableEdit& e : edits) {
        core::LocalValues* values = nullptr;
        switch (e.scope) {
        case core::EditScope::Collection:
            values = &o.local.collection;
            break;
        case core::EditScope::Environment:
            values = env ? &o.local.environments[*env] : nullptr;
            break;
        case core::EditScope::Folder:
            values = e.folder.empty() ? nullptr : &o.local.folders[core::folderKey(e.folder)];
            break;
        case core::EditScope::Globals:
            values = &o.globals.current;
            break;
        }
        if (values == nullptr || e.name.empty()) {
            continue;
        }
        if (e.value) {
            (*values)[e.name] = *e.value;
        } else {
            values->erase(e.name);
        }
    }
}

/// The send context of the request at `path`, as the app builds it, except: tokens are read-only,
/// values and cookies come from `o`, and nothing is stored.
ui::SendContext contextFor(McpContext& context, const core::ItemPath& path,
                           const core::RequestItem& item, const std::optional<std::string>& env,
                           const Overlay& o) {
    ui::CollectionSession& session = context.session();
    const core::Collection& c = session.collection();
    ui::SendContext out;
    core::AuthSource source = core::effectiveAuthSource(c, path, item.request.auth);
    out.auth = std::move(source.auth);
    out.authOwner = std::move(source.owner);
    out.authOwnerLabel = std::move(source.ownerLabel);
    out.tokens = context.tokens();
    out.environmentSlug = env.value_or("");
    out.options = core::effectiveOptions(c, path, item.request.options);
    out.preScripts = ui::detail::scriptChain(&c, path, item, ui::detail::ScriptHook::PreRequest);
    out.testScripts = ui::detail::scriptChain(&c, path, item, ui::detail::ScriptHook::Tests);
    out.limits = ui::detail::scriptLimits(&context.settings());
    out.collectionDir = session.directory();
    out.folderNames = ui::detail::folderNamesOf(c, path);
    const core::ItemPath folder(path.begin(), path.end() - 1);
    ui::detail::fillScopes(out, &c, &o.local, env, &o.globals, folder);
    out.cookies = o.cookies;
    return out;
}

ui::detail::PipelineResult send(McpContext& context, const core::ItemPath& path,
                                const std::optional<std::string>& env, const Overlay& o) {
    const core::RequestItem* found = core::findRequest(context.session().collection(), path);
    if (found == nullptr) {
        throw ToolError("No request at " + shownPath(path));
    }
    const core::RequestItem item = *found;
    ui::detail::PipelineInput input =
        ui::detail::pipelineInput(item.request, contextFor(context, path, item, env, o));
    const auto cancel = std::make_shared<http::CancelToken>();
    return QtConcurrent::run(&ui::detail::pipelinePool(),
                             [input = std::move(input), cancel]() mutable {
                                 return ui::detail::runPipeline(std::move(input), cancel);
                             })
        .result();
}

json testsJson(const std::vector<scripting::TestResult>& tests) {
    json out = json::array();
    for (const auto& t : tests) {
        out.push_back({{"name", t.name}, {"passed", t.passed}, {"message", t.message}});
    }
    return out;
}

double ms(std::chrono::microseconds us) { return static_cast<double>(us.count()) / 1000.0; }

const json kPath = {
    {"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Slugs from the root"}};

} // namespace

void addSendTools(Server& server, McpContext& context) {
    server.addTool(
        {.name = "send_request",
         .description =
             "Sends one request as the app does (scripts, auth, cookies, the environment), only "
             "when the user turned on Preferences › Let AI agents send requests. Returns status, "
             "headers, timings, the body (up to 256 KiB), test results and every console line. "
             "Variables the scripts set are not saved; cookies and history are not written.",
         .inputSchema = {{"type", "object"},
                         {"properties",
                          {{"path", kPath},
                           {"environment", {{"type", "string"}, {"description", "Its slug"}}}}},
                         {"required", {"path"}}}},
        [&context](const json& args) {
            requireSendAllowed(context);
            const core::ItemPath path = pathArg(args, "path");
            const std::optional<std::string> env = environmentFor(context, args);
            const ui::detail::PipelineResult r =
                send(context, path, env, currentOverlay(context, env));
            json out = {{"tests", testsJson(r.tests)}};
            json console = json::array();
            for (const auto& l : r.console) {
                console.push_back({{"origin", l.origin}, {"text", l.text}});
            }
            out["console"] = console;
            if (!r.tokenNote.isEmpty()) {
                out["tokenNote"] = r.tokenNote.toStdString();
            }
            if (!r.response) {
                out["error"] = errorText(r);
                return ToolResult{.structured = out, .text = "", .isError = false};
            }
            const core::Response& res = *r.response;
            out["status"] = res.status;
            out["reason"] = res.reason;
            json headers = json::array();
            for (const auto& h : res.headers) {
                headers.push_back({{"name", h.name}, {"value", h.value}});
            }
            out["headers"] = headers;
            out["timings"] = {{"dnsMs", ms(res.timings.dns)},
                              {"connectMs", ms(res.timings.connect)},
                              {"tlsMs", ms(res.timings.tls)},
                              {"firstByteMs", ms(res.timings.firstByte)},
                              {"totalMs", ms(res.timings.total)}};
            out["body"] = res.body.substr(0, kMcpBodyCap);
            if (res.body.size() > kMcpBodyCap) {
                out["bodyNote"] =
                    "[truncated: " + std::to_string(res.body.size()) + " bytes in all]";
            }
            return ToolResult{.structured = out, .text = "", .isError = false};
        });
    server.addTool(
        {.name = "run_folder",
         .description =
             "Runs every request of a folder ([] or no path: the collection) in tree order, as "
             "the runner does: variables the scripts set and cookies received reach the later "
             "requests of the run (in memory only; nothing is saved). Only when sending is "
             "allowed. Returns per request the status, test results and any error; no bodies.",
         .inputSchema = {{"type", "object"},
                         {"properties",
                          {{"path", kPath},
                           {"environment", {{"type", "string"}, {"description", "Its slug"}}}}}}},
        [&context](const json& args) {
            requireSendAllowed(context);
            const core::ItemPath folderPath =
                args.contains("path") ? pathArg(args, "path") : core::ItemPath{};
            const core::Folder* folder =
                core::findFolder(context.session().collection(), folderPath);
            if (folder == nullptr) {
                throw ToolError("No folder at " + shownPath(folderPath));
            }
            const std::optional<std::string> env = environmentFor(context, args);
            const std::vector<core::ItemPath> order = ui::detail::runOrder(*folder, folderPath);
            Overlay overlay = currentOverlay(context, env);
            json results = json::array();
            int passed = 0;
            int failed = 0;
            for (const core::ItemPath& path : order) {
                if (core::findRequest(context.session().collection(), path) == nullptr) {
                    continue; // removed meanwhile
                }
                const ui::detail::PipelineResult r = send(context, path, env, overlay);
                applyEdits(overlay, r.edits, env);
                if (r.response) {
                    overlay.cookies = r.cookies;
                }
                json one = {{"path", path}, {"tests", testsJson(r.tests)}};
                if (r.response) {
                    one["status"] = r.response->status;
                } else {
                    one["error"] = errorText(r);
                }
                for (const auto& t : r.tests) {
                    (t.passed ? passed : failed) += 1;
                }
                results.push_back(std::move(one));
            }
            const json out = {{"results", results}, {"passed", passed}, {"failed", failed}};
            return ToolResult{.structured = out, .text = "", .isError = false};
        });
}

} // namespace mr::mcp
