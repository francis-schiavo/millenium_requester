#include "mr/mcp/protocol.h"

#include <cstddef>
#include <exception>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::mcp {

namespace {

using nlohmann::json;

json errorReply(const json& id, int code, std::string message) {
    return {{"jsonrpc", "2.0"},
            {"id", id},
            {"error", {{"code", code}, {"message", std::move(message)}}}};
}

json resultReply(const json& id, json result) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

json toolReply(const ToolResult& r) {
    json out;
    const std::string text =
        !r.text.empty() || r.structured.is_null()
            ? r.text
            : r.structured.dump(-1, ' ', false, json::error_handler_t::replace);
    out["content"] = json::array({{{"type", "text"}, {"text", text}}});
    if (r.structured.is_object()) {
        out["structuredContent"] = r.structured;
    }
    out["isError"] = r.isError;
    return out;
}

} // namespace

std::vector<std::string> LineBuffer::feed(std::string_view bytes) {
    std::vector<std::string> out;
    while (!bytes.empty()) {
        const std::size_t nl = bytes.find('\n');
        const std::string_view part = bytes.substr(0, nl);
        if (!overlong_) {
            if (pending_.size() + part.size() > kMaxLine) {
                overlong_ = true;
                pending_.clear();
                pending_.shrink_to_fit();
            } else {
                pending_.append(part);
            }
        }
        if (nl == std::string_view::npos) {
            break;
        }
        bytes.remove_prefix(nl + 1);
        if (overlong_) {
            out.emplace_back(kTooLong);
            overlong_ = false;
        } else {
            if (!pending_.empty() && pending_.back() == '\r') {
                pending_.pop_back();
            }
            if (!pending_.empty()) {
                out.push_back(std::move(pending_));
            }
        }
        pending_.clear();
    }
    return out;
}

ToolResult fail(std::string message) {
    return ToolResult{.structured = nullptr, .text = std::move(message), .isError = true};
}

Server::Server(std::string version) : version_(std::move(version)) {}

void Server::addTool(ToolSpec spec, Tool tool) {
    for (auto& [s, t] : tools_) {
        if (s.name == spec.name) {
            s = std::move(spec);
            t = std::move(tool);
            return;
        }
    }
    tools_.emplace_back(std::move(spec), std::move(tool));
}

json Server::callTool(const json& params, bool& badParams) {
    if (!params.is_object() || !params.contains("name") || !params["name"].is_string()) {
        badParams = true;
        return nullptr;
    }
    const std::string name = params["name"].get<std::string>();
    const json args = params.contains("arguments") && params["arguments"].is_object()
                          ? params["arguments"]
                          : json::object();
    for (const auto& [spec, tool] : tools_) {
        if (spec.name == name) {
            try {
                return toolReply(tool(args));
            } catch (const std::exception& e) {
                return toolReply(fail(e.what()));
            }
        }
    }
    return toolReply(fail("Unknown tool \"" + name + "\""));
}

json Server::handle(const json& message) {
    if (!message.is_object() || !message.contains("method") || !message["method"].is_string()) {
        return errorReply(message.is_object() && message.contains("id") ? message["id"] : json(),
                          -32600, "Invalid Request");
    }
    if (!message.contains("id")) {
        return nullptr; // a notification: nothing to answer
    }
    const json& id = message["id"];
    const std::string method = message["method"].get<std::string>();
    const json params = message.value("params", json::object());
    if (method == "initialize") {
        return resultReply(id, {{"protocolVersion", kProtocolVersion},
                                {"capabilities", {{"tools", json::object()}}},
                                {"serverInfo", {{"name", kServerName}, {"version", version_}}}});
    }
    if (method == "ping") {
        return resultReply(id, json::object());
    }
    if (method == "tools/list") {
        json list = json::array();
        for (const auto& [spec, tool] : tools_) {
            list.push_back({{"name", spec.name},
                            {"description", spec.description},
                            {"inputSchema", spec.inputSchema}});
        }
        return resultReply(id, {{"tools", list}});
    }
    if (method == "tools/call") {
        bool bad = false;
        json result = callTool(params, bad);
        if (bad) {
            return errorReply(id, -32602, "Invalid params: tools/call needs a tool name");
        }
        return resultReply(id, std::move(result));
    }
    return errorReply(id, -32601, "Method not found: " + method);
}

json handleLine(Server& server, std::string_view line) {
    if (line == LineBuffer::kTooLong) {
        return errorReply(nullptr, -32700, "Line too long");
    }
    json message = json::parse(line, nullptr, false);
    if (message.is_discarded()) {
        return errorReply(nullptr, -32700, "Parse error");
    }
    return server.handle(message);
}

} // namespace mr::mcp
