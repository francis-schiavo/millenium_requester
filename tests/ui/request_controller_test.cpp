#include "mr/core/collection.h"
#include "mr/core/inherit.h"
#include "mr/ui/request_controller.h"
#include "send_prepare.h"

#include <QDir>
#include <QTemporaryDir>
#include <atomic>
#include <fstream>
#include <gtest/gtest.h>
#include <mutex>
#include <qt_wait.h>
#include <test_server.h>

namespace {

namespace core = mr::core;
using mr::ui::RequestController;

/// What the controller reported for one send.
struct Outcome {
    bool done = false;
    bool ok = false;
    QString message;
};

void track(RequestController& controller, Outcome& outcome) {
    QObject::connect(&controller, &RequestController::finished, &controller,
                     [&outcome](const core::Response&) { outcome = {true, true, {}}; });
    QObject::connect(&controller, &RequestController::failed, &controller,
                     [&outcome](const QString& message) { outcome = {true, false, message}; });
}

/// Records what the last request carried.
struct Seen {
    std::mutex mutex;
    std::string authorization;
    std::string apiKey;
    std::string body;
    std::string contentType;
    std::atomic<int> count{0};
};

void addEcho(TestServer& s, Seen& seen) {
    s.server().Post("/echo", [&seen](const httplib::Request& req, httplib::Response& res) {
        const std::lock_guard<std::mutex> lock(seen.mutex);
        seen.authorization = req.get_header_value("Authorization");
        seen.apiKey = req.get_header_value("X-Api-Key");
        seen.body = req.body;
        seen.contentType = req.get_header_value("Content-Type");
        ++seen.count;
        res.set_content("ok", "text/plain");
    });
}

void write(const QString& path, const std::string& bytes) {
    std::ofstream out(path.toStdString(), std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

TEST(RequestController, EffectiveAuthAndOptionsAreApplied) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    // The collection's bearer auth and a folder's timeout, as the session would compute them.
    core::Collection collection;
    collection.name = "c";
    collection.auth.kind = core::AuthKind::Bearer;
    collection.auth.token = "{{tok}}";
    const auto folder = *core::addFolder(collection, {}, "api");
    core::Folder* api = &collection.root.folders.front();
    api->defaults.timeoutMs = 5000;
    core::addRequest(collection, folder, "post", core::Request{});
    const core::ItemPath path{"api", "post"};
    const core::Auth auth = core::effectiveAuth(collection, path);
    const core::Options options = core::effectiveOptions(collection, path);
    ASSERT_EQ(options.timeoutMs, 5000);

    core::Request request;
    request.method = "POST";
    request.url = s.url("/echo");
    core::VariableScopes scopes;
    scopes.push({{"tok", "abc123"}});
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, scopes, auth, options);
    ASSERT_TRUE(waitFor([&] { return outcome.done; }, [&] { return outcome.message; }));
    ASSERT_TRUE(outcome.ok) << outcome.message.toStdString();
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_EQ(seen.authorization, "Bearer abc123");
}

TEST(RequestController, UnresolvedVariableInEffectiveAuthSendsNothing) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    core::Auth auth;
    auth.kind = core::AuthKind::Bearer;
    auth.token = "{{missing}}";
    core::Request request;
    request.method = "POST";
    request.url = s.url("/echo");
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, core::VariableScopes{}, auth, core::Options{});
    ASSERT_TRUE(outcome.done);
    EXPECT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.message, "Unresolved variable: missing");
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(RequestController, RelativeFilePathResolvesAgainstCollection) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ASSERT_TRUE(QDir(dir.path()).mkpath("files"));
    // A non-ASCII name checks that the path goes through UTF-8, not the ANSI code page.
    const QString name = QString::fromUtf8("files/d\xC3\xA4ta.bin");
    write(dir.filePath(name), std::string("rel\0bytes", 9));

    core::Request request;
    request.method = "POST";
    request.url = s.url("/echo");
    request.body.kind = core::BodyKind::File;
    request.body.filePath = name.toStdString(); // QString::toStdString is UTF-8 here, '/' kept
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, core::VariableScopes{}, core::Auth{}, core::Options{}, dir.path());
    ASSERT_TRUE(waitFor([&] { return outcome.done; }, [&] { return outcome.message; }));
    ASSERT_TRUE(outcome.ok) << outcome.message.toStdString();
    {
        const std::lock_guard<std::mutex> lock(seen.mutex);
        EXPECT_EQ(seen.body, std::string("rel\0bytes", 9));
    }

    // A scratch tab (no collection folder) uses the path as given: a relative one is missing.
    Outcome scratch;
    RequestController second;
    track(second, scratch);
    second.send(request, core::VariableScopes{}, core::Auth{}, core::Options{});
    ASSERT_TRUE(waitFor([&] { return scratch.done; }, [&] { return scratch.message; }));
    EXPECT_FALSE(scratch.ok);
    EXPECT_TRUE(scratch.message.startsWith("Cannot read file ")) << scratch.message.toStdString();

    // An absolute path is not touched, whatever the collection folder.
    Outcome absolute;
    RequestController third;
    track(third, absolute);
    request.body.filePath = QDir(dir.path()).absoluteFilePath(name).toStdString();
    third.send(request, core::VariableScopes{}, core::Auth{}, core::Options{}, "/nonexistent");
    ASSERT_TRUE(waitFor([&] { return absolute.done; }, [&] { return absolute.message; }));
    EXPECT_TRUE(absolute.ok) << absolute.message.toStdString();
}

TEST(SendPrepare, AbsolutizeUsesNativeSeparatorsForRelativePathsOnly) {
    core::Request request;
    request.body.kind = core::BodyKind::Multipart;
    request.body.fields = {{"text", "a/b", true, false, ""},
                           {"rel", "sub/f.txt", true, true, ""},
                           {"abs", "/abs/f.txt", true, true, ""}};
    mr::ui::detail::absolutizePaths(request, "/base");
    EXPECT_EQ(request.body.fields[0].value, "a/b");
    EXPECT_EQ(request.body.fields[2].value, "/abs/f.txt");
    const std::string joined = request.body.fields[1].value;
    EXPECT_EQ(joined.rfind("/base", 0), 0U) << joined;
    EXPECT_NE(joined.find("f.txt"), std::string::npos);
    EXPECT_EQ(joined, QDir::toNativeSeparators("/base/sub/f.txt").toStdString());
}

TEST(SendPrepare, OptionsMapToTransportOptionsWithDefaults) {
    const auto defaults = mr::ui::detail::toSendOptions({});
    EXPECT_TRUE(defaults.followRedirects);
    EXPECT_TRUE(defaults.verifyTls);
    EXPECT_EQ(defaults.timeout.count(), 30000);
    EXPECT_EQ(defaults.proxy, mr::http::SendOptions::Proxy::System);
    core::Options options;
    options.followRedirects = false;
    options.timeoutMs = 0;
    options.verifyTls = false;
    options.clientCert = "c.pem";
    options.clientKey = "k.pem";
    options.clientKeyPassphrase = "pw";
    options.proxy = core::ProxyMode::Manual;
    options.proxyUrl = "http://p:8080";
    const auto mapped = mr::ui::detail::toSendOptions(options);
    EXPECT_FALSE(mapped.followRedirects);
    EXPECT_FALSE(mapped.verifyTls);
    EXPECT_EQ(mapped.timeout.count(), 0);
    EXPECT_EQ(mapped.clientCert, "c.pem");
    EXPECT_EQ(mapped.clientKey, "k.pem");
    EXPECT_EQ(mapped.clientKeyPassphrase, "pw");
    EXPECT_EQ(mapped.proxy, mr::http::SendOptions::Proxy::Manual);
    EXPECT_EQ(mapped.proxyUrl, "http://p:8080");
}

TEST(SendPrepare, SystemProxyLookupDoesNotCrashAndKeepsOtherModes) {
    auto system = mr::ui::detail::toSendOptions({});
    mr::ui::detail::useSystemProxy(system, "http://127.0.0.1/x");
    // Whatever the machine's settings say, the result is a usable mode.
    EXPECT_TRUE(system.proxy == mr::http::SendOptions::Proxy::System ||
                (system.proxy == mr::http::SendOptions::Proxy::Manual && !system.proxyUrl.empty()));
    core::Options none;
    none.proxy = core::ProxyMode::None;
    auto unchanged = mr::ui::detail::toSendOptions(none);
    mr::ui::detail::useSystemProxy(unchanged, "http://127.0.0.1/x");
    EXPECT_EQ(unchanged.proxy, mr::http::SendOptions::Proxy::None);
    auto garbage = mr::ui::detail::toSendOptions({});
    mr::ui::detail::useSystemProxy(garbage, "");
}
