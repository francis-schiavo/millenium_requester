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
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        store = window->findChild<HistoryStore*>();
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
