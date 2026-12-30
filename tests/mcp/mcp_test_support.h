/// @file
/// Helpers of the MCP tool tests: a temp collection, a server with the tools, and tool calls.
#pragma once

#include "mr/mcp/protocol.h"
#include "tools.h"

#include <QSettings>
#include <QString>
#include <QTemporaryDir>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace mr::mcp::test {

/// A server with every tool over `dir`, with its own settings file.
struct Harness {
    explicit Harness(const QString& dir, const QString& iniPath)
        : settings(iniPath, QSettings::IniFormat), context(dir, &settings), server("9.9.9") {
        addTools(server, context);
    }

    /// Calls `name` with `args`; the `result` object of the reply.
    nlohmann::json call(const std::string& name, nlohmann::json args = nlohmann::json::object()) {
        const nlohmann::json reply =
            server.handle({{"jsonrpc", "2.0"},
                           {"id", ++id},
                           {"method", "tools/call"},
                           {"params", {{"name", name}, {"arguments", args}}}});
        return reply.at("result");
    }

    /// The structured result of a call that must succeed.
    nlohmann::json ok(const std::string& name, nlohmann::json args = nlohmann::json::object()) {
        nlohmann::json r = call(name, std::move(args));
        EXPECT_FALSE(r.value("isError", false)) << name << ": " << r.dump();
        return r.value("structuredContent", nlohmann::json());
    }

    /// The error text of a call that must fail.
    std::string error(const std::string& name, nlohmann::json args = nlohmann::json::object()) {
        nlohmann::json r = call(name, std::move(args));
        EXPECT_TRUE(r.value("isError", false)) << name << ": " << r.dump();
        return r["content"][0].value("text", std::string());
    }

    QSettings settings;
    McpContext context;
    Server server;
    int id = 0;
};

inline std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

} // namespace mr::mcp::test
