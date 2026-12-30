#include "mr/mcp/protocol.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

using mr::mcp::LineBuffer;
using mr::mcp::Server;
using mr::mcp::ToolResult;
using nlohmann::json;

json call(Server& s, const std::string& line) { return mr::mcp::handleLine(s, line); }

} // namespace

TEST(Protocol, FramingSplitsAndJoins) {
    LineBuffer b;
    EXPECT_TRUE(b.feed("{\"a\":").empty());
    auto lines = b.feed("1}\n{\"b\":2}\r\n{\"c\"");
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(lines[0], "{\"a\":1}");
    EXPECT_EQ(lines[1], "{\"b\":2}");
    lines = b.feed(":3}\n");
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_EQ(lines[0], "{\"c\":3}");
    const std::string big(1 << 20, 'x');
    lines = b.feed(big + "\n");
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_EQ(lines[0].size(), big.size());
    EXPECT_TRUE(b.feed("\n\n").empty()); // blank lines are skipped
}

TEST(Protocol, OverlongLineIsReported) {
    LineBuffer b;
    const std::string chunk(1 << 20, 'x');
    std::vector<std::string> out;
    for (std::size_t i = 0; i <= LineBuffer::kMaxLine / chunk.size(); ++i) {
        for (auto& l : b.feed(chunk)) {
            out.push_back(l);
        }
    }
    for (auto& l : b.feed("\n{}\n")) {
        out.push_back(l);
    }
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0], LineBuffer::kTooLong);
    EXPECT_EQ(out[1], "{}");
}

TEST(Protocol, BadJsonIsParseError) {
    Server s("1.2.3");
    const json r = call(s, "{nope");
    EXPECT_EQ(r["error"]["code"], -32700);
    EXPECT_TRUE(r["id"].is_null());
    EXPECT_EQ(call(s, std::string(LineBuffer::kTooLong))["error"]["message"], "Line too long");
    EXPECT_EQ(call(s, "[1]")["error"]["code"], -32600);
}

TEST(Server, InitializeAnswersInfo) {
    Server s("1.2.3");
    const json r = call(s, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
    EXPECT_EQ(r["jsonrpc"], "2.0");
    EXPECT_EQ(r["id"], 1);
    EXPECT_EQ(r["result"]["serverInfo"]["name"], "millenium-requester");
    EXPECT_EQ(r["result"]["serverInfo"]["version"], "1.2.3");
    EXPECT_EQ(r["result"]["protocolVersion"], "2025-06-18");
    EXPECT_TRUE(r["result"]["capabilities"]["tools"].is_object());
}

TEST(Server, NotificationHasNoReply) {
    Server s("1");
    EXPECT_TRUE(call(s, R"({"jsonrpc":"2.0","method":"notifications/initialized"})").is_null());
}

TEST(Server, UnknownMethod) {
    Server s("1");
    const json r = call(s, R"({"jsonrpc":"2.0","id":"x","method":"nope"})");
    EXPECT_EQ(r["id"], "x");
    EXPECT_EQ(r["error"]["code"], -32601);
}

TEST(Server, PingIsEmpty) {
    Server s("1");
    const json r = call(s, R"({"jsonrpc":"2.0","id":2,"method":"ping"})");
    EXPECT_EQ(r["result"], json::object());
}

TEST(Server, ToolsListAndCall) {
    Server s("1");
    s.addTool({.name = "echo", .description = "Echoes", .inputSchema = {{"type", "object"}}},
              [](const json& args) {
                  return ToolResult{.structured = {{"got", args.value("v", 0)}}, .text = ""};
              });
    s.addTool({.name = "boom", .description = "Throws", .inputSchema = {{"type", "object"}}},
              [](const json&) -> ToolResult { throw std::runtime_error("it broke"); });
    const json list = call(s, R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})");
    ASSERT_EQ(list["result"]["tools"].size(), 2U);
    EXPECT_EQ(list["result"]["tools"][0]["name"], "echo");
    EXPECT_EQ(list["result"]["tools"][0]["inputSchema"]["type"], "object");
    const json r = call(
        s,
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"echo","arguments":{"v":7}}})");
    EXPECT_EQ(r["result"]["structuredContent"]["got"], 7);
    EXPECT_EQ(r["result"]["isError"], false);
    EXPECT_EQ(json::parse(r["result"]["content"][0]["text"].get<std::string>())["got"], 7);
    const json bad =
        call(s, R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"zzz"}})");
    EXPECT_EQ(bad["result"]["isError"], true);
    EXPECT_EQ(bad["result"]["content"][0]["text"], "Unknown tool \"zzz\"");
    const json thrown =
        call(s, R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"boom"}})");
    EXPECT_EQ(thrown["result"]["isError"], true);
    EXPECT_EQ(thrown["result"]["content"][0]["text"], "it broke");
    const json noName = call(s, R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{}})");
    EXPECT_EQ(noName["error"]["code"], -32602);
    const ToolResult f = mr::mcp::fail("nope");
    EXPECT_TRUE(f.isError);
    EXPECT_EQ(f.text, "nope");
}
