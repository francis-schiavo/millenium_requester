#include "mr/core/collection.h"
#include "mr/core/model.h"
#include "mr/mcp/protocol.h"
#include "mr/storage/format.h"
#include "mr/storage/redact.h"
#include "mr/storage/store.h"
#include "mr/ui/collection_session.h"
#include "tools.h"
#include "yaml_json.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::mcp {

namespace {

using nlohmann::json;

json fromYaml(const std::string& yaml) { return json::parse(yamlToJson(yaml).dump()); }

/// Collects the session's `problem` messages while a tool writes, then saves once.
class Write {
  public:
    explicit Write(McpContext& context) : session_(context.session()) {
        connection_ = QObject::connect(&session_, &ui::CollectionSession::problem,
                                       [this](const QString& m) { problems_ << m; });
    }
    ~Write() { QObject::disconnect(connection_); }
    Write(const Write&) = delete;
    Write& operator=(const Write&) = delete;

    ui::CollectionSession& session() { return session_; }

    /// Saves what is pending. Throws the first problem (or `fallback`) when `done` is false or
    /// the save failed; else returns the problems as notes.
    json finish(bool done, const std::string& fallback = "Could not save the collection") {
        const bool saved = session_.flush();
        if (!done || !saved) {
            throw ToolError(problems_.isEmpty() ? fallback : problems_.first().toStdString());
        }
        json notes = json::array();
        for (const QString& p : problems_) {
            notes.push_back(p.toStdString());
        }
        return notes;
    }

  private:
    ui::CollectionSession& session_;
    QMetaObject::Connection connection_;
    QStringList problems_;
};

ToolResult done(json structured, const json& notes) {
    if (!notes.empty()) {
        structured["notes"] = notes;
    }
    return {.structured = std::move(structured), .text = "", .isError = false};
}

std::string stringArg(const json& args, const char* key) {
    const auto it = args.find(key);
    if (it == args.end() || !it->is_string() || it->get<std::string>().empty()) {
        throw ToolError(std::string("\"") + key + "\" must be a non-empty string");
    }
    return it->get<std::string>();
}

bool iequals(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
        return lower(x) == lower(y);
    });
}

bool isCredentialHeader(std::string_view name) {
    return iequals(name, "Authorization") || iequals(name, "Proxy-Authorization") ||
           iequals(name, "Cookie");
}

/// One credential field of a request: its name in refusals and its value before and after.
struct Credential {
    std::string field;
    std::string* after;
    const std::string* before;
};

std::vector<Credential> credentialsOf(core::Request& after, const core::Request& before) {
    static const std::string kEmpty;
    const auto field = [](std::string name, std::string& a, const std::string& b) {
        return Credential{.field = std::move(name), .after = &a, .before = &b};
    };
    std::vector<Credential> out = {
        field("auth.password", after.auth.password, before.auth.password),
        field("auth.token", after.auth.token, before.auth.token),
        field("auth.keyValue", after.auth.keyValue, before.auth.keyValue),
        field("auth.oauth2.clientSecret", after.auth.oauth2.clientSecret,
              before.auth.oauth2.clientSecret)};
    for (core::Header& h : after.headers) {
        if (!isCredentialHeader(h.name)) {
            continue;
        }
        const auto old = std::ranges::find_if(
            before.headers, [&](const core::Header& b) { return iequals(b.name, h.name); });
        out.push_back(
            field("headers." + h.name, h.value, old != before.headers.end() ? old->value : kEmpty));
    }
    return out;
}

/// Keeps what is on disk for every credential field `after` leaves empty, then refuses a typed
/// credential the agent supplied (one `redactRequestCredentials` would empty).
void guardCredentials(core::Request& after, const core::Request& before) {
    if ((!after.options.clientKeyPassphrase || after.options.clientKeyPassphrase->empty()) &&
        before.options.clientKeyPassphrase && !before.options.clientKeyPassphrase->empty()) {
        after.options.clientKeyPassphrase = before.options.clientKeyPassphrase;
    }
    for (const Credential& c : credentialsOf(after, before)) {
        if (c.after->empty()) {
            *c.after = *c.before;
        }
    }
    core::Request redacted = after;
    storage::redactRequestCredentials(redacted);
    const auto refuse = [](const std::string& field) {
        throw ToolError("Credentials are not stored by agents: declare a secret variable and use "
                        "{{name}} in \"" +
                        field + "\"");
    };
    const std::vector<Credential> fields = credentialsOf(after, before);
    core::Request scratch = redacted;
    const std::vector<Credential> emptied = credentialsOf(scratch, before);
    for (std::size_t i = 0; i < fields.size() && i < emptied.size(); ++i) {
        if (*emptied[i].after != *fields[i].after && *fields[i].after != *fields[i].before) {
            refuse(fields[i].field);
        }
    }
    if (redacted.options.clientKeyPassphrase != after.options.clientKeyPassphrase &&
        after.options.clientKeyPassphrase != before.options.clientKeyPassphrase) {
        refuse("options.clientKeyPassphrase");
    }
}

/// `base` with the top-level keys of `patch` (one of `allowed`) replaced; null erases a key.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): base then patch, as in the name
json patched(json base, const json& patch, std::initializer_list<const char*> allowed,
             const char* what) {
    if (!patch.is_object()) {
        throw ToolError(std::string("\"") + what + "\" must be an object");
    }
    for (const auto& [key, value] : patch.items()) {
        if (std::ranges::none_of(allowed, [&](const char* a) { return key == a; })) {
            throw ToolError("Unknown " + std::string(what) + " field \"" + key + "\"");
        }
        if (value.is_null()) {
            base.erase(key);
        } else {
            base[key] = value;
        }
    }
    return base;
}

/// The request at `path` with `patch` (file-shape fields) applied and its credentials guarded.
core::RequestItem patchedRequest(const core::RequestItem& current, const json& patch) {
    const json merged = patched(fromYaml(storage::writeRequestYaml(current)), patch,
                                {"method", "url", "headers", "body", "auth", "options"}, "request");
    auto parsed = storage::parseRequestYaml(merged.dump(), current.slug);
    if (!parsed.value) {
        throw ToolError(parsed.error);
    }
    core::RequestItem item = current;
    item.request = parsed.value->request;
    guardCredentials(item.request, current.request);
    return item;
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
                    {"description", "Item path: slugs from the root; [] is the collection"}};
const json kText = {{"type", "string"}};
const json kObject = {{"type", "object"}};

void updateRequestAt(Write& w, const core::ItemPath& path, const json& patch) {
    const core::RequestItem* current = core::findRequest(w.session().collection(), path);
    if (current == nullptr) {
        throw ToolError("No request at " + shownPath(path));
    }
    const core::RequestItem item = patchedRequest(*current, patch);
    w.session().updateRequest(path, item);
}

ToolResult updateFolder(McpContext& context, const core::ItemPath& path, const json& args) {
    Write w(context);
    const core::Collection& c = w.session().collection();
    const core::Folder* folder = core::findFolder(c, path);
    if (folder == nullptr) {
        throw ToolError("No folder at " + shownPath(path));
    }
    json patch = json::object();
    for (const char* key : {"auth", "defaults"}) {
        if (args.contains(key)) {
            patch[key] = args[key];
        }
    }
    const json base = fromYaml(path.empty() ? storage::writeCollectionYaml(c)
                                            : storage::writeFolderYaml(*folder));
    const std::string merged = patched(base, patch, {"auth", "defaults"}, "folder").dump();
    core::Request before;
    core::Request after;
    if (path.empty()) {
        auto parsed = storage::parseCollectionYaml(merged);
        if (!parsed.value) {
            throw ToolError(parsed.error);
        }
        before.auth = c.auth;
        before.options = c.defaults;
        after.auth = parsed.value->auth;
        after.options = parsed.value->defaults;
    } else {
        auto parsed = storage::parseFolderYaml(merged, folder->slug);
        if (!parsed.value) {
            throw ToolError(parsed.error);
        }
        before.auth = folder->auth;
        before.options = folder->defaults;
        after.auth = parsed.value->auth;
        after.options = parsed.value->defaults;
    }
    guardCredentials(after, before);
    const bool ok = path.empty()
                        ? w.session().updateCollectionSettings(after.auth, after.options)
                        : w.session().updateFolderSettings(path, after.auth, after.options);
    return done({{"path", path}}, w.finish(ok));
}

} // namespace

void addWriteTools(Server& server, McpContext& context) {
    server.addTool(
        spec("create_collection",
             "Creates a new collection in the server's directory (it must not hold one yet).",
             {{"name", kText}}, {"name"}),
        [&context](const json& args) {
            const std::string name = stringArg(args, "name");
            if (QFileInfo::exists(QDir(context.directory()).filePath("collection.yaml"))) {
                throw ToolError("A collection already exists here");
            }
            const auto result = storage::createCollection(
                std::filesystem::path(context.directory().toStdU16String()), name);
            if (!result.ok) {
                throw ToolError(result.error);
            }
            if (!context.reopen()) {
                return fail("The collection was created but could not be opened");
            }
            return done({{"name", name}}, json::array());
        });
    server.addTool(spec("create_folder", "Adds an empty folder below `parent`.",
                        {{"parent", kPath}, {"name", kText}}, {"parent", "name"}),
                   [&context](const json& args) {
                       const core::ItemPath parent = pathArg(args, "parent");
                       const std::string name = stringArg(args, "name");
                       Write w(context);
                       if (core::findFolder(w.session().collection(), parent) == nullptr) {
                           throw ToolError("No folder at " + shownPath(parent));
                       }
                       const auto path =
                           w.session().addFolder(parent, QString::fromStdString(name));
                       const json notes = w.finish(path.has_value());
                       return done({{"path", *path}}, notes);
                   });
    server.addTool(
        spec("create_request",
             "Adds a request to `folder`; `request` (optional) holds request-file fields "
             "(method, url, headers, body, auth, options) as in get_file_format_help.",
             {{"folder", kPath}, {"name", kText}, {"request", kObject}}, {"folder", "name"}),
        [&context](const json& args) {
            const core::ItemPath folder = pathArg(args, "folder");
            const std::string name = stringArg(args, "name");
            Write w(context);
            if (core::findFolder(w.session().collection(), folder) == nullptr) {
                throw ToolError("No folder at " + shownPath(folder));
            }
            const auto path = w.session().addRequest(folder, QString::fromStdString(name));
            if (path && args.contains("request")) {
                updateRequestAt(w, *path, args["request"]);
            }
            const json notes = w.finish(path.has_value());
            return done({{"path", *path}}, notes);
        });
    server.addTool(
        spec("update_request",
             "Changes only the request-file fields named in `request` (method, url, headers, "
             "body, auth, options; null removes one). An empty or omitted credential keeps the "
             "value on disk; typed credentials are refused: use a secret variable.",
             {{"path", kPath}, {"request", kObject}}, {"path", "request"}),
        [&context](const json& args) {
            const core::ItemPath path = pathArg(args, "path");
            if (!args.contains("request")) {
                throw ToolError("\"request\" must be an object");
            }
            Write w(context);
            updateRequestAt(w, path, args["request"]);
            return done({{"path", path}}, w.finish(true));
        });
    server.addTool(
        spec("update_folder",
             "Changes the auth and/or option defaults of a folder ([] is the collection), in the "
             "folder.yaml shape; credentials as in update_request.",
             {{"path", kPath}, {"auth", kObject}, {"defaults", kObject}}, {"path"}),
        [&context](const json& args) {
            return updateFolder(context, pathArg(args, "path"), args);
        });
    server.addTool(spec("update_collection",
                        "Changes the collection's auth and/or option defaults (update_folder "
                        "with path []).",
                        {{"auth", kObject}, {"defaults", kObject}}, json::array()),
                   [&context](const json& args) { return updateFolder(context, {}, args); });
    server.addTool(spec("rename_item", "Renames a folder or request; its slug follows the name.",
                        {{"path", kPath}, {"name", kText}}, {"path", "name"}),
                   [&context](const json& args) {
                       const core::ItemPath path = pathArg(args, "path");
                       const std::string name = stringArg(args, "name");
                       Write w(context);
                       const core::Collection& c = w.session().collection();
                       if (path.empty() || (core::findFolder(c, path) == nullptr &&
                                            core::findRequest(c, path) == nullptr)) {
                           throw ToolError("No item at " + shownPath(path));
                       }
                       const auto renamed =
                           w.session().renameItem(path, QString::fromStdString(name));
                       const json notes = w.finish(renamed.has_value());
                       return done({{"path", *renamed}}, notes);
                   });
    server.addTool(
        spec("move_item",
             "Moves a folder or request into the folder `to` ([] is the root), at `index` of its "
             "order (default: last).",
             {{"path", kPath}, {"to", kPath}, {"index", {{"type", "integer"}}}}, {"path", "to"}),
        [&context](const json& args) {
            const core::ItemPath path = pathArg(args, "path");
            const core::ItemPath to = pathArg(args, "to");
            Write w(context);
            const core::Folder* target = core::findFolder(w.session().collection(), to);
            if (target == nullptr) {
                throw ToolError("No folder at " + shownPath(to));
            }
            if (!w.session().canMoveInto(path, to)) {
                throw ToolError("Cannot move " + shownPath(path) + " into " +
                                (to.empty() ? std::string("the collection") : shownPath(to)));
            }
            std::size_t index = target->order.size();
            if (args.contains("index") && args["index"].is_number_integer() &&
                args["index"].get<long long>() >= 0) {
                index = std::min(index, static_cast<std::size_t>(args["index"].get<long long>()));
            }
            const auto moved = w.session().moveItem(path, to, index);
            const json notes = w.finish(moved.has_value());
            return done({{"path", *moved}}, notes);
        });
    server.addTool(
        spec("delete_item",
             "Deletes a folder or request and its files (files the app did not write are kept "
             "and named in `notes`).",
             {{"path", kPath}}, {"path"}),
        [&context](const json& args) {
            const core::ItemPath path = pathArg(args, "path");
            if (path.empty()) {
                throw ToolError("The collection itself cannot be deleted");
            }
            Write w(context);
            const core::Collection& c = w.session().collection();
            if (core::findFolder(c, path) == nullptr && core::findRequest(c, path) == nullptr) {
                throw ToolError("No item at " + shownPath(path));
            }
            const bool removed = w.session().removeItem(path);
            return done({{"path", path}}, w.finish(removed));
        });
    server.addTool(
        spec("set_script",
             "Sets the pre-request (`pre`) or test (`tests`) script of a request, a folder or "
             "([]) the collection. See get_scripting_help; check it first with check_script.",
             {{"path", kPath},
              {"kind", {{"type", "string"}, {"enum", {"pre", "tests"}}}},
              {"text", kText}},
             {"path", "kind", "text"}),
        [&context](const json& args) {
            const core::ItemPath path = pathArg(args, "path");
            const std::string kind = args.value("kind", std::string());
            if (kind != "pre" && kind != "tests") {
                throw ToolError(R"("kind" must be "pre" or "tests")");
            }
            if (!args.contains("text") || !args["text"].is_string()) {
                throw ToolError(R"("text" must be a string)");
            }
            const std::string text = args["text"].get<std::string>();
            Write w(context);
            const core::Collection& c = w.session().collection();
            bool ok = false;
            if (const core::RequestItem* r = core::findRequest(c, path)) {
                core::RequestItem item = *r;
                (kind == "pre" ? item.preRequestScript : item.testScript) = text;
                w.session().updateRequest(path, item);
                ok = true;
            } else if (core::findFolder(c, path) != nullptr) {
                const std::optional<std::string> pre =
                    kind == "pre" ? std::optional(text) : std::nullopt;
                const std::optional<std::string> test =
                    kind == "tests" ? std::optional(text) : std::nullopt;
                ok = w.session().updateFolderScripts(path, pre, test);
            } else {
                throw ToolError("No item at " + shownPath(path));
            }
            return done({{"path", path}}, w.finish(ok));
        });
}

} // namespace mr::mcp
