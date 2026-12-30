#include "tools.h"

#include "mr/core/collection.h"
#include "mr/mcp/protocol.h"
#include "mr/ui/collection_session.h"

#include <QSettings>
#include <QString>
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

bool McpContext::reopen() {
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
}

} // namespace mr::mcp
