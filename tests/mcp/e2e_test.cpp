#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QList>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

using nlohmann::json;

/// The app binary run with `--mcp`, in a sandboxed home, fed `lines`; returns stdout.
QByteArray runMcp(const QTemporaryDir& tmp, const QString& dir, const std::vector<json>& lines) {
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("HOME", tmp.path());
    env.insert("XDG_CONFIG_HOME", tmp.path() + "/config");
    env.insert("XDG_DATA_HOME", tmp.path() + "/data");
    p.setProcessEnvironment(env);
    p.start(QString::fromUtf8(MR_APP_BINARY), {"--mcp", dir});
    EXPECT_TRUE(p.waitForStarted(10000));
    for (const json& line : lines) {
        p.write(QByteArray::fromStdString(line.dump() + "\n"));
    }
    p.closeWriteChannel();
    EXPECT_TRUE(p.waitForFinished(30000));
    EXPECT_EQ(p.exitCode(), 0) << p.readAllStandardError().toStdString();
    return p.readAllStandardOutput();
}

json call(int id, const std::string& name, const json& args) {
    return {{"jsonrpc", "2.0"},
            {"id", id},
            {"method", "tools/call"},
            {"params", {{"name", name}, {"arguments", args}}}};
}

const json kInit = {{"jsonrpc", "2.0"},
                    {"id", 1},
                    {"method", "initialize"},
                    {"params",
                     {{"protocolVersion", "2025-06-18"},
                      {"capabilities", json::object()},
                      {"clientInfo", {{"name", "test"}, {"version", "1"}}}}}};

} // namespace

TEST(McpEndToEnd, CreatesRequestOnDisk) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString dir = tmp.path() + "/pets";
    ASSERT_TRUE(QDir().mkpath(dir));
    const QByteArray out =
        runMcp(tmp, dir,
               {kInit,
                {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}},
                call(2, "create_collection", {{"name", "Pets"}}),
                call(3, "create_request",
                     {{"folder", json::array()},
                      {"name", "List pets"},
                      {"request", {{"method", "GET"}, {"url", "https://x.test/pets"}}}})});
    const QList<QByteArray> lines = out.split('\n');
    ASSERT_GE(lines.size(), 3);
    EXPECT_EQ(json::parse(lines[0].toStdString())["result"]["serverInfo"]["name"],
              "millenium-requester");
    const json created = json::parse(lines[2].toStdString());
    EXPECT_EQ(created["id"], 3);
    EXPECT_FALSE(created["result"].value("isError", false)) << created.dump();
    EXPECT_TRUE(QFile::exists(dir + "/collection.yaml"));
    EXPECT_TRUE(QFile::exists(dir + "/list-pets.request.yaml"));
}

TEST(McpEndToEnd, StdoutIsOnlyJson) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QByteArray out = runMcp(tmp, tmp.path() + "/missing",
                                  {kInit,
                                   call(2, "get_collection", json::object()),
                                   {{"jsonrpc", "2.0"}, {"id", 3}, {"method", "nope"}},
                                   {{"jsonrpc", "2.0"}, {"id", 4}, {"method", "tools/list"}}});
    int replies = 0;
    for (const QByteArray& line : out.split('\n')) {
        if (line.isEmpty()) {
            continue;
        }
        EXPECT_NO_THROW(static_cast<void>(json::parse(line.toStdString()))) << line.toStdString();
        ++replies;
    }
    EXPECT_EQ(replies, 4);
    EXPECT_TRUE(out.endsWith('\n'));
}
