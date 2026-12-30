#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/mcp/protocol.h"
#include "mr/storage/format.h"
#include "mr/storage/redact.h"
#include "mr/ui/collection_session.h"
#include "tools.h"
#include "yaml_json.h"

#include <QFile>
#include <QIODevice>
#include <QString>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace mr::mcp {

namespace {

using nlohmann::json;

/// The collection with typed credentials emptied: what every read tool serves from.
core::Collection redacted(McpContext& context) {
    core::Collection c = context.session().collection();
    storage::redactCollectionCredentials(c);
    return c;
}

json fromYaml(const std::string& yaml) { return json::parse(yamlToJson(yaml).dump()); }

json variableNames(const std::vector<core::Variable>& variables) {
    json out = json::array();
    for (const core::Variable& v : variables) {
        out.push_back({{"name", v.name}, {"secret", v.secret}});
    }
    return out;
}

json tree(const core::Folder& folder) {
    json children = json::array();
    for (const std::string& slug : folder.order) {
        if (const auto f = std::ranges::find(folder.folders, slug, &core::Folder::slug);
            f != folder.folders.end()) {
            json node = tree(*f);
            node["type"] = "folder";
            node["slug"] = f->slug;
            node["name"] = f->name;
            node["variables"] = variableNames(f->variables);
            children.push_back(std::move(node));
        } else if (const auto r =
                       std::ranges::find(folder.requests, slug, &core::RequestItem::slug);
                   r != folder.requests.end()) {
            children.push_back({{"type", "request"},
                                {"slug", r->slug},
                                {"name", r->name},
                                {"method", r->request.method},
                                {"url", r->request.url}});
        }
    }
    return {{"children", children}};
}

ToolSpec spec(const char* name, const char* description, json properties = json::object(),
              json required = json::array()) {
    json schema = {{"type", "object"}, {"properties", std::move(properties)}};
    if (!required.empty()) {
        schema["required"] = std::move(required);
    }
    return {.name = name, .description = description, .inputSchema = std::move(schema)};
}

const json kPathProperty = {
    {"type", "array"},
    {"items", {{"type", "string"}}},
    {"description",
     R"(Slugs from the collection root, e.g. ["pets", "list-pets"]; [] is the root)"}};

ToolResult bundledText(const QString& resource) {
    QFile file(resource);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail("The bundled text is missing: " + resource.toStdString());
    }
    return {.structured = nullptr, .text = file.readAll().toStdString(), .isError = false};
}

} // namespace

void addReadTools(Server& server, McpContext& context) {
    server.addTool(
        spec("get_collection",
             "The collection's tree (folders and requests with slug, name, method, URL), its auth "
             "kind, environments and variable names. Never values of secrets or current values."),
        [&context](const json&) {
            const core::Collection c = redacted(context);
            json out = tree(c.root);
            out["name"] = c.name;
            const json file = fromYaml(storage::writeCollectionYaml(c));
            out["auth"] = file.contains("auth") ? file["auth"].value("kind", "none") : "none";
            out["variables"] = variableNames(c.variables);
            json envs = json::array();
            for (const core::Environment& e : c.environments) {
                envs.push_back({{"slug", e.slug},
                                {"name", e.name},
                                {"variables", variableNames(e.variables)}});
            }
            out["environments"] = envs;
            return ToolResult{.structured = out, .text = "", .isError = false};
        });
    server.addTool(
        spec("get_request",
             "One request in the request-file shape of get_file_format_help (typed credentials "
             "empty), with its pre-request and test scripts.",
             {{"path", kPathProperty}}, {"path"}),
        [&context](const json& args) {
            const core::ItemPath path = pathArg(args, "path");
            const core::Collection c = redacted(context);
            const core::RequestItem* item = core::findRequest(c, path);
            if (item == nullptr) {
                throw ToolError("No request at " + shownPath(path));
            }
            const json out = {{"path", path},
                              {"request", fromYaml(storage::writeRequestYaml(*item))},
                              {"preRequestScript", item->preRequestScript},
                              {"testScript", item->testScript}};
            return ToolResult{.structured = out, .text = "", .isError = false};
        });
    server.addTool(spec("get_folder",
                        "One folder (or, for [], the collection) in its file shape (folder.yaml or "
                        "collection.yaml; typed credentials empty), with its scripts.",
                        {{"path", kPathProperty}}, {"path"}),
                   [&context](const json& args) {
                       const core::ItemPath path = pathArg(args, "path");
                       const core::Collection c = redacted(context);
                       const core::Folder* folder = core::findFolder(c, path);
                       if (folder == nullptr) {
                           throw ToolError("No folder at " + shownPath(path));
                       }
                       const std::string yaml = path.empty() ? storage::writeCollectionYaml(c)
                                                             : storage::writeFolderYaml(*folder);
                       const json out = {{"path", path},
                                         {"folder", fromYaml(yaml)},
                                         {"preRequestScript", folder->preRequestScript},
                                         {"testScript", folder->testScript}};
                       return ToolResult{.structured = out, .text = "", .isError = false};
                   });
    server.addTool(spec("get_file_format_help",
                        "docs/file-format.md: the files of a collection and their fields."),
                   [](const json&) { return bundledText(":/manual/reference/file-format.md"); });
    server.addTool(spec("get_scripting_help",
                        "docs/scripting-api.md: the req/res/env/collection/folder/test/expect "
                        "API of pre-request and test scripts."),
                   [](const json&) { return bundledText(":/manual/reference/scripting-api.md"); });
}

} // namespace mr::mcp
