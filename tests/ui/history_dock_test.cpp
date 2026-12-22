#include "collection_wiring.h"
#include "mr/storage/app_data.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/history_dock.h"
#include "mr/ui/history_store.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>
#include <sstream>
#include <test_server.h>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CodeEditor;
using mr::ui::CollectionSession;
using mr::ui::CollectionWiring;
using mr::ui::HistoryStore;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

class HistoryUi : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        server.server().Get("/pets", [](const httplib::Request&, httplib::Response& res) {
            res.set_content("[\"rex\"]", "application/json");
        });
        server.server().Get("/login", [](const httplib::Request&, httplib::Response& res) {
            res.set_header("Set-Cookie", "sid=SECRETSID; Path=/; Max-Age=3600");
            res.set_content("ok", "text/plain");
        });
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        store = window->findChild<HistoryStore*>();
        ASSERT_NE(store, nullptr);
        store->requestLoad();
        ASSERT_TRUE(waitFor([&] { return store->isLoaded(); }, [] { return QString(); }));
    }

    static void send(RequestEditor* editor, const QString& url) {
        editor->findChild<QLineEdit*>("urlEdit")->setText(url);
        auto* button = editor->findChild<QPushButton*>("sendButton");
        QTest::mouseClick(button, Qt::LeftButton);
        EXPECT_TRUE(
            waitFor([&] { return button->text() == "Send"; }, [&] { return button->text(); }));
    }

    void showDock() {
        auto* action = window->findChild<QAction*>("historyAction");
        ASSERT_NE(action, nullptr);
        action->trigger(); // what a click on View > History does
        ASSERT_TRUE(waitFor([&] { return window->findChild<QWidget*>("historyDock")->isVisible(); },
                            [] { return QString(); }));
    }

    std::vector<core::HistoryEntry> onDisk() {
        store->flush();
        std::string error;
        return mr::storage::loadHistory(paths.dataDir, error);
    }

    QTemporaryDir tmp;
    AppPaths paths;
    TestServer server;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    HistoryStore* store = nullptr;
};

} // namespace

TEST_F(HistoryUi, SendAddsHistoryEntry) {
    ASSERT_NE(store, nullptr);
    send(tabs->currentEditor(), QString::fromStdString(server.url("/pets")));
    ASSERT_TRUE(waitFor([&] { return store->entries().size() == 1; }, [] { return QString(); }));
    const auto saved = onDisk();
    ASSERT_EQ(saved.size(), 1U);
    EXPECT_EQ(saved[0].request.url, server.url("/pets"));
    EXPECT_EQ(saved[0].request.method, "GET");
    ASSERT_TRUE(saved[0].response);
    EXPECT_EQ(saved[0].response->status, 200);
    EXPECT_EQ(saved[0].response->body, "[\"rex\"]");
    EXPECT_GT(saved[0].sentAtMs, 0);
    EXPECT_EQ(saved[0].collectionDir, "");

    showDock();
    FIND(list, QListWidget, *window, "historyList");
    ASSERT_EQ(list->count(), 1);
    EXPECT_TRUE(
        list->item(0)->text().contains("GET  200  " + QString::fromStdString(server.url("/pets"))))
        << list->item(0)->text().toStdString();

    // A send that cannot start (nothing to connect to is a failure; an unresolved variable is not
    // a send at all).
    send(tabs->currentEditor(), "{{nope}}/x");
    EXPECT_EQ(onDisk().size(), 1U);
    send(tabs->currentEditor(), "http://127.0.0.1:1/x");
    const auto after = onDisk();
    ASSERT_EQ(after.size(), 2U);
    EXPECT_FALSE(after[1].response);
    EXPECT_FALSE(after[1].error.empty());
    ASSERT_TRUE(waitFor([&] { return list->count() == 2; }, [] { return QString(); }));
    EXPECT_TRUE(list->item(0)->text().contains(QString::fromUtf8("\u2014"))); // newest first
}

TEST_F(HistoryUi, HistoryStoresTypedNotResolvedRequest) {
    CollectionSession* session = window->createCollection(tmp.path() + "/pets", "pets");
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables(
        "dev", {core::Variable{.name = "base", .value = server.url(""), .secret = false},
                core::Variable{.name = "key", .value = "", .secret = true}}));
    ASSERT_TRUE(session->setCurrentValue(std::string("dev"), "key", "TOP-SECRET-VALUE"));
    ASSERT_TRUE(session->setActiveEnvironment(std::string("dev")));
    const auto path = session->addRequest({}, "List");
    ASSERT_TRUE(path.has_value());
    const core::RequestItem* item = core::findRequest(session->collection(), *path);
    RequestEditor* editor =
        tabs->openItem(CollectionWiring::key(tmp.path() + "/pets"), *path, *item);
    editor->findChild<QLineEdit*>("urlEdit")->setText("{{base}}/pets?k={{key}}");
    auto* button = editor->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(button, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return store->entries().size() == 1; }, [] { return QString(); }));

    const auto saved = onDisk();
    ASSERT_EQ(saved.size(), 1U);
    EXPECT_EQ(saved[0].request.url, "{{base}}/pets?k={{key}}");
    EXPECT_EQ(saved[0].environment, "dev");
    EXPECT_EQ(saved[0].itemPath, core::ItemPath{"list"});
    EXPECT_EQ(saved[0].name, "List");
    EXPECT_EQ(saved[0].collectionDir, CollectionWiring::key(tmp.path() + "/pets").toStdString());
    ASSERT_TRUE(saved[0].response);
    EXPECT_EQ(saved[0].response->status, 200);

    std::ifstream in(mr::storage::historyFile(paths.dataDir), std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str().find("TOP-SECRET-VALUE"), std::string::npos);
}

TEST_F(HistoryUi, DoubleClickReopensWithResponse) {
    send(tabs->currentEditor(), QString::fromStdString(server.url("/pets")));
    showDock();
    FIND(list, QListWidget, *window, "historyList");
    ASSERT_TRUE(waitFor([&] { return list->count() == 1; }, [] { return QString(); }));
    const int before = tabs->count();
    emit list->itemDoubleClicked(list->item(0));
    ASSERT_EQ(tabs->count(), before + 1);
    auto* opened = tabs->currentEditor();
    ASSERT_NE(opened, nullptr);
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()),
              "GET " + QString::fromStdString(server.url("/pets")) + " (history)");
    EXPECT_EQ(opened->findChild<QLineEdit*>("urlEdit")->text(),
              QString::fromStdString(server.url("/pets")));
    EXPECT_TRUE(opened->statusText().contains("From history"));
    EXPECT_NE(opened, tabs->widget(0));
    // The stored response is shown, not re-fetched.
    auto* status = opened->findChild<QLabel*>("statusLabel");
    ASSERT_NE(status, nullptr);
    EXPECT_TRUE(status->text().contains("200")) << status->text().toStdString();
    auto* body = opened->findChild<CodeEditor*>("responseEditor");
    ASSERT_NE(body, nullptr);
    EXPECT_TRUE(body->toPlainText().contains("rex"));
    EXPECT_FALSE(opened->isBusy());
}

TEST_F(HistoryUi, ClearHistoryEmptiesDock) {
    send(tabs->currentEditor(), QString::fromStdString(server.url("/pets")));
    showDock();
    FIND(list, QListWidget, *window, "historyList");
    FIND(clear, QPushButton, *window, "clearHistoryButton");
    FIND(message, QLabel, *window, "statusMessage");
    ASSERT_TRUE(waitFor([&] { return list->count() == 1; }, [] { return QString(); }));
    QTest::mouseClick(clear, Qt::LeftButton);
    EXPECT_EQ(list->count(), 0);
    EXPECT_EQ(message->text(), "History cleared");
    EXPECT_TRUE(onDisk().empty());
    EXPECT_TRUE(store->entries().empty());
}

TEST_F(HistoryUi, SetCookieIsNotStored) {
    send(tabs->currentEditor(), QString::fromStdString(server.url("/login")));
    ASSERT_TRUE(waitFor([&] { return store->entries().size() == 1; }, [] { return QString(); }));
    const auto saved = onDisk();
    ASSERT_EQ(saved.size(), 1U);
    ASSERT_TRUE(saved[0].response);
    for (const core::Header& h : saved[0].response->headers) {
        EXPECT_NE(h.name, "Set-Cookie");
    }
    std::ifstream in(mr::storage::historyFile(paths.dataDir), std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str().find("SECRETSID"), std::string::npos);
}

TEST_F(HistoryUi, TypedCredentialsAreNotStored) {
    core::HistoryEntry e;
    e.sentAtMs = 1;
    e.request.url = "http://x/";
    e.request.auth.kind = core::AuthKind::Bearer;
    e.request.auth.token = "typed-token";
    e.request.headers = {{"Authorization", "Bearer typed-header", true}};
    store->add(e);
    ASSERT_EQ(store->entries().size(), 1U);
    EXPECT_EQ(store->entries()[0].request.auth.token, "");
    // Reopening shows the fields empty.
    RequestEditor* opened = tabs->openFromHistory(store->entries()[0]);
    EXPECT_EQ(opened->item().request.auth.token, "");
    EXPECT_EQ(opened->item().request.headers.at(0).value, "");
    const auto saved = onDisk();
    ASSERT_EQ(saved.size(), 1U);
    EXPECT_EQ(saved[0].request.auth.token, "");
}

TEST_F(HistoryUi, PlaceholderCredentialsAreKept) {
    core::HistoryEntry e;
    e.sentAtMs = 1;
    e.request.url = "http://x/";
    e.request.auth.kind = core::AuthKind::Bearer;
    e.request.auth.token = "{{token}}";
    e.request.headers = {{"Authorization", "Bearer {{token}}", true}};
    store->add(e);
    ASSERT_EQ(store->entries().size(), 1U);
    EXPECT_EQ(store->entries()[0].request.auth.token, "{{token}}");
    RequestEditor* opened = tabs->openFromHistory(store->entries()[0]);
    EXPECT_EQ(opened->item().request.auth.token, "{{token}}");
    EXPECT_EQ(opened->item().request.headers.at(0).value, "Bearer {{token}}");
}

TEST_F(HistoryUi, DockLoadsOffTheUiThread) {
    // A history of about 20 MB, written before the window exists.
    const auto dir = pathOf(tmp.path() + "/big-data");
    core::HistoryEntry e;
    e.sentAtMs = 5;
    e.request.url = "http://x/old";
    e.response = core::Response{};
    e.response->status = 200;
    e.response->body = std::string(50'000, 'x');
    std::string error;
    ASSERT_TRUE(mr::storage::appendHistory(dir, e, {}, error)) << error;
    std::string one;
    {
        std::ifstream in(mr::storage::historyFile(dir), std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        one = text.str();
    }
    {
        std::ofstream out(mr::storage::historyFile(dir), std::ios::binary | std::ios::app);
        for (int i = 0; i < 399; ++i) {
            out << one;
        }
    }
    AppPaths bigPaths{.configDir = pathOf(tmp.path() + "/big-config"), .dataDir = dir};
    MainWindow big(bigPaths, nullptr);
    big.show();
    auto* bigStore = big.findChild<HistoryStore*>();
    ASSERT_NE(bigStore, nullptr);
    big.findChild<QAction*>("historyAction")->trigger();
    FIND(list, QListWidget, big, "historyList");
    ASSERT_TRUE(waitFor([&] { return big.findChild<QWidget*>("historyDock")->isVisible(); },
                        [] { return QString(); }));
    // Showing the dock read nothing on this thread: the list says so and the entries come later.
    EXPECT_FALSE(bigStore->isLoaded());
    ASSERT_EQ(list->count(), 1);
    EXPECT_EQ(list->item(0)->text(), QString::fromUtf8("Loading\u2026"));
    ASSERT_TRUE(waitFor([&] { return list->count() == 400; },
                        [&] { return QString::number(list->count()); }, 20000));
    EXPECT_TRUE(bigStore->isLoaded());
}

TEST_F(HistoryUi, DockMatchesFileAfterSizeTrim) {
    const auto dir = pathOf(tmp.path() + "/trim-data");
    mr::storage::HistoryLimits limits;
    limits.maxFileBytes = 6000;
    HistoryStore small(dir, limits);
    mr::ui::HistoryDock dock(&small);
    dock.show();
    ASSERT_TRUE(waitFor([&] { return small.isLoaded(); }, [] { return QString(); }));
    for (int i = 0; i < 30; ++i) {
        core::HistoryEntry e;
        e.sentAtMs = 1000 + i;
        e.request.url = "http://x/" + std::to_string(i);
        e.response = core::Response{};
        e.response->status = 200;
        e.response->body = std::string(500, 'x');
        small.add(e);
    }
    small.flush();
    std::string error;
    const auto file = mr::storage::loadHistory(dir, error);
    ASSERT_FALSE(file.empty());
    EXPECT_LT(file.size(), 30U);
    auto* list = dock.findChild<QListWidget*>("historyList");
    ASSERT_NE(list, nullptr);
    ASSERT_TRUE(waitFor(
        [&] {
            const auto& mem = small.entries();
            return mem.size() == file.size() && list->count() == static_cast<int>(file.size()) &&
                   mem.front().sentAtMs == file.front().sentAtMs;
        },
        [&] {
            return QString::number(small.entries().size()) + " vs " + QString::number(file.size());
        }));
    EXPECT_EQ(small.entries().back().sentAtMs, 1029);
}

TEST_F(HistoryUi, FailedWriteIsReportedOnceUntilAWriteSucceeds) {
    const auto dir = pathOf(tmp.path() + "/fail-data");
    QDir().mkpath(tmp.path() + "/fail-data");
    const QString blocker = tmp.path() + "/fail-data/history";
    {
        QFile f(blocker);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly)); // a file where the folder should be
    }
    HistoryStore broken(dir);
    int problems = 0;
    QObject::connect(&broken, &HistoryStore::problem, [&problems] { ++problems; });
    const auto addOne = [&broken](int i) {
        core::HistoryEntry e;
        e.sentAtMs = 1000 + i;
        e.request.url = "http://x/" + std::to_string(i);
        broken.add(e);
    };
    for (int i = 0; i < 3; ++i) {
        addOne(i);
    }
    broken.flush();
    ASSERT_TRUE(waitFor([&] { return problems >= 1; }, [] { return QString("no problem"); }));
    QTest::qWait(100);
    EXPECT_EQ(problems, 1);
    // A write that works re-arms the report.
    ASSERT_TRUE(QFile::remove(blocker));
    addOne(10);
    broken.flush();
    EXPECT_EQ(problems, 1);
    ASSERT_TRUE(QDir(blocker).removeRecursively());
    QFile f(blocker);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.close();
    addOne(11);
    broken.flush();
    ASSERT_TRUE(waitFor([&] { return problems == 2; }, [&] { return QString::number(problems); }));
}
