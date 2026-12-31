#include "import_into_open.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/resource.h"
#include "mr/core/variables.h"
#include "mr/mcp/protocol.h"
#include "mr/storage/redact.h"
#include "mr/ui/collection_session.h"
#include "resource_add.h"
#include "tools.h"

#include <QFile>
#include <QIODevice>
#include <QString>
#include <QTemporaryDir>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::mcp {

namespace {

using nlohmann::json;
namespace fs = std::filesystem;

/// Which variable list a tool call names, read from `scope`, `environment` and `folder`.
struct Scope {
    enum class Kind : std::uint8_t { Collection, Environment, Folder } kind = Kind::Collection;
    std::string environment;
    core::ItemPath folder;
    std::string shown; // "the collection", "environment dev", "folder v1"
};

Scope scopeArg(const json& args, const core::Collection& c) {
    const std::string scope = args.value("scope", std::string());
    Scope out;
    if (scope == "collection") {
        out.shown = "the collection";
    } else if (scope == "environment") {
        out.kind = Scope::Kind::Environment;
        out.environment = stringArg(args, "environment");
        if (std::ranges::none_of(c.environments, [&](const core::Environment& e) {
                return e.slug == out.environment;
            })) {
            throw ToolError("No environment \"" + out.environment + "\"");
        }
        out.shown = "environment " + out.environment;
    } else if (scope == "folder") {
        out.kind = Scope::Kind::Folder;
        out.folder = pathArg(args, "folder");
        if (out.folder.empty() || core::findFolder(c, out.folder) == nullptr) {
            throw ToolError("No folder at " + shownPath(out.folder));
        }
        out.shown = "folder " + shownPath(out.folder);
    } else {
        throw ToolError(R"("scope" must be "collection", "environment" or "folder")");
    }
    return out;
}

std::vector<core::Variable> variablesOf(const core::Collection& c, const Scope& s) {
    switch (s.kind) {
    case Scope::Kind::Environment:
        return std::ranges::find(c.environments, s.environment, &core::Environment::slug)
            ->variables;
    case Scope::Kind::Folder:
        return core::findFolder(c, s.folder)->variables;
    case Scope::Kind::Collection:
        break;
    }
    return c.variables;
}

bool store(ui::CollectionSession& session, const Scope& s, std::vector<core::Variable> vars) {
    switch (s.kind) {
    case Scope::Kind::Environment:
        return session.updateEnvironmentVariables(s.environment, std::move(vars));
    case Scope::Kind::Folder:
        return session.updateFolderVariables(s.folder, std::move(vars));
    case Scope::Kind::Collection:
        break;
    }
    return session.updateCollectionVariables(std::move(vars));
}

std::string checkedName(const json& args, const char* key) {
    std::string name = stringArg(args, key);
    if (!core::isValidVariableName(name)) {
        throw ToolError("Variable \"" + name + "\": " + std::string(core::kVariableNameRule));
    }
    return name;
}

std::string environmentArg(McpContext& context, const json& args) {
    std::string slug = stringArg(args, "environment");
    const auto& envs = context.session().collection().environments;
    if (std::ranges::none_of(envs, [&](const core::Environment& e) { return e.slug == slug; })) {
        throw ToolError("No environment \"" + slug + "\"");
    }
    return slug;
}

ToolSpec spec(const char* name, const char* description, json properties, json required) {
    return {.name = name,
            .description = description,
            .inputSchema = {{"type", "object"},
                            {"properties", std::move(properties)},
                            {"required", std::move(required)}}};
}

const json kPath = {{"type", "array"},
                    {"items", {{"type", "string"}}},
                    {"description", "Slugs from the root; [] is the collection"}};
const json kText = {{"type", "string"}};
const json kScope = {{"type", "string"}, {"enum", {"collection", "environment", "folder"}}};
const json kScopeProps = {{"scope", kScope},
                          {"environment", {{"type", "string"}, {"description", "Its slug"}}},
                          {"folder", kPath}};

json withScope(json props) {
    for (const auto& [k, v] : kScopeProps.items()) {
        props[k] = v;
    }
    return props;
}

/// The spec file `file` names, which must be inside `dir`.
fs::path specInside(const QString& dir, const std::string& file) {
    std::error_code ec;
    const fs::path base = fs::weakly_canonical(fs::path(dir.toStdU16String()), ec);
    const fs::path candidate =
        fs::weakly_canonical(base / fs::path(std::u8string(file.begin(), file.end())), ec);
    const fs::path rel = candidate.lexically_relative(base);
    if (ec || rel.empty() || *rel.begin() == ".." || rel == ".") {
        throw ToolError("The file must be inside the collection folder");
    }
    return candidate;
}

} // namespace

void addVariableTools(Server& server, McpContext& context) {
    server.addTool(
        spec("set_variable",
             "Declares or changes a variable's stored value in the collection, an environment or "
             "a folder (tracked files). `secret: true` declares a secret: it never has a stored "
             "value; the user types it in the app. An omitted `secret` keeps the variable's flag; "
             "a secret cannot be made plain. No current values are ever written.",
             withScope({{"name", kText}, {"value", kText}, {"secret", {{"type", "boolean"}}}}),
             {"scope", "name"}),
        [&context](const json& args) {
            Write w(context);
            const Scope s = scopeArg(args, w.session().collection());
            const std::string name = checkedName(args, "name");
            std::vector<core::Variable> vars = variablesOf(w.session().collection(), s);
            const auto it = std::ranges::find(vars, name, &core::Variable::name);
            const bool wasSecret = it != vars.end() && it->secret;
            const bool secret = args.contains("secret") && args["secret"].is_boolean()
                                    ? args["secret"].get<bool>()
                                    : wasSecret;
            if (wasSecret && !secret) {
                // The user's typed value would then show as a plain current value.
                throw ToolError("Variable \"" + name +
                                "\" is secret; only the user can make it plain");
            }
            core::Variable v{.name = name,
                             .value = secret ? std::string() : args.value("value", std::string()),
                             .secret = secret};
            if (it != vars.end()) {
                *it = std::move(v);
            } else {
                vars.push_back(std::move(v));
            }
            const bool ok = store(w.session(), s, std::move(vars));
            return done({{"name", name}, {"scope", s.shown}}, w.finish(ok));
        });
    server.addTool(
        spec("delete_variable", "Removes a variable's declaration from a scope.",
             withScope({{"name", kText}}), {"scope", "name"}),
        [&context](const json& args) {
            Write w(context);
            const Scope s = scopeArg(args, w.session().collection());
            const std::string name = stringArg(args, "name");
            std::vector<core::Variable> vars = variablesOf(w.session().collection(), s);
            if (std::erase_if(vars, [&](const core::Variable& v) { return v.name == name; }) == 0) {
                throw ToolError("No variable \"" + name + "\" in " + s.shown);
            }
            const bool ok = store(w.session(), s, std::move(vars));
            return done({{"name", name}}, w.finish(ok));
        });
    server.addTool(
        spec("rename_variable",
             "Renames a variable's declaration in a scope (its {{uses}} are not rewritten).",
             withScope({{"name", kText}, {"new_name", kText}}), {"scope", "name", "new_name"}),
        [&context](const json& args) {
            Write w(context);
            const Scope s = scopeArg(args, w.session().collection());
            const std::string name = stringArg(args, "name");
            const std::string to = checkedName(args, "new_name");
            std::vector<core::Variable> vars = variablesOf(w.session().collection(), s);
            const auto it = std::ranges::find(vars, name, &core::Variable::name);
            if (it == vars.end()) {
                throw ToolError("No variable \"" + name + "\" in " + s.shown);
            }
            if (name != to && std::ranges::find(vars, to, &core::Variable::name) != vars.end()) {
                throw ToolError("Variable \"" + to + "\" already exists in " + s.shown);
            }
            it->name = to;
            const bool ok = store(w.session(), s, std::move(vars));
            return done({{"name", to}}, w.finish(ok));
        });
    server.addTool(spec("create_environment", "Adds an empty environment; returns its slug.",
                        {{"name", kText}}, {"name"}),
                   [&context](const json& args) {
                       const std::string name = stringArg(args, "name");
                       Write w(context);
                       const auto slug = w.session().addEnvironment(name);
                       const json notes = w.finish(slug.has_value());
                       return done({{"slug", *slug}}, notes);
                   });
    server.addTool(spec("rename_environment",
                        "Gives an environment a new display name; its slug stays.",
                        {{"environment", kText}, {"name", kText}}, {"environment", "name"}),
                   [&context](const json& args) {
                       const std::string slug = environmentArg(context, args);
                       const std::string name = stringArg(args, "name");
                       Write w(context);
                       // Keep the slug: the app's active choice and cookie jar follow it.
                       const bool ok = w.session().renameEnvironment(slug, name, true);
                       return done({{"environment", slug}}, w.finish(ok));
                   });
    server.addTool(
        spec("delete_environment",
             "Deletes an environment and its files; refused while it holds values "
             "the user typed in the app.",
             {{"environment", kText}}, {"environment"}),
        [&context](const json& args) {
            const std::string slug = environmentArg(context, args);
            const auto& local = context.session().localState().environments;
            if (const auto it = local.find(slug); it != local.end() && !it->second.empty()) {
                throw ToolError("Environment \"" + slug +
                                "\" holds values typed in the app; delete it in the app");
            }
            Write w(context);
            const bool ok = w.session().removeEnvironment(slug);
            return done({{"environment", slug}}, w.finish(ok));
        });
    server.addTool(
        spec("create_resource_folder",
             "New Resource: from one REST path (plural, e.g. {{base_url}}/api/v1/categories) "
             "makes a folder with list, create, show, update and delete; create's tests save the "
             "new id in `<name>:last_id`. The path's segments become folders under `parent` "
             "(default: "
             "the root), reusing those of the same name; a vN segment becomes a version folder.",
             {{"path", kText},
              {"parent", kPath},
              {"folder_name", kText},
              {"variable", kText},
              {"id_field", kText},
              {"use_version_folder", {{"type", "boolean"}}}},
             {"path"}),
        [&context](const json& args) {
            core::ResourceOptions o;
            o.path = args.value("path", std::string());
            const core::ResourceGuess guess = core::guessResource(o.path);
            o.folderName = args.value("folder_name", guess.folderName);
            o.variable = args.value("variable", guess.variable);
            o.idField = args.value("id_field", std::string("id"));
            o.useVersionFolder = args.value("use_version_folder", true);
            if (const std::string refusal = core::resourceRefusal(o); !refusal.empty()) {
                throw ToolError(refusal);
            }
            const core::ItemPath parent =
                args.contains("parent") ? pathArg(args, "parent") : core::ItemPath{};
            Write w(context);
            if (core::findFolder(w.session().collection(), parent) == nullptr) {
                throw ToolError("No folder at " + shownPath(parent));
            }
            const ui::detail::AddResourceOutcome out =
                ui::detail::addResource(w.session(), parent, core::makeResource(o));
            json notes = w.finish(out.path.has_value(), out.message.toStdString());
            if (out.path && !out.message.isEmpty()) {
                notes.push_back(out.message.toStdString());
            }
            return done({{"path", *out.path}, {"variable", o.variable}}, notes);
        });
    server.addTool(
        spec("import_openapi",
             "Imports an OpenAPI 3.0/3.1 spec as one folder (as the app's Import into the open "
             "collection does): `file` (inside the collection folder) or `text`. No URL is "
             "fetched and no credential value is stored.",
             {{"file", kText}, {"text", kText}, {"parent", kPath}}, json::array()),
        [&context](const json& args) {
            QTemporaryDir scratch;
            fs::path file;
            if (args.contains("file") && args["file"].is_string()) {
                file = specInside(context.directory(), args["file"].get<std::string>());
            } else if (args.contains("text") && args["text"].is_string()) {
                QFile f(scratch.filePath("spec.yaml"));
                if (!scratch.isValid() || !f.open(QIODevice::WriteOnly)) {
                    throw ToolError("Could not write the spec to a temporary file");
                }
                f.write(QByteArray::fromStdString(args["text"].get<std::string>()));
                f.close();
                file = fs::path(f.fileName().toStdU16String());
            } else {
                throw ToolError(R"(Give "file" or "text")");
            }
            const core::ItemPath parent =
                args.contains("parent") ? pathArg(args, "parent") : core::ItemPath{};
            const std::atomic<bool> cancel{false};
            ui::detail::ReadOutcome read = ui::detail::readSpec(file, cancel);
            if (!read.result) {
                throw ToolError(read.error);
            }
            // The importer keeps example values; an agent never stores a typed credential.
            const core::Collection imported = read.result->collection;
            storage::redactCollectionCredentials(read.result->collection);
            const bool redacted = !(imported == read.result->collection);
            Write w(context);
            if (core::findFolder(w.session().collection(), parent) == nullptr) {
                throw ToolError("No folder at " + shownPath(parent));
            }
            const ui::detail::IntoOpenOutcome out =
                ui::detail::importIntoOpen(w.session(), *read.result, parent);
            json notes = w.finish(out.path.has_value(), out.error.toStdString());
            for (const QString& n : out.notes) {
                notes.push_back(n.toStdString());
            }
            for (const auto& warning : read.warnings) {
                notes.push_back(warning.message);
            }
            if (redacted) {
                notes.push_back("Typed credentials in the spec were left out: use secret "
                                "variables");
            }
            return done({{"path", *out.path}}, notes);
        });
}

} // namespace mr::mcp
