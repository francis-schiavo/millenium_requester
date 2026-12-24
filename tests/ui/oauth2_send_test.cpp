#include "collection_wiring.h"
#include "mr/core/oauth2.h"
#include "mr/storage/app_data.h"
#include "mr/storage/store.h"
#include "mr/storage/tokens.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/runner_window.h"
#include "token_broker.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QUrl>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <string>
#include <test_server.h>
#include <thread>
#include <vector>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionTree;
using mr::ui::CollectionWiring;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::RunnerWindow;
using Clock = std::chrono::system_clock;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

QString readAll(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

/// Every file under `dir` with its bytes.
std::map<QString, QByteArray> allFiles(const QString& dir) {
    std::map<QString, QByteArray> files;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            files[QDir(dir).relativeFilePath(path)] = file.readAll();
        }
    }
    return files;
}

std::vector<RunnerWindow*> runners() {
    std::vector<RunnerWindow*> out;
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* r = qobject_cast<RunnerWindow*>(w)) {
            out.push_back(r);
        }
    }
    return out;
}

/// A token endpoint (`POST /token`) and an API (`GET /api`) on one test server.
struct Endpoints {
    std::atomic<int> tokenHits{0};
    std::atomic<int> apiHits{0};
    std::atomic<int> delayMs{0};
    std::mutex mutex;
    int status = 200;
    std::string answer = R"({"access_token":"T1","token_type":"Bearer","expires_in":3600})";
    std::string lastTokenBody;
    std::vector<std::string> authorizations;

    void attach(TestServer& server) {
        server.server().Post("/token",
                             [this, &server](const httplib::Request& req, httplib::Response& res) {
                                 ++tokenHits;
                                 if (const int ms = delayMs.load(); ms > 0) {
                                     server.sleepInterruptibly(std::chrono::milliseconds(ms));
                                 }
                                 const std::scoped_lock lock(mutex);
                                 lastTokenBody = req.body;
                                 res.status = status;
                                 res.set_content(answer, "application/json");
                             });
        server.server().Get("/api", [this](const httplib::Request& req, httplib::Response& res) {
            ++apiHits;
            {
                const std::scoped_lock lock(mutex);
                authorizations.push_back(req.get_header_value("Authorization"));
            }
            res.set_content("ok", "text/plain");
        });
    }

    void respond(int code, std::string body) {
        const std::scoped_lock lock(mutex);
        status = code;
        answer = std::move(body);
    }

    [[nodiscard]] std::vector<std::string> seen() {
        const std::scoped_lock lock(mutex);
        return authorizations;
    }

    [[nodiscard]] std::string tokenBody() {
        const std::scoped_lock lock(mutex);
        return lastTokenBody;
    }
};

/// Counts URLs the app tries to open in a browser.
class UrlCatcher : public QObject {
    Q_OBJECT
  public:
    int opened = 0;
  public slots:
    void open(const QUrl& /*url*/) { ++opened; }
};

class OAuth2Send : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
        tree = window->findChild<CollectionTree*>();
        ASSERT_NE(tree, nullptr);
        dir = tmp.path() + "/pets";
        endpoints.attach(server);
    }

    [[nodiscard]] core::OAuth2Settings clientCredentials() const {
        core::OAuth2Settings s;
        s.grant = core::OAuth2Grant::ClientCredentials;
        s.tokenUrl = server.url("/token");
        s.clientId = "app";
        s.clientSecret = "s3cret";
        return s;
    }

    /// Writes "Pets API" with folder "Pets" (auth `folderAuth`) holding `count` requests to /api
    /// named a, b, c, ..., then opens it. `edit` may change the collection before it is saved.
    void open(const core::OAuth2Settings& folderAuth, int count = 1,
              const std::function<void(core::Collection&)>& edit = {}) {
        core::Collection c;
        c.name = "Pets API";
        const auto folder = core::addFolder(c, {}, "Pets");
        ASSERT_TRUE(folder.has_value());
        pets = *folder;
        c.root.folders.back().auth.kind = core::AuthKind::OAuth2;
        c.root.folders.back().auth.oauth2 = folderAuth;
        for (int i = 0; i < count; ++i) {
            core::Request request;
            request.url = server.url("/api");
            const auto path =
                core::addRequest(c, *folder, std::string(1, static_cast<char>('a' + i)), request);
            ASSERT_TRUE(path.has_value());
            requests.push_back(*path);
        }
        if (edit) {
            edit(c);
        }
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
        ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), c).ok);
        session = window->openCollection(dir);
        ASSERT_NE(session, nullptr);
    }

    RequestEditor* editorFor(const core::ItemPath& path) {
        const core::RequestItem* item = core::findRequest(session->collection(), path);
        return item == nullptr ? nullptr : tabs->openItem(CollectionWiring::key(dir), path, *item);
    }

    static void sendAndSettle(RequestEditor* editor) {
        auto* send = editor->findChild<QPushButton*>("sendButton");
        QTest::mouseClick(send, Qt::LeftButton);
        EXPECT_TRUE(
            waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }, 10000));
    }

    static QString shown(RequestEditor* editor) {
        auto* body = editor->findChild<QPlainTextEdit*>("responseEditor");
        return body != nullptr ? body->toPlainText() : QString();
    }

    static QString tokenNote(RequestEditor* editor) {
        auto* label = editor->findChild<QLabel*>("tokenNoteLabel");
        return label != nullptr ? label->text() : QString("<no label>");
    }

    [[nodiscard]] core::OAuth2Token storedToken(const std::string& access,
                                                std::chrono::seconds fromNow,
                                                const std::string& refresh = {},
                                                const std::string& environment = {}) const {
        core::OAuth2Token t;
        t.owner = core::ownerKey(pets);
        t.environment = environment;
        t.grant = core::OAuth2Grant::ClientCredentials;
        t.tokenUrl = server.url("/token");
        t.clientId = "app";
        t.accessToken = access;
        t.refreshToken = refresh;
        t.expiresAt = std::chrono::time_point_cast<Clock::duration>(Clock::now() + fromNow);
        return t;
    }

    [[nodiscard]] QString tokensFile() const { return dir + "/tokens.local.yaml"; }

    TestServer server;
    Endpoints endpoints;
    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionTree* tree = nullptr;
    CollectionSession* session = nullptr;
    QString dir;
    core::ItemPath pets;
    std::vector<core::ItemPath> requests;
};

} // namespace

TEST_F(OAuth2Send, ClientCredentialsFetchesThenReuses) {
    open(clientCredentials());
    RequestEditor* editor = editorFor(requests[0]);
    ASSERT_NE(editor, nullptr);
    sendAndSettle(editor);
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    ASSERT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.seen()[0], "Bearer T1");
    EXPECT_EQ(tokenNote(editor), "Fetched a new access token");
    EXPECT_TRUE(endpoints.tokenBody().find("grant_type=client_credentials") != std::string::npos);

    sendAndSettle(editor);
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    ASSERT_EQ(endpoints.seen().size(), 2U);
    EXPECT_EQ(endpoints.seen()[1], "Bearer T1");
    EXPECT_EQ(tokenNote(editor), "");
    EXPECT_TRUE(waitForContains([&] { return readAll(tokensFile()); }, "accessToken: T1"));
}

TEST_F(OAuth2Send, ExpiredTokenRefreshes) {
    open(clientCredentials());
    session->tokens()->put(storedToken("OLD", std::chrono::hours(-1), "R"));
    endpoints.respond(200, R"({"access_token":"T2","expires_in":3600})");
    RequestEditor* editor = editorFor(requests[0]);
    sendAndSettle(editor);
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    const std::string body = endpoints.tokenBody();
    EXPECT_TRUE(body.find("grant_type=refresh_token") != std::string::npos) << body;
    EXPECT_TRUE(body.find("refresh_token=R") != std::string::npos) << body;
    ASSERT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.seen()[0], "Bearer T2");
    EXPECT_EQ(tokenNote(editor), "Refreshed the access token");
    EXPECT_TRUE(waitForContains([&] { return readAll(tokensFile()); }, "accessToken: T2"));
    EXPECT_TRUE(readAll(tokensFile()).contains("refreshToken: R"));
}

TEST_F(OAuth2Send, AuthorizationCodeWithoutTokenStops) {
    UrlCatcher catcher;
    QDesktopServices::setUrlHandler("http", &catcher, "open");
    QDesktopServices::setUrlHandler("https", &catcher, "open");
    core::OAuth2Settings s = clientCredentials();
    s.grant = core::OAuth2Grant::AuthorizationCode;
    s.authUrl = server.url("/auth");
    open(s);
    RequestEditor* editor = editorFor(requests[0]);
    sendAndSettle(editor);
    EXPECT_EQ(shown(editor),
              "No access token: press Get New Access Token in the folder \"Pets\" auth");
    EXPECT_EQ(endpoints.apiHits.load(), 0);
    EXPECT_EQ(endpoints.tokenHits.load(), 0);
    EXPECT_EQ(catcher.opened, 0);
    QDesktopServices::unsetUrlHandler("http");
    QDesktopServices::unsetUrlHandler("https");
}

TEST_F(OAuth2Send, TypedAuthorizationHeaderSkipsOAuth2) {
    open(clientCredentials(), 1, [](core::Collection& c) {
        c.root.folders.back().requests.back().request.headers.push_back(
            {.name = "authorization", .value = "Basic x", .enabled = true});
    });
    RequestEditor* editor = editorFor(requests[0]);
    sendAndSettle(editor);
    EXPECT_EQ(endpoints.tokenHits.load(), 0);
    ASSERT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.seen()[0], "Basic x");
}

TEST_F(OAuth2Send, ValidTokenSendsWithoutSecret) {
    core::OAuth2Settings s = clientCredentials();
    s.clientSecret = "{{client_secret}}";
    open(s, 1, [](core::Collection& c) {
        c.variables.push_back(core::Variable{.name = "client_secret", .value = "", .secret = true});
    });
    session->tokens()->put(storedToken("T1", std::chrono::hours(1)));
    RequestEditor* editor = editorFor(requests[0]);
    sendAndSettle(editor);
    ASSERT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.seen()[0], "Bearer T1");

    session->tokens()->put(storedToken("T1", std::chrono::hours(-1)));
    sendAndSettle(editor);
    EXPECT_TRUE(shown(editor).startsWith("Secret variable \"client_secret\" has no value"))
        << shown(editor).toStdString();
    EXPECT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.tokenHits.load(), 0);
}

TEST_F(OAuth2Send, ConcurrentSendsShareOneFetch) {
    open(clientCredentials(), 2);
    endpoints.delayMs = 300;
    RequestEditor* first = editorFor(requests[0]);
    RequestEditor* second = editorFor(requests[1]);
    auto* send1 = first->findChild<QPushButton*>("sendButton");
    auto* send2 = second->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(send1, Qt::LeftButton);
    QTest::mouseClick(send2, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return send1->text() == "Send" && send2->text() == "Send"; },
                        [] { return QString("busy"); }, 10000));
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    const auto seen = endpoints.seen();
    ASSERT_EQ(seen.size(), 2U);
    EXPECT_EQ(seen[0], "Bearer T1");
    EXPECT_EQ(seen[1], "Bearer T1");
}

TEST_F(OAuth2Send, TokenSavedUnderEnvironmentOfSend) {
    open(clientCredentials(), 1, [](core::Collection& c) {
        c.environments.push_back({.slug = "dev", .name = "Dev", .variables = {}});
        c.environments.push_back({.slug = "prod", .name = "Prod", .variables = {}});
    });
    ASSERT_TRUE(session->setActiveEnvironment("dev"));
    endpoints.delayMs = 500;
    RequestEditor* editor = editorFor(requests[0]);
    auto* send = editor->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return endpoints.tokenHits.load() == 1; },
                        [] { return QString("no token request"); }));
    ASSERT_TRUE(session->setActiveEnvironment("prod"));
    ASSERT_TRUE(
        waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }, 10000));
    ASSERT_TRUE(waitFor([&] { return QFile::exists(tokensFile()); },
                        [] { return QString("no tokens file"); }));
    const auto loaded = mr::storage::loadTokens(pathOf(dir));
    ASSERT_EQ(loaded.error, "");
    ASSERT_EQ(loaded.tokens.size(), 1U);
    EXPECT_EQ(loaded.tokens[0].environment, "dev");
    EXPECT_EQ(loaded.tokens[0].accessToken, "T1");
}

TEST_F(OAuth2Send, RunnerUsesTokens) {
    open(clientCredentials(), 3);
    emit tree->runRequested(session, pets);
    ASSERT_TRUE(waitFor([&] { return !runners().empty(); }, [] { return QString("no runner"); }));
    RunnerWindow* runner = runners().front();
    const auto done = [&] {
        return waitFor([&] { return !runner->isRunning(); },
                       [] { return QString("still running"); }, 15000);
    };
    ASSERT_TRUE(done());
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    EXPECT_EQ(endpoints.apiHits.load(), 3);

    session->tokens()->clear(core::ownerKey(pets), "");
    endpoints.respond(400, R"({"error":"invalid_client"})");
    emit tree->runRequested(session, pets);
    ASSERT_TRUE(waitFor([&] { return runner->isRunning() || endpoints.tokenHits.load() > 1; },
                        [] { return QString("not restarted"); }));
    ASSERT_TRUE(done());
    EXPECT_EQ(endpoints.tokenHits.load(), 4);
    EXPECT_EQ(endpoints.apiHits.load(), 3);
    auto* results = runner->findChild<QTreeWidget*>("runResults");
    ASSERT_NE(results, nullptr);
    ASSERT_EQ(results->topLevelItemCount(), 3);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(results->topLevelItem(i)->text(4), "Token request failed: invalid_client");
    }
}

TEST_F(OAuth2Send, CopyAsCurlNeverFetches) {
    open(clientCredentials());
    RequestEditor* editor = editorFor(requests[0]);
    QSignalSpy status(editor, &RequestEditor::statusMessage);
    editor->copyAsCurl();
    const QString first = QGuiApplication::clipboard()->text();
    EXPECT_FALSE(first.contains("Authorization", Qt::CaseInsensitive)) << first.toStdString();
    ASSERT_FALSE(status.isEmpty());
    EXPECT_EQ(status.last().at(0).toString(),
              "No valid access token; copied without Authorization");
    EXPECT_EQ(endpoints.tokenHits.load(), 0);

    session->tokens()->put(storedToken("T1", std::chrono::hours(1)));
    editor->copyAsCurl();
    const QString second = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(second.contains("--header 'Authorization: Bearer T1'")) << second.toStdString();
    EXPECT_EQ(status.last().at(0).toString(), "Copied as curl");
    EXPECT_EQ(endpoints.tokenHits.load(), 0);
}

TEST_F(OAuth2Send, TrackedFilesUntouched) {
    open(clientCredentials());
    const auto before = allFiles(dir);
    RequestEditor* editor = editorFor(requests[0]);
    sendAndSettle(editor);
    ASSERT_TRUE(waitFor([&] { return QFile::exists(tokensFile()); },
                        [] { return QString("no tokens file"); }));
    auto after = allFiles(dir);
    after.erase("tokens.local.yaml");
    auto expected = before;
    if (!expected.contains(".gitignore")) {
        after.erase(".gitignore");
    }
    EXPECT_EQ(after, expected);
}

TEST_F(OAuth2Send, ScratchTabKeepsTokenInMemory) {
    RequestEditor* editor = tabs->openScratch();
    ASSERT_NE(editor, nullptr);
    core::RequestItem item;
    item.name = "scratch";
    item.request.url = server.url("/api");
    item.request.auth.kind = core::AuthKind::OAuth2;
    item.request.auth.oauth2 = clientCredentials();
    editor->setItem(item);
    sendAndSettle(editor);
    ASSERT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.seen()[0], "Bearer T1");
    sendAndSettle(editor);
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    QDirIterator it(tmp.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        EXPECT_FALSE(path.endsWith("tokens.local.yaml")) << path.toStdString();
        EXPECT_FALSE(readAll(path).contains("T1")) << path.toStdString();
    }
}

TEST_F(OAuth2Send, HistoryHasNoToken) {
    open(clientCredentials(), 1, [this](core::Collection& c) {
        core::Auth own;
        own.kind = core::AuthKind::OAuth2;
        own.oauth2 = clientCredentials();
        c.root.folders.back().requests.back().request.auth = own;
    });
    RequestEditor* editor = editorFor(requests[0]);
    sendAndSettle(editor);
    ASSERT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.seen()[0], "Bearer T1");
    const QString file = QString::fromStdString(mr::storage::historyFile(paths.dataDir).string());
    ASSERT_TRUE(waitForContains([&] { return readAll(file); }, "clientSecret"));
    const QString history = readAll(file);
    EXPECT_TRUE(history.contains("\"clientId\":\"app\"")) << history.toStdString();
    EXPECT_FALSE(history.contains("T1")) << history.toStdString();
    EXPECT_FALSE(history.contains("s3cret")) << history.toStdString();
}

TEST_F(OAuth2Send, UnparsableTokensFileWarnsOnceAndIsKept) {
    open(clientCredentials());
    // Break the file after the collection exists, then reopen it.
    window->closeCollection(session);
    {
        QFile broken(tokensFile());
        ASSERT_TRUE(broken.open(QIODevice::WriteOnly));
        broken.write("tokens: [unclosed\n");
    }
    const QByteArray brokenBytes = readAll(tokensFile()).toUtf8();
    session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    EXPECT_TRUE(session->warnings().join("; ").contains("tokens.local.yaml: "))
        << session->warnings().join("; ").toStdString();
    QSignalSpy problems(session, &CollectionSession::problem);
    RequestEditor* editor = editorFor(requests[0]);
    sendAndSettle(editor);
    sendAndSettle(editor);
    ASSERT_EQ(endpoints.seen().size(), 2U);
    EXPECT_EQ(endpoints.seen()[1], "Bearer T1");
    EXPECT_EQ(endpoints.tokenHits.load(), 1); // kept in memory
    EXPECT_EQ(readAll(tokensFile()).toUtf8(), brokenBytes);
    for (const QList<QVariant>& p : problems) {
        EXPECT_FALSE(p.at(0).toString().contains("tokens.local.yaml")) << "warned again";
    }
}

TEST_F(OAuth2Send, TestScriptCannotSeeToken) {
    open(clientCredentials(), 1, [](core::Collection& c) {
        c.root.folders.back().requests.back().testScript =
            "console.log(req.headers.get('Authorization'));\n"
            "console.log(JSON.stringify(req.headers.all()));\n"
            "test('masked', () => "
            "expect(req.headers.get('Authorization')).toBe('Bearer "
            "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2'));\n"
            "test('no token', () => "
            "expect(req.headers.all().some(h => h.value.includes('zq' + '7'))).toBe(false));\n";
    });
    // A token the script's own text does not contain, so scanning the UI for it means something.
    endpoints.respond(200, R"({"access_token":"tok-zq7","expires_in":3600})");
    RequestEditor* editor = editorFor(requests[0]);
    auto* controller = editor->findChild<mr::ui::RequestController*>();
    ASSERT_NE(controller, nullptr);
    std::vector<mr::scripting::TestResult> results;
    std::vector<mr::scripting::ConsoleLine> console;
    QObject::connect(controller, &mr::ui::RequestController::testsFinished, editor,
                     [&](const std::vector<mr::scripting::TestResult>& r) { results = r; });
    QObject::connect(controller, &mr::ui::RequestController::consoleOutput, editor,
                     [&](const std::vector<mr::scripting::ConsoleLine>& l) { console = l; });
    sendAndSettle(editor);
    ASSERT_EQ(endpoints.seen().size(), 1U);
    EXPECT_EQ(endpoints.seen()[0], "Bearer tok-zq7"); // the wire has the token
    ASSERT_EQ(results.size(), 2U);
    for (const auto& r : results) {
        EXPECT_TRUE(r.passed) << r.name << ": " << r.message;
    }
    ASSERT_EQ(console.size(), 2U);
    EXPECT_EQ(console[0].text,
              "Bearer \xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");
    for (const auto& line : console) {
        EXPECT_EQ(line.text.find("zq7"), std::string::npos) << line.text;
    }
    // Nothing the UI shows holds the token either.
    for (QWidget* w : editor->findChildren<QWidget*>()) {
        if (auto* text = qobject_cast<QPlainTextEdit*>(w)) {
            EXPECT_FALSE(text->toPlainText().contains("zq7")) << w->objectName().toStdString();
        }
        if (auto* label = qobject_cast<QLabel*>(w)) {
            EXPECT_FALSE(label->text().contains("zq7")) << w->objectName().toStdString();
        }
    }
}

TEST_F(OAuth2Send, CloseCollectionMidFetch) {
    open(clientCredentials());
    endpoints.delayMs = 1500;
    RequestEditor* editor = editorFor(requests[0]);
    QTest::mouseClick(editor->findChild<QPushButton*>("sendButton"), Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return endpoints.tokenHits.load() == 1; },
                        [] { return QString("no token request"); }));
    window->closeCollection(session); // closes the tab: the send is cancelled and waited for
    session = nullptr;
    QTest::qWait(1800); // past the endpoint's answer: nothing late arrives or is saved
    EXPECT_FALSE(QFile::exists(tokensFile()));
    EXPECT_EQ(endpoints.apiHits.load(), 0);
}

TEST_F(OAuth2Send, CopyAsCurlTokenWithLineBreak) {
    open(clientCredentials());
    RequestEditor* editor = editorFor(requests[0]);
    QSignalSpy status(editor, &RequestEditor::statusMessage);
    session->tokens()->put(storedToken("T1\r\nX-Evil: 1", std::chrono::hours(1)));
    editor->copyAsCurl();
    const QString copied = QGuiApplication::clipboard()->text();
    EXPECT_FALSE(copied.contains("Authorization")) << copied.toStdString();
    EXPECT_FALSE(copied.contains("X-Evil")) << copied.toStdString();
    ASSERT_FALSE(status.isEmpty());
    EXPECT_EQ(
        status.last().at(0).toString(),
        "Copied as curl \xE2\x80\x94 Header \"Authorization\" contains a line break; left out");
}

namespace {

/// A broker driven straight from threads, against the test server's token endpoint.
class TokenBrokerThreads : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        endpoints.attach(server);
        broker = mr::ui::detail::makeTokenBroker(pathOf(tmp.path()));
        need.owner = "pets";
        need.ownerLabel = "folder \"Pets\"";
        need.resolved.tokenUrl = server.url("/token");
        need.resolved.clientId = "app";
        need.resolved.clientSecret = "s3cret";
    }

    /// Spins the event loop until the token file holds `access` (saves run on this thread).
    bool savedAs(const std::string& access) {
        return static_cast<bool>(
            waitForContains([&] { return readAll(tmp.path() + "/tokens.local.yaml"); },
                            QString::fromStdString("accessToken: " + access)));
    }

    TestServer server;
    Endpoints endpoints;
    QTemporaryDir tmp;
    std::shared_ptr<mr::ui::detail::TokenBroker> broker;
    mr::ui::detail::TokenBroker::Need need;
};

} // namespace

TEST_F(TokenBrokerThreads, ConcurrentObtainSharesOneFetch) {
    endpoints.delayMs = 300;
    mr::ui::detail::TokenBroker::Outcome first;
    mr::ui::detail::TokenBroker::Outcome second;
    const mr::http::CancelToken never;
    std::thread a([&] { first = broker->obtain(need, never); });
    ASSERT_TRUE(waitFor([&] { return endpoints.tokenHits.load() == 1; },
                        [] { return QString("no token request"); }));
    std::thread b([&] { second = broker->obtain(need, never); }); // starts while `a` fetches
    a.join();
    b.join();
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    ASSERT_TRUE(first.token && second.token);
    EXPECT_EQ(first.token->accessToken, "T1");
    EXPECT_EQ(second.token->accessToken, "T1");
    EXPECT_EQ(first.note, "Fetched a new access token");
    EXPECT_EQ(second.note, "");
    EXPECT_TRUE(savedAs("T1"));
}

TEST_F(TokenBrokerThreads, CancelledWaiterReturnsPromptly) {
    endpoints.delayMs = 800;
    mr::ui::detail::TokenBroker::Outcome fetcher;
    mr::ui::detail::TokenBroker::Outcome waiter;
    const mr::http::CancelToken never;
    mr::http::CancelToken stop;
    std::atomic<qint64> waiterMs{-1};
    std::thread a([&] { fetcher = broker->obtain(need, never); });
    ASSERT_TRUE(waitFor([&] { return endpoints.tokenHits.load() == 1; },
                        [] { return QString("no token request"); }));
    QElapsedTimer clock;
    std::thread b([&] {
        waiter = broker->obtain(need, stop);
        waiterMs = clock.elapsed();
    });
    clock.start();
    QTest::qWait(100);
    stop.cancel();
    b.join();
    EXPECT_EQ(waiter.error, "Cancelled");
    EXPECT_FALSE(waiter.token.has_value());
    EXPECT_LT(waiterMs.load(), 500) << "the waiter waited for the fetch";
    a.join();
    ASSERT_TRUE(fetcher.token.has_value());
    EXPECT_EQ(fetcher.token->accessToken, "T1");
    EXPECT_EQ(endpoints.tokenHits.load(), 1);
    EXPECT_TRUE(savedAs("T1"));
}

TEST_F(TokenBrokerThreads, WaiterFetchesWhenFetcherCancels) {
    endpoints.delayMs = 600;
    mr::ui::detail::TokenBroker::Outcome fetcher;
    mr::ui::detail::TokenBroker::Outcome waiter;
    const mr::http::CancelToken never;
    mr::http::CancelToken stop;
    std::thread a([&] { fetcher = broker->obtain(need, stop); });
    ASSERT_TRUE(waitFor([&] { return endpoints.tokenHits.load() == 1; },
                        [] { return QString("no token request"); }));
    std::thread b([&] { waiter = broker->obtain(need, never); });
    QTest::qWait(100);
    stop.cancel();
    a.join();
    EXPECT_EQ(fetcher.error, "Cancelled");
    b.join();
    ASSERT_TRUE(waiter.token.has_value()) << waiter.error.toStdString();
    EXPECT_EQ(waiter.token->accessToken, "T1");
    EXPECT_EQ(waiter.note, "Fetched a new access token");
    EXPECT_EQ(endpoints.tokenHits.load(), 2);
    EXPECT_TRUE(savedAs("T1"));
}

#include "oauth2_send_test.moc"

TEST_F(OAuth2Send, FunctionsAreRefused) {
    core::OAuth2Settings s = clientCredentials();
    s.clientId = "{{Uuidv4}}";
    open(s);
    RequestEditor* editor = editorFor(requests[0]);
    ASSERT_NE(editor, nullptr);
    sendAndSettle(editor);
    EXPECT_EQ(shown(editor), "OAuth 2.0 fields cannot use functions: {{Uuidv4}}");
    EXPECT_EQ(endpoints.tokenHits.load(), 0);
    EXPECT_EQ(endpoints.apiHits.load(), 0);
}
