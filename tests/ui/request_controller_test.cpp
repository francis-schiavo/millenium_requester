#include "mr/core/collection.h"
#include "mr/core/inherit.h"
#include "mr/ui/request_controller.h"
#include "send_prepare.h"

#include <QDir>
#include <QTemporaryDir>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mutex>
#include <optional>
#include <qt_wait.h>
#include <regex>
#include <string>
#include <test_server.h>
#include <thread>
#include <vector>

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

/// A send context with `auth`, `options`, `dir` and `collection` as the collection variables.
mr::ui::SendContext contextWith(const core::Auth& auth, const core::Options& options,
                                const QString& dir = {}, core::VariableMap collection = {}) {
    mr::ui::SendContext context;
    context.auth = auth;
    context.options = options;
    context.collectionDir = dir;
    context.scopeValues.collection = std::move(collection);
    return context;
}

void write(const QString& path, const std::string& bytes) {
    std::ofstream out(std::filesystem::path(path.toStdU16String()), std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

TEST(RequestController, EffectiveAuthAndOptionsAreApplied) {
    Seen seen;
    TestServer s;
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
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, contextWith(auth, options, {}, {{"tok", "abc123"}}));
    ASSERT_TRUE(waitFor([&] { return outcome.done; }, [&] { return outcome.message; }));
    ASSERT_TRUE(outcome.ok) << outcome.message.toStdString();
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_EQ(seen.authorization, "Bearer abc123");
}

TEST(RequestController, UnresolvedVariableInEffectiveAuthSendsNothing) {
    Seen seen;
    TestServer s;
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
    controller.send(request, contextWith(auth, core::Options{}));
    ASSERT_TRUE(outcome.done);
    EXPECT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.message, "Unresolved variable: missing");
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(RequestController, RelativeFilePathResolvesAgainstCollection) {
    Seen seen;
    TestServer s;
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
    controller.send(request, contextWith(core::Auth{}, core::Options{}, dir.path()));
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
    second.send(request, contextWith(core::Auth{}, core::Options{}));
    ASSERT_TRUE(waitFor([&] { return scratch.done; }, [&] { return scratch.message; }));
    EXPECT_FALSE(scratch.ok);
    EXPECT_TRUE(scratch.message.startsWith("Cannot read file ")) << scratch.message.toStdString();

    // An absolute path is not touched, whatever the collection folder.
    Outcome absolute;
    RequestController third;
    track(third, absolute);
    request.body.filePath = QDir(dir.path()).absoluteFilePath(name).toStdString();
    third.send(request, contextWith(core::Auth{}, core::Options{}, "/nonexistent"));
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

TEST(SendPrepare, UnusedFieldsDoNotBlockSend) {
    namespace detail = mr::ui::detail;
    core::Auth auth;
    auth.kind = core::AuthKind::Bearer;
    auth.token = "t";
    auth.password = "{{old}}";
    core::Options options;
    options.proxy = core::ProxyMode::System;
    options.proxyUrl = "http://{{gone}}";
    const auto prepared =
        detail::prepareRequest(core::Request{}, core::VariableScopes{}, auth, options, QString());
    EXPECT_TRUE(prepared.unresolved.empty());
    options.proxy = core::ProxyMode::Manual;
    const auto manual =
        detail::prepareRequest(core::Request{}, core::VariableScopes{}, auth, options, QString());
    EXPECT_EQ(manual.unresolved, std::vector<std::string>{"gone"});
}

TEST(RequestController, HeaderValueWithLineBreakFromVariableIsRefused) {
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    core::Request request;
    request.method = "POST";
    request.url = s.url("/echo");
    request.headers.push_back({"X-Ok", "{{evil}}", true});
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, contextWith(core::Auth{}, core::Options{}, {},
                                         core::VariableMap{{"evil", "a\r\nX-Evil: 1"}}));
    ASSERT_TRUE(outcome.done);
    EXPECT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.message,
              "Header \"X-Ok\" contains a line break; not sent (check the variables it uses)");
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(SendPrepare, HeaderNameOrValueWithControlCharacterIsReported) {
    namespace detail = mr::ui::detail;
    core::Request request;
    request.headers.push_back({"X-Off", "a\nb", false});
    auto prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{},
                                           core::Options{}, QString());
    EXPECT_TRUE(prepared.badHeader.empty());
    request.headers.push_back({"X-Nul", std::string("a\0b", 3), true});
    prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{},
                                      core::Options{}, QString());
    EXPECT_EQ(prepared.badHeader, "X-Nul");
    EXPECT_EQ(detail::refusalMessage(prepared), "Header \"X-Nul\" contains a line break; not sent");
}

TEST(SendPrepare, BadHeaderNameIsShownOnOneLine) {
    namespace detail = mr::ui::detail;
    core::Request request;
    request.headers.push_back({"X-A\r\nX-B", "v", true});
    const auto prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{},
                                                 core::Options{}, QString());
    EXPECT_FALSE(prepared.badHeaderUsesVariables);
    EXPECT_EQ(detail::refusalMessage(prepared),
              QString("Header \"X-A\u23CEX-B\" contains a line break; not sent"));
}

TEST(SendPrepare, BadAuthHeaderFromVariableSaysToCheckTheVariables) {
    namespace detail = mr::ui::detail;
    core::Request request;
    core::Auth auth;
    auth.kind = core::AuthKind::Bearer;
    auth.token = "{{token}}";
    core::VariableScopes scopes;
    scopes.push(core::VariableMap{{"token", "abc\n"}});
    const auto prepared = detail::prepareRequest(request, scopes, auth, core::Options{}, QString());
    EXPECT_EQ(prepared.badHeader, "Authorization");
    EXPECT_EQ(detail::refusalMessage(prepared), "Header \"Authorization\" contains a line break; "
                                                "not sent (check the variables it uses)");
}

TEST(RequestController, DestroyedMidSendStillAppliesTheEditsOfItsScripts) {
    std::atomic<int> hits{0};
    TestServer server;
    server.server().Get("/slow", [&hits](const httplib::Request&, httplib::Response& res) {
        ++hits;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        res.set_content("ok", "text/plain");
    });
    std::vector<core::VariableEdit> applied;
    int calls = 0;
    {
        RequestController controller;
        mr::ui::SendContext context;
        context.hasEnvironment = true;
        context.preScripts = {{"Request pre-request", "one.pre.js", "env.set('v', '1');"}};
        context.applyEdits = [&](std::vector<core::VariableEdit> edits) -> std::string {
            applied = std::move(edits);
            ++calls;
            return {};
        };
        core::Request request;
        request.url = server.url("/slow");
        controller.send(request, context);
        ASSERT_TRUE(waitFor([&] { return hits.load() == 1; }, [] { return QString("no hit"); }));
    } // destroyed with the request in flight: cancelled, and the edits still go out
    EXPECT_EQ(calls, 1);
    ASSERT_EQ(applied.size(), 1U);
    EXPECT_EQ(applied[0].name, "v");
    EXPECT_EQ(applied[0].value, std::optional<std::string>("1"));
}

namespace {

namespace detail = mr::ui::detail;

/// Records the paths and the `X-T` header of what reaches `GET /f/...`.
struct SeenPaths {
    std::mutex mutex;
    std::vector<std::string> paths;
    std::vector<std::string> headers;

    void attach(TestServer& s) {
        s.server().Get(R"(/f/(.*))", [this](const httplib::Request& req, httplib::Response& res) {
            const std::lock_guard<std::mutex> lock(mutex);
            paths.push_back(req.matches[1].str());
            headers.push_back(req.get_header_value("X-T"));
            res.set_content("ok", "text/plain");
        });
    }
};

/// True when `text` is a lower-case version 4 UUID.
bool isUuidV4(const std::string& text) {
    static const std::regex kUuid(
        "[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}");
    return std::regex_match(text, kUuid);
}

} // namespace

TEST(SendPrepare, FolderNamesRunFromTheRequestUpToTheCollection) {
    core::Collection c;
    c.name = "Petstore";
    const auto pets = *core::addFolder(c, {}, "Pets");
    const auto cats = *core::addFolder(c, pets, "Big Cats");
    const auto deep = *core::addRequest(c, cats, "get", core::Request{});
    const auto top = *core::addRequest(c, {}, "top", core::Request{});
    EXPECT_EQ(detail::folderNamesOf(c, deep),
              (std::vector<std::string>{"Big Cats", "Pets", "Petstore"}));
    EXPECT_EQ(detail::folderNamesOf(c, top), (std::vector<std::string>{"Petstore"}));
    // A folder that is gone (an orphaned tab) shows as its slug.
    EXPECT_EQ(detail::folderNamesOf(c, {"gone", "get"}),
              (std::vector<std::string>{"gone", "Petstore"}));
}

TEST(SendPrepare, FunctionsResolveOnSend) {
    SeenPaths seen;
    TestServer s;
    seen.attach(s);
    core::Request request;
    request.url = "{{base}}/f/{{ParentDir(0)}}/{{Uuidv4}}";
    mr::ui::SendContext context =
        contextWith(core::Auth{}, core::Options{}, {}, {{"base", s.url("")}});
    context.folderNames = {"Pets", "Petstore"};
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, context);
    ASSERT_TRUE(waitFor([&] { return outcome.done; }, [&] { return outcome.message; }));
    ASSERT_TRUE(outcome.ok) << outcome.message.toStdString();
    const std::lock_guard<std::mutex> lock(seen.mutex);
    ASSERT_EQ(seen.paths.size(), 1U);
    ASSERT_TRUE(seen.paths[0].starts_with("Pets/")) << seen.paths[0];
    EXPECT_TRUE(isUuidV4(seen.paths[0].substr(5))) << seen.paths[0];
}

TEST(SendPrepare, FunctionErrorRefusesSend) {
    core::FunctionContext inCollection;
    inCollection.folderNames = {"Pets", "Petstore"};
    core::Request request;
    request.url = "http://127.0.0.1:1/{{ParentDir(5)}}";
    auto prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{},
                                           core::Options{}, QString(), {}, &inCollection);
    EXPECT_EQ(detail::refusalMessage(prepared),
              "Function {{ParentDir(5)}}: ParentDir(5) is above the collection");

    // Two errors, one in an option field (the client certificate path).
    core::Options options;
    options.clientCert = "{{Timestamp(\"week\")}}.pem";
    prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{}, options,
                                      QString(), {}, &inCollection);
    EXPECT_EQ(detail::refusalMessage(prepared),
              "Function {{ParentDir(5)}}: ParentDir(5) is above the collection (and 1 more)");
    ASSERT_EQ(prepared.functionErrors.size(), 2U);
    EXPECT_EQ(prepared.functionErrors[1].text, "Timestamp(\"week\")");

    // A long call text is cut at 60 characters.
    const std::string longCall = "Timestamp(\"" + std::string(200, 'x') + "\")";
    request.url = "http://127.0.0.1:1/{{" + longCall + "}}";
    prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{},
                                      core::Options{}, QString(), {}, &inCollection);
    const QString message = detail::refusalMessage(prepared);
    EXPECT_TRUE(message.startsWith("Function {{" + QString::fromStdString(longCall.substr(0, 60)) +
                                   QString::fromUtf8("\xE2\x80\xA6}}: ")))
        << message.toStdString();

    // Unresolved variables come first.
    request.url = "{{missing}}/{{ParentDir(5)}}";
    prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{},
                                      core::Options{}, QString(), {}, &inCollection);
    EXPECT_EQ(detail::refusalMessage(prepared), "Unresolved variable: missing");

    // A scratch tab: no folders.
    const core::FunctionContext scratch;
    request.url = "http://127.0.0.1:1/{{ParentDir(0)}}";
    prepared = detail::prepareRequest(request, core::VariableScopes{}, core::Auth{},
                                      core::Options{}, QString(), {}, &scratch);
    EXPECT_EQ(detail::refusalMessage(prepared),
              "Function {{ParentDir(0)}}: ParentDir needs a request in a collection");
}

TEST(RequestController, UnknownFunctionRefusesSend) {
    SeenPaths seen;
    TestServer s;
    seen.attach(s);
    core::Request request;
    request.url = s.url("/f/") + "{{Foo}}";
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, contextWith(core::Auth{}, core::Options{}));
    ASSERT_TRUE(waitFor([&] { return outcome.done; }, [&] { return outcome.message; }));
    EXPECT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.message, "Function {{Foo}}: Unknown function Foo");

    // Also with a pre-request script (the refusal then comes from the worker), and in the
    // proxy URL of Manual mode.
    mr::ui::SendContext context = contextWith(core::Auth{}, core::Options{});
    context.preScripts = {{"Request pre-request", "one.pre.js", "let x = 1;"}};
    context.options.proxy = core::ProxyMode::Manual;
    context.options.proxyUrl = "http://{{Proxy}}:3128";
    request.url = s.url("/f/x");
    Outcome second;
    RequestController other;
    track(other, second);
    other.send(request, context);
    ASSERT_TRUE(waitFor([&] { return second.done; }, [&] { return second.message; }));
    EXPECT_EQ(second.message, "Function {{Proxy}}: Unknown function Proxy");
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_TRUE(seen.paths.empty());
}

TEST(SendPrepare, CopyAsCurlKeepsFunctions) {
    core::VariableMap collection{{"base", "http://127.0.0.1:1"}};
    core::ScopeValues values;
    values.collection = collection;
    core::Request request;
    request.url = "{{base}}/{{Uuidv4}}/{{ParentDir(9)}}";
    const auto prepared = detail::prepareRequest(request, core::toScopes(values), core::Auth{},
                                                 core::Options{}, QString());
    EXPECT_EQ(prepared.request.url, "http://127.0.0.1:1/{{Uuidv4}}/{{ParentDir(9)}}");
    EXPECT_TRUE(prepared.functionErrors.empty());
    EXPECT_TRUE(detail::refusalMessage(prepared).isEmpty());
}

TEST(SendPrepare, OneInstantPerSend) {
    SeenPaths seen;
    TestServer s;
    seen.attach(s);
    core::Request request;
    request.url = s.url("/f/") + "{{Timestamp(\"iso_ms\")}}";
    mr::ui::SendContext context = contextWith(core::Auth{}, core::Options{});
    // The script takes a few milliseconds, so a second instant would differ.
    context.preScripts = {{"Request pre-request", "one.pre.js",
                           "const start = Date.now(); while (Date.now() - start < 20) {}\n"
                           "req.headers.set('X-T', Timestamp('iso_ms'));"}};
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request, context);
    ASSERT_TRUE(waitFor([&] { return outcome.done; }, [&] { return outcome.message; }));
    ASSERT_TRUE(outcome.ok) << outcome.message.toStdString();
    const std::lock_guard<std::mutex> lock(seen.mutex);
    ASSERT_EQ(seen.paths.size(), 1U);
    EXPECT_EQ(seen.headers[0].size(), 24U) << seen.headers[0];
    EXPECT_EQ(seen.paths[0], seen.headers[0]);
}

TEST(RequestController, BodyFilePathWithDotDotIsJoinedToTheCollectionFolder) {
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ASSERT_TRUE(QDir(dir.path()).mkpath("collection/sub"));
    write(dir.filePath("shared.bin"), "beside the collection");
    write(dir.filePath("collection/sub/inner.bin"), "inside");

    // `..` steps out of the collection folder: the path is joined as typed, never refused.
    core::Request request;
    request.method = "POST";
    request.url = s.url("/echo");
    request.body.kind = core::BodyKind::File;
    request.body.filePath = "../shared.bin";
    RequestController controller;
    Outcome outcome;
    track(controller, outcome);
    controller.send(request,
                    contextWith(core::Auth{}, core::Options{}, dir.filePath("collection")));
    ASSERT_TRUE(waitFor([&] { return outcome.done; }, [&] { return outcome.message; }));
    ASSERT_TRUE(outcome.ok) << outcome.message.toStdString();
    {
        const std::lock_guard<std::mutex> lock(seen.mutex);
        EXPECT_EQ(seen.body, "beside the collection");
    }

    // A `..` in the middle resolves too.
    request.body.filePath = "sub/../sub/inner.bin";
    Outcome inner;
    RequestController second;
    track(second, inner);
    second.send(request, contextWith(core::Auth{}, core::Options{}, dir.filePath("collection")));
    ASSERT_TRUE(waitFor([&] { return inner.done; }, [&] { return inner.message; }));
    ASSERT_TRUE(inner.ok) << inner.message.toStdString();
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_EQ(seen.body, "inside");
}
