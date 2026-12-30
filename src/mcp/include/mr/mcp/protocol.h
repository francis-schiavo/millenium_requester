/// @file
/// The Qt-free part of the MCP server: newline-delimited JSON-RPC 2.0 framing, the MCP methods
/// (`initialize`, `ping`, `tools/list`, `tools/call`) and the tool registry.
#pragma once

#include <cstddef>
#include <functional>
#include <nlohmann/json.hpp> // IWYU pragma: keep (json_fwd is ignored by the include check)
#include <string>
#include <string_view>
#include <vector>

namespace mr::mcp {

/// The MCP protocol version the server speaks.
inline constexpr auto kProtocolVersion = "2025-06-18";
/// The server name in `initialize`'s `serverInfo`.
inline constexpr auto kServerName = "millenium-requester";

/// Splits a byte stream into lines: `\n` ends a line, a `\r` before it is dropped, blank lines are
/// skipped. A line longer than `kMaxLine` bytes is replaced by `kTooLong` (its bytes are dropped
/// as they arrive, so memory stays bounded).
class LineBuffer {
  public:
    /// The longest line kept: 16 MiB.
    static constexpr std::size_t kMaxLine = std::size_t{16} << 20;
    /// What `feed` returns in place of an overlong line.
    static constexpr std::string_view kTooLong = "\x01line-too-long";

    /// Adds `bytes` and returns the lines they complete, in order.
    std::vector<std::string> feed(std::string_view bytes);

  private:
    std::string pending_;
    bool overlong_ = false;
};

/// One tool as `tools/list` shows it.
struct ToolSpec {
    std::string name;
    std::string description;
    /// The JSON Schema of the `arguments` object.
    nlohmann::json inputSchema;
};

/// What a tool call returns. The `content` text is `text`, or `structured` dumped when `text` is
/// empty; `structured` (when not null) is also sent as `structuredContent`.
struct ToolResult {
    nlohmann::json structured;
    std::string text;
    bool isError = false;
};

/// A failed tool call: `isError` with `message` as its only text.
ToolResult fail(std::string message);

/// The JSON-RPC dispatcher and tool registry. Not thread-safe: call it from one thread.
class Server {
  public:
    /// The handler of one tool; it may throw `std::exception`, which becomes `fail(what())`.
    using Tool = std::function<ToolResult(const nlohmann::json& arguments)>;

    /// A server that reports `version` in `initialize`.
    explicit Server(std::string version);

    /// Adds (or replaces, by name) a tool; `tools/list` lists them in the order first added.
    void addTool(ToolSpec spec, Tool tool);

    /// Answers one parsed JSON-RPC message: the reply, or null for a notification. Errors:
    /// `-32600` (not a request object), `-32601` (unknown method), `-32602` (bad params).
    nlohmann::json handle(const nlohmann::json& message);

  private:
    nlohmann::json callTool(const nlohmann::json& params, bool& badParams);

    std::string version_;
    std::vector<std::pair<ToolSpec, Tool>> tools_;
};

/// Parses `line` and answers it with `server`: `-32700` for bad JSON (`Parse error`) or for
/// `LineBuffer::kTooLong` (`Line too long`), else `server.handle`.
nlohmann::json handleLine(Server& server, std::string_view line);

} // namespace mr::mcp
