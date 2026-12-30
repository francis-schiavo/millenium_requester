#include "tools.h"

#include "mr/core/collection.h"
#include "mr/mcp/protocol.h"
#include "mr/ui/collection_session.h"
#include "token_broker.h"

#include <QObject>
#include <QSettings>
#include <QString>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

namespace mr::mcp {

McpContext::McpContext(QString dir, QSettings* settings)
    : dir_(std::move(dir)), settings_(settings) {
    reopen();
}

McpContext::~McpContext() = default;

std::shared_ptr<ui::detail::TokenBroker> McpContext::tokens() {
    if (!tokens_) {
        tokens_ = ui::detail::makeTokenBroker(std::filesystem::path(dir_.toStdU16String()), true);
    }
    return tokens_;
}

bool McpContext::reopen() {
    tokens_.reset();
    QString error;
    session_ = ui::CollectionSession::open(dir_, error);
    openError_ = session_ ? QString() : error;
    return session_ != nullptr;
}

ui::CollectionSession& McpContext::session() {
    if (!session_) {
        throw ToolError("No collection: " + openError_.toStdString());
    }
    return *session_;
}

core::ItemPath pathArg(const nlohmann::json& args, const char* key) {
    const auto it = args.find(key);
    const std::string rule = std::string("\"") + key +
                             R"(" must be an array of slugs, for example ["pets", "list-pets"])";
    if (it == args.end() || !it->is_array()) {
        throw ToolError(rule);
    }
    core::ItemPath path;
    for (const auto& part : *it) {
        if (!part.is_string() || part.get<std::string>().empty()) {
            throw ToolError(rule);
        }
        path.push_back(part.get<std::string>());
    }
    return path;
}

std::string stringArg(const nlohmann::json& args, const char* key) {
    const auto it = args.find(key);
    if (it == args.end() || !it->is_string() || it->get<std::string>().empty()) {
        throw ToolError(std::string("\"") + key + "\" must be a non-empty string");
    }
    return it->get<std::string>();
}

ToolResult done(nlohmann::json structured, const nlohmann::json& notes) {
    if (!notes.empty()) {
        structured["notes"] = notes;
    }
    return {.structured = std::move(structured), .text = "", .isError = false};
}

Write::Write(McpContext& context) : session_(context.session()) {
    connection_ = QObject::connect(&session_, &ui::CollectionSession::problem,
                                   [this](const QString& m) { problems_ << m; });
}

Write::~Write() { QObject::disconnect(connection_); }

nlohmann::json Write::finish(bool ok, const std::string& fallback) {
    const bool saved = session_.flush();
    if (!ok || !saved) {
        throw ToolError(problems_.isEmpty() ? fallback : problems_.first().toStdString());
    }
    nlohmann::json notes = nlohmann::json::array();
    for (const QString& p : problems_) {
        notes.push_back(p.toStdString());
    }
    return notes;
}

std::string shownPath(const core::ItemPath& path) {
    std::string out;
    for (const std::string& part : path) {
        out += (out.empty() ? "" : "/") + part;
    }
    return out;
}

void addTools(Server& server, McpContext& context) {
    addReadTools(server, context);
    addWriteTools(server, context);
    addVariableTools(server, context);
    addCheckTools(server, context);
    addSendTools(server, context);
}

} // namespace mr::mcp
