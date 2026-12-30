#include "collection_wiring.h"
#include "mr/core/collection.h"
#include "mr/storage/app_data.h"
#include "mr/storage/store.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "send_pipeline.h"
#include "token_broker.h"

#include <QClipboard>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <filesystem>
#include <fstream>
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
using mr::ui::CollectionWiring;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

/// Records what reached `/echo` and answers `{"token":"abc"}`.
struct Echo {
    std::atomic<int> count{0};
    std::mutex mutex;
    std::string headerA;
    std::string n;
    std::string t;

    void attach(TestServer& server) {
        server.server().Get("/echo", [this](const httplib::Request& req, httplib::Response& res) {
            {
                const std::scoped_lock lock(mutex);
                headerA = req.get_header_value("X-A");
                n = req.get_param_value("n");
                t = req.get_param_value("t");
            }
            ++count;
            res.set_content(R"({"token":"abc"})", "application/json");
        });
    }

    [[nodiscard]] std::string seen(const std::string Echo::* field) {
        const std::scoped_lock lock(mutex);
        return this->*field;
    }
};

/// The scripts of the collection the tests build, empty for none.
struct Scripts {
    std::string collectionPre{};
    std::string collectionTest{};
    std::string folderPre{};
    std::string folderTest{};
    std::string requestPre{};
    std::string requestTest{};
};

/// Every file under `dir` except the local ones, with its bytes.
std::map<QString, QByteArray> trackedFiles(const QString& dir) {
    std::map<QString, QByteArray> files;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(".local.yaml")) {
            continue;
        }
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            files[QDir(dir).relativeFilePath(path)] = file.readAll();
        }
    }
    return files;
}

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

class ScriptSend : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        iniPath = tmp.path() + "/settings.ini";
        dir = tmp.path() + "/pets";
    }

    void makeWindow() {
        settings = std::make_unique<QSettings>(iniPath, QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
    }

    /// Writes a collection "Pets API" with environment "Dev" (variables `envVars`), folder
    /// "Pets" and request "list" (URL `url`) in it, with `scripts`; opens it with Dev active and
    /// the request in a tab.
    void openCollection(const std::string& url, const Scripts& scripts,
                        std::vector<core::Variable> envVars = {},
                        std::vector<core::Variable> folderVars = {}) {
        core::Collection c;
        c.name = "Pets API";
        c.environments.push_back({.slug = "dev", .name = "Dev", .variables = std::move(envVars)});
        c.root.preRequestScript = scripts.collectionPre;
        c.root.testScript = scripts.collectionTest;
        const auto folder = core::addFolder(c, {}, "Pets");
        ASSERT_TRUE(folder.has_value());
        core::Folder* pets = core::findFolder(c, *folder);
        pets->preRequestScript = scripts.folderPre;
        pets->testScript = scripts.folderTest;
        pets->variables = std::move(folderVars);
        core::Request request;
        request.url = url;
        const auto path = core::addRequest(c, *folder, "list", request);
        ASSERT_TRUE(path.has_value());
        core::RequestItem* item = core::findRequest(c, *path);
        item->preRequestScript = scripts.requestPre;
        item->testScript = scripts.requestTest;
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
        const auto saved = mr::storage::saveCollection(pathOf(dir), c);
        ASSERT_TRUE(saved.ok) << saved.error;

        session = window->openCollection(dir);
        ASSERT_NE(session, nullptr);
        ASSERT_TRUE(session->setActiveEnvironment("dev"));
        const core::RequestItem* loaded = core::findRequest(session->collection(), *path);
        ASSERT_NE(loaded, nullptr);
        ASSERT_EQ(loaded->preRequestScript, scripts.requestPre);
        editor = tabs->openItem(CollectionWiring::key(dir), *path, *loaded);
        ASSERT_NE(editor, nullptr);
    }

    /// Presses Send and waits until the button is back to "Send".
    void sendAndSettle(int timeoutMs = 5000) const {
        auto* send = editor->findChild<QPushButton*>("sendButton");
        QTest::mouseClick(send, Qt::LeftButton);
        EXPECT_TRUE(waitFor([&] { return send->text() == "Send"; },
                            [&] { return send->text() + " / " + editor->statusText(); },
                            timeoutMs));
    }

    [[nodiscard]] QStringList consoleTexts() const {
        QStringList out;
        for (const auto& line : editor->consoleLines()) {
            out << QString::fromStdString(line.origin + ": " + line.text);
        }
        return out;
    }

    [[nodiscard]] QString devLocal() const { return dir + "/environments/dev.local.yaml"; }

    QTemporaryDir tmp;
    AppPaths paths;
    QString iniPath;
    QString dir;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionSession* session = nullptr;
    RequestEditor* editor = nullptr;
};

} // namespace

TEST_F(ScriptSend, PreRequestScriptSetsHeaderAndVariable) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo?n={{n}}"),
                   {.requestPre = R"(req.headers.set("X-A", "1"); env.set("n", "2");)"});
    const auto before = trackedFiles(dir);
    sendAndSettle();
    EXPECT_EQ(editor->statusText(), "Ready");
    EXPECT_EQ(echo.count.load(), 1);
    EXPECT_EQ(echo.seen(&Echo::headerA), "1");
    EXPECT_EQ(echo.seen(&Echo::n), "2");
    ASSERT_TRUE(QFile::exists(devLocal()));
    const auto onDisk = mr::storage::loadCollection(pathOf(dir));
    ASSERT_TRUE(onDisk.local.environments.contains("dev"));
    EXPECT_EQ(onDisk.local.environments.at("dev").at("n"), "2");
    EXPECT_EQ(session->localState().environments.at("dev").at("n"), "2");
    EXPECT_EQ(trackedFiles(dir), before);
}

TEST_F(ScriptSend, TestsSetTokenFromResponse) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo?t={{token}}"),
                   {.requestTest = R"(env.set("token", res.json().token);)"},
                   {core::Variable{.name = "token", .value = "none", .secret = false}});
    const auto before = trackedFiles(dir);
    sendAndSettle();
    EXPECT_EQ(echo.seen(&Echo::t), "none");
    sendAndSettle();
    EXPECT_EQ(echo.count.load(), 2);
    EXPECT_EQ(echo.seen(&Echo::t), "abc");
    EXPECT_EQ(trackedFiles(dir), before);
}

TEST_F(ScriptSend, ScriptOrderIsCollectionFolderRequest) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo"), {.collectionPre = R"(console.log("1");)",
                                         .collectionTest = R"(console.log("4");)",
                                         .folderPre = R"(console.log("2");)",
                                         .folderTest = R"(console.log("5");)",
                                         .requestPre = R"(console.log("3");)",
                                         .requestTest = R"(console.log("6");)"});
    sendAndSettle();
    const QStringList expected{"Collection pre-request: 1", "Folder \"Pets\" pre-request: 2",
                               "Request pre-request: 3",    "Collection tests: 4",
                               "Folder \"Pets\" tests: 5",  "Request tests: 6"};
    EXPECT_EQ(consoleTexts(), expected);
}

TEST_F(ScriptSend, PreRequestErrorStopsSend) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo"),
                   {.requestPre = "env.set(\"early\", \"1\");\nthrow new Error(\"boom\");"});
    sendAndSettle();
    EXPECT_EQ(echo.count.load(), 0);
    EXPECT_EQ(editor->statusText(), "Pre-request script error (Request pre-request, line 2): "
                                    "Error: boom");
    // Edits made before the error are kept.
    EXPECT_EQ(session->localState().environments.at("dev").at("early"), "1");
}

TEST_F(ScriptSend, RunawayScriptKeepsUiResponsive) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    settings->setValue("scripts/timeLimitMs", 1000);
    openCollection(server.url("/echo"), {.requestPre = "while (true) {}"});
    int ticks = 0;
    QTimer timer;
    timer.setInterval(20);
    QObject::connect(&timer, &QTimer::timeout, [&ticks] { ++ticks; });
    timer.start();
    QElapsedTimer elapsed;
    elapsed.start();
    sendAndSettle();
    const qint64 took = elapsed.elapsed();
    EXPECT_GE(took, 950);
    // The event loop kept turning while the script ran. A blocked UI thread gets at most one or
    // two ticks (missed ticks fold into one); a free one about 50, fewer on a loaded runner (17
    // were seen on a macOS CI runner), so 10 tells the two apart with room to spare.
    EXPECT_GE(ticks, 10) << "ticks " << ticks << " in " << took << " ms";
    EXPECT_EQ(echo.count.load(), 0);
    EXPECT_TRUE(editor->statusText().startsWith("Pre-request script error (Request pre-request"))
        << editor->statusText().toStdString();
    EXPECT_TRUE(editor->statusText().endsWith(
        QString::fromUtf8("Script stopped after 1 s (limit in Tools \u203A Preferences)")))
        << editor->statusText().toStdString();
}

TEST_F(ScriptSend, CancelDuringScript) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo"),
                   {.requestPre = "env.set(\"before\", \"1\");\n"
                                  "const t = Date.now(); while (Date.now() - t < 5000) {}"});
    auto* send = editor->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_EQ(send->text(), "Cancel");
    QTest::qWait(200); // the script is in its loop
    QElapsedTimer elapsed;
    elapsed.start();
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
    EXPECT_LE(elapsed.elapsed(), 300);
    EXPECT_EQ(editor->statusText(), "Cancelled");
    EXPECT_EQ(echo.count.load(), 0);
    EXPECT_EQ(session->localState().environments.at("dev").at("before"), "1");
    EXPECT_TRUE(readAll(devLocal()).contains("before")) << readAll(devLocal()).toStdString();
}

TEST_F(ScriptSend, OpeningAndCopyAsCurlRunNoScripts) {
    makeWindow();
    openCollection("http://127.0.0.1:1/x", {.collectionPre = R"(env.set("x", "1");)",
                                            .collectionTest = R"(env.set("y", "1");)",
                                            .requestPre = R"(env.set("z", "1");)"});
    const auto before = trackedFiles(dir);
    const bool localBefore = QFile::exists(devLocal());
    auto* url = editor->findChild<QLineEdit*>("urlEdit");
    url->setFocus();
    QTest::keyClicks(url, "?a=1");
    QGuiApplication::clipboard()->setText("");
    editor->copyAsCurl();
    EXPECT_TRUE(QGuiApplication::clipboard()->text().contains("127.0.0.1:1/x?a=1"));
    QTest::qWait(100);
    EXPECT_EQ(QFile::exists(devLocal()), localBefore);
    const auto& envs = session->localState().environments;
    EXPECT_TRUE(!envs.contains("dev") || envs.at("dev").empty());
    EXPECT_TRUE(editor->consoleLines().empty());
    EXPECT_TRUE(editor->testResults().empty());
    ASSERT_TRUE(session->flush());
    auto after = trackedFiles(dir);
    // The URL edit is saved to the request file; nothing else changes.
    after.erase("pets/list.request.yaml");
    auto expected = before;
    expected.erase("pets/list.request.yaml");
    EXPECT_EQ(after, expected);
}

TEST_F(ScriptSend, CollectionScriptChangedOnDiskIsUsedByNextSend) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo"), {.collectionPre = R"(console.log("v1");)"});
    sendAndSettle();
    EXPECT_EQ(consoleTexts(), QStringList{"Collection pre-request: v1"});
    {
        // In place, as many editors save: only a watch on the file itself sees it.
        std::ofstream out(pathOf(dir + "/_collection.pre.js"), std::ios::binary | std::ios::trunc);
        out << R"(console.log("v2");)";
    }
    ASSERT_TRUE(waitFor(
        [&] { return session->collection().root.preRequestScript.find("v2") != std::string::npos; },
        [&] { return QString::fromStdString(session->collection().root.preRequestScript); }));
    sendAndSettle();
    EXPECT_EQ(consoleTexts(), QStringList{"Collection pre-request: v2"});
}

TEST_F(ScriptSend, GlobalsSetIsSavedToGlobalsFile) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo?n={{g}}"), {.requestPre = R"(globals.set("g", "7");)"});
    sendAndSettle();
    EXPECT_EQ(echo.seen(&Echo::n), "7");
    std::string error;
    const core::Globals saved = mr::storage::loadGlobals(paths.configDir / "globals.yaml", error);
    EXPECT_EQ(error, "");
    ASSERT_TRUE(saved.current.contains("g"));
    EXPECT_EQ(saved.current.at("g"), "7");
}

TEST_F(ScriptSend, ClosingTheWindowDuringAScriptReturnsPromptlyAndLeavesNoWorker) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo"), {.requestPre = "while (true) {}"});
    auto* send = editor->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Cancel"; }, [&] { return send->text(); }));
    QElapsedTimer timer;
    timer.start();
    editor = nullptr;
    session = nullptr;
    tabs = nullptr;
    window.reset();
    EXPECT_LT(timer.elapsed(), 3000);
    // No worker is left running or idle (pool drained), and the script never reached the server.
    // This cannot fail without the drain alone: each controller also settles itself.
    EXPECT_EQ(mr::ui::detail::pipelinePool().activeThreadCount(), 0);
    EXPECT_TRUE(mr::ui::detail::pipelinePool().waitForDone(0));
    EXPECT_EQ(echo.count.load(), 0);
}

TEST_F(ScriptSend, TestRunDoesNotCopyTheBody) {
    const std::string big(std::size_t{1} << 20U, 'x');
    TestServer server;
    server.server().Get("/big", [&big](const httplib::Request&, httplib::Response& res) {
        res.set_content(big, "text/plain");
    });
    mr::ui::detail::PipelineInput input;
    input.request.url = server.url("/big");
    input.testScripts = {{"Request tests", "tests.js",
                          "test('size', () => expect(res.body.length).toBe(1048576));"}};
    input.tokens = mr::ui::detail::makeTokenBroker({});
    const char* seen = nullptr;
    input.onTestsStart = [&seen](const core::Response& response) { seen = response.body.data(); };
    mr::ui::detail::PipelineResult result;
    const auto token = std::make_shared<mr::http::CancelToken>();
    std::unique_ptr<QThread> worker(
        QThread::create([&] { result = mr::ui::detail::runPipeline(std::move(input), token); }));
    worker->setStackSize(8U * 1024U * 1024U);
    worker->start();
    ASSERT_TRUE(worker->wait(30000));
    ASSERT_TRUE(result.response.has_value()) << result.error.toStdString();
    ASSERT_EQ(result.tests.size(), 1U);
    EXPECT_TRUE(result.tests[0].passed) << result.tests[0].message;
    EXPECT_EQ(result.response->body.size(), big.size());
    ASSERT_NE(seen, nullptr);
    // The buffer the scripts read is the one the result hands on: moved through, not copied.
    EXPECT_EQ(result.response->body.data(), seen);
}

/// `~MainWindow` drains the pipeline pool: work there that no tab or runner owns (and so no
/// controller settles) still ends before the window is gone, so no worker outlives it.
TEST_F(ScriptSend, ClosingDrainsThePipelinePool) {
    makeWindow();
    std::atomic<bool> started{false};
    std::atomic<bool> finished{false};
    mr::ui::detail::pipelinePool().start([&] {
        started = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        finished = true;
    });
    ASSERT_TRUE(waitFor([&] { return started.load(); }, [] { return QString("not started"); }));
    tabs = nullptr;
    window.reset();
    const int running = mr::ui::detail::pipelinePool().activeThreadCount();
    EXPECT_EQ(running, 0);
    EXPECT_TRUE(finished.load());
    mr::ui::detail::pipelinePool().waitForDone(); // never leave the task behind the test
}

TEST_F(ScriptSend, SendUsesFolderValue) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo?n={{n}}"), {}, {core::Variable{.name = "n", .value = "env"}},
                   {core::Variable{.name = "n", .value = "folder"}});
    sendAndSettle();
    EXPECT_EQ(echo.seen(&Echo::n), "folder");
}

TEST_F(ScriptSend, FolderSetKeepsTrackedFiles) {
    Echo echo;
    TestServer server;
    echo.attach(server);
    makeWindow();
    openCollection(server.url("/echo?t={{pets:last_id}}"),
                   {.requestTest = R"(folder.set("pets:last_id", res.json().token);)"}, {},
                   {core::Variable{.name = "pets:last_id", .value = ""}});
    const auto before = trackedFiles(dir);
    sendAndSettle();
    EXPECT_EQ(echo.seen(&Echo::t), "");
    EXPECT_TRUE(QFile::exists(dir + "/pets/folder.local.yaml"));
    EXPECT_TRUE(readAll(dir + "/pets/folder.local.yaml").contains("abc"));
    EXPECT_EQ(session->localState().folders.at("pets").at("pets:last_id"), "abc");
    sendAndSettle();
    EXPECT_EQ(echo.seen(&Echo::t), "abc");
    EXPECT_EQ(trackedFiles(dir), before);
}

TEST_F(ScriptSend, MissingFolderSecretMessage) {
    TestServer server;
    makeWindow();
    openCollection(server.url("/echo?t={{key}}"), {}, {},
                   {core::Variable{.name = "key", .value = "", .secret = true}});
    sendAndSettle();
    EXPECT_TRUE(editor->statusText().contains(
        "Secret variable \"key\" has no value on this machine; set its current value in the "
        "folder's Properties › Variables"))
        << editor->statusText().toStdString();
}
