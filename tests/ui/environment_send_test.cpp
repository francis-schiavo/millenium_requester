#include "collection_wiring.h"
#include "mr/storage/app_data.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/app_state.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <atomic>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <test_server.h>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionWiring;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;

core::Variable var(std::string name, std::string value, bool secret = false) {
    return core::Variable{.name = std::move(name), .value = std::move(value), .secret = secret};
}

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

/// Records the query value `e` (or the whole target) of every request to /x.
struct Hits {
    std::atomic<int> count{0};
    std::mutex mutex;
    std::string last;

    [[nodiscard]] std::string lastValue() {
        const std::scoped_lock lock(mutex);
        return last;
    }

    void attach(TestServer& server, std::chrono::milliseconds delay = {}) {
        server.server().Get("/x",
                            [this, delay](const httplib::Request& req, httplib::Response& res) {
                                {
                                    const std::scoped_lock lock(mutex);
                                    last = req.get_param_value("e");
                                }
                                ++count;
                                if (delay.count() > 0) {
                                    std::this_thread::sleep_for(delay);
                                }
                                res.set_content("ok", "text/plain");
                            });
    }
};

class EnvironmentSend : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        iniPath = tmp.path() + "/settings.ini";
    }

    void makeWindow() {
        settings = std::make_unique<QSettings>(iniPath, QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
    }

    /// Creates a collection with one request "One" whose URL is `url`, opened in its own tab.
    CollectionSession* openCollectionWith(const QString& name, const QString& url,
                                          RequestEditor** editorOut) {
        CollectionSession* session = window->createCollection(tmp.path() + "/" + name, name);
        if (session == nullptr) {
            return nullptr;
        }
        const auto path = session->addRequest({}, "One");
        if (!path) {
            return nullptr;
        }
        const core::RequestItem* item = core::findRequest(session->collection(), *path);
        RequestEditor* editor =
            tabs->openItem(CollectionWiring::key(tmp.path() + "/" + name), *path, *item);
        editor->findChild<QLineEdit*>("urlEdit")->setText(url);
        *editorOut = editor;
        return session;
    }

    void chooseInCombo(const QString& text) {
        auto* combo = window->findChild<QComboBox*>("environmentCombo");
        ASSERT_NE(combo, nullptr);
        const int index = combo->findText(text);
        ASSERT_GE(index, 0) << text.toStdString();
        combo->setCurrentIndex(index);
    }

    /// Presses Send in `editor` and waits until the button is back to "Send".
    static void sendAndSettle(RequestEditor* editor) {
        auto* send = editor->findChild<QPushButton*>("sendButton");
        QTest::mouseClick(send, Qt::LeftButton);
        EXPECT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
    }

    QTemporaryDir tmp;
    AppPaths paths;
    QString iniPath;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
};

} // namespace

TEST_F(EnvironmentSend, SendUsesActiveEnvironment) {
    TestServer devServer;
    TestServer prodServer;
    Hits devHits;
    Hits prodHits;
    devHits.attach(devServer);
    prodHits.attach(prodServer);
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openCollectionWith("pets", "{{base}}/x", &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->addEnvironment("Prod").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("base", devServer.url(""))}));
    ASSERT_TRUE(session->updateEnvironmentVariables("prod", {var("base", prodServer.url(""))}));

    chooseInCombo("Dev");
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>("dev"));
    sendAndSettle(editor);
    EXPECT_EQ(devHits.count.load(), 1);
    EXPECT_EQ(prodHits.count.load(), 0);

    chooseInCombo("Prod");
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>("prod"));
    sendAndSettle(editor);
    EXPECT_EQ(devHits.count.load(), 1);
    EXPECT_EQ(prodHits.count.load(), 1);

    // The choice is remembered per collection, outside the collection.
    QSettings reread(iniPath, QSettings::IniFormat);
    EXPECT_EQ(
        mr::ui::AppState(reread).activeEnvironment(CollectionWiring::key(tmp.path() + "/pets")),
        "prod");
    FIND(envStatus, QLabel, *window, "statusEnvironment");
    EXPECT_EQ(envStatus->text(), "Env: Prod");
    chooseInCombo("No environment");
    EXPECT_EQ(envStatus->text(), "Env: none");
    EXPECT_FALSE(session->activeEnvironment().has_value());
}

TEST_F(EnvironmentSend, ActiveEnvironmentIsRestoredWithTheCollection) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openCollectionWith("pets", "http://127.0.0.1:1/", &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    chooseInCombo("Dev");
    ASSERT_TRUE(session->flush());
    window.reset();
    makeWindow();
    CollectionSession* reopened = window->openCollection(tmp.path() + "/pets");
    ASSERT_NE(reopened, nullptr);
    EXPECT_EQ(reopened->activeEnvironment(), std::optional<std::string>("dev"));
}

TEST_F(EnvironmentSend, SecretWithoutValueStopsSend) {
    TestServer server;
    Hits hits;
    hits.attach(server);
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session =
        openCollectionWith("pets", QString::fromStdString(server.url("/x?e={{token}}")), &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("token", "", true)}));
    chooseInCombo("Dev");
    FIND(message, QLabel, *window, "statusMessage");

    sendAndSettle(editor);
    const QString expected = QString::fromUtf8(
        "Secret variable \"token\" has no value on this machine; set its current value in "
        "Environment \u203a Manage Environments");
    ASSERT_TRUE(
        waitFor([&] { return message->text() == expected; }, [&] { return message->text(); }));
    QTest::qWait(150);
    EXPECT_EQ(hits.count.load(), 0);

    // With a value on this machine the same request goes out.
    ASSERT_TRUE(session->setCurrentValue(std::string("dev"), "token", "s3"));
    sendAndSettle(editor);
    ASSERT_TRUE(waitFor([&] { return hits.count.load() == 1; }, [] { return QString(); }));
    EXPECT_EQ(hits.lastValue(), "s3");
}

TEST_F(EnvironmentSend, SecretWithoutValueUsesLowerScopeValueAndSends) {
    TestServer server;
    Hits hits;
    hits.attach(server);
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session =
        openCollectionWith("pets", QString::fromStdString(server.url("/x?e={{token}}")), &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->updateCollectionVariables({var("token", "lower")}));
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("token", "", true)}));
    chooseInCombo("Dev");
    FIND(message, QLabel, *window, "statusMessage");
    sendAndSettle(editor);
    ASSERT_TRUE(waitFor([&] { return hits.count.load() == 1; }, [&] { return message->text(); }));
    EXPECT_EQ(hits.lastValue(), "lower");
    EXPECT_FALSE(message->text().contains("Secret variable"));
}

TEST_F(EnvironmentSend, SeveralSecretsWithoutValueUsePluralWording) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session =
        openCollectionWith("pets", "http://127.0.0.1:1/?a={{a}}&b={{b}}", &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(
        session->updateEnvironmentVariables("dev", {var("a", "", true), var("b", "", true)}));
    chooseInCombo("Dev");
    FIND(message, QLabel, *window, "statusMessage");
    sendAndSettle(editor);
    const QString expected = QString::fromUtf8(
        "Secret variables \"a\", \"b\" have no value on this machine; set their current value in "
        "Environment \u203a Manage Environments");
    EXPECT_TRUE(
        waitFor([&] { return message->text() == expected; }, [&] { return message->text(); }));
}

TEST_F(EnvironmentSend, GlobalsResolveInScratchTabs) {
    TestServer server;
    Hits hits;
    hits.attach(server);
    core::Globals globals;
    globals.variables = {var("base", server.url(""))};
    std::string error;
    ASSERT_TRUE(mr::storage::saveGlobals(paths.configDir / "globals.yaml", globals, error))
        << error;
    makeWindow();
    RequestEditor* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    editor->findChild<QLineEdit*>("urlEdit")->setText("{{base}}/x?e=scratch");
    auto* combo = window->findChild<QComboBox*>("environmentCombo");
    ASSERT_NE(combo, nullptr);
    EXPECT_FALSE(combo->isEnabled());
    sendAndSettle(editor);
    ASSERT_TRUE(waitFor([&] { return hits.count.load() == 1; }, [] { return QString(); }));
    EXPECT_EQ(hits.lastValue(), "scratch");
}

TEST_F(EnvironmentSend, InFlightRequestKeepsItsScopes) {
    TestServer server;
    Hits hits;
    hits.attach(server, std::chrono::milliseconds(300));
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session =
        openCollectionWith("pets", QString::fromStdString(server.url("/x?e={{tag}}")), &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->addEnvironment("Prod").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("tag", "dev")}));
    ASSERT_TRUE(session->updateEnvironmentVariables("prod", {var("tag", "prod")}));
    chooseInCombo("Dev");

    auto* send = editor->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Cancel"; }, [&] { return send->text(); }));
    chooseInCombo("Prod");
    ASSERT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
    EXPECT_EQ(hits.count.load(), 1);
    EXPECT_EQ(hits.lastValue(), "dev");
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>("prod"));
}

TEST_F(EnvironmentSend, ClosingTheTabMidSendStillAppliesItsVariableEdits) {
    TestServer server;
    Hits hits;
    hits.attach(server, std::chrono::milliseconds(400));
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session =
        openCollectionWith("pets", QString::fromStdString(server.url("/x?e=1")), &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    chooseInCombo("Dev");
    ASSERT_TRUE(session->updateFolderScripts({}, std::string("env.set('from_script', '1');"),
                                             std::string()));
    auto* send = editor->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Cancel"; }, [&] { return send->text(); }));
    // The pre-request script has run once the request is at the server.
    ASSERT_TRUE(waitFor([&] { return hits.count.load() == 1; }, [] { return QString("no hit"); }));
    tabs->closeEditor(editor);
    ASSERT_TRUE(waitFor(
        [&] {
            const auto& all = session->localState().environments;
            const auto it = all.find("dev");
            return it != all.end() && it->second.contains("from_script");
        },
        [] { return QString("the script's value never reached the session"); }));
    EXPECT_EQ(session->localState().environments.at("dev").at("from_script"), "1");
}

TEST_F(EnvironmentSend, ComboFollowsCurrentTabsCollection) {
    makeWindow();
    RequestEditor* first = nullptr;
    RequestEditor* second = nullptr;
    CollectionSession* a = openCollectionWith("alpha", "http://127.0.0.1:1/", &first);
    ASSERT_NE(a, nullptr);
    ASSERT_TRUE(a->addEnvironment("Alpha One").has_value());
    ASSERT_TRUE(a->addEnvironment("Alpha Two").has_value());
    ASSERT_TRUE(a->setActiveEnvironment(std::string("alpha-one")));
    CollectionSession* b = openCollectionWith("beta", "http://127.0.0.1:1/", &second);
    ASSERT_NE(b, nullptr);
    ASSERT_TRUE(b->addEnvironment("Beta").has_value());
    ASSERT_TRUE(b->setActiveEnvironment(std::string("beta")));

    FIND(combo, QComboBox, *window, "environmentCombo");
    FIND(envStatus, QLabel, *window, "statusEnvironment");
    tabs->setCurrentWidget(second);
    EXPECT_TRUE(combo->isEnabled());
    EXPECT_EQ(combo->currentText(), "Beta");
    EXPECT_EQ(combo->count(), 2);
    EXPECT_EQ(envStatus->text(), "Env: Beta");

    tabs->setCurrentWidget(first);
    EXPECT_EQ(combo->currentText(), "Alpha One");
    EXPECT_EQ(combo->count(), 3);
    EXPECT_EQ(combo->itemText(0), "No environment");
    EXPECT_EQ(envStatus->text(), "Env: Alpha One");

    // The menu mirrors the combo: one checkable item per environment, the active one checked.
    QStringList checked;
    QStringList all;
    for (QMenu* menu : window->findChildren<QMenu*>()) {
        if (menu->title() != "E&nvironment") {
            continue;
        }
        for (QAction* action : menu->actions()) {
            if (action->isCheckable()) {
                all << action->text();
                if (action->isChecked()) {
                    checked << action->text();
                }
            }
        }
    }
    EXPECT_EQ(all, (QStringList{"Alpha One", "Alpha Two"}));
    EXPECT_EQ(checked, QStringList{"Alpha One"});

    RequestEditor* scratch = tabs->openScratch();
    ASSERT_NE(scratch, nullptr);
    EXPECT_FALSE(combo->isEnabled());
    EXPECT_EQ(combo->currentText(), "No environment");
    EXPECT_EQ(envStatus->text(), "Env: none");
}

TEST_F(EnvironmentSend, CopyAsCurlUsesEnvironmentValues) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openCollectionWith("pets", "{{base}}/x?q={{missing}}", &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("base", "http://dev.example")}));
    chooseInCombo("Dev");
    QGuiApplication::clipboard()->setText("");
    editor->copyAsCurl();
    const QString text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.contains("http://dev.example/x")) << text.toStdString();
    EXPECT_TRUE(text.contains("{{missing}}")) << text.toStdString(); // placeholders stay
}

TEST_F(EnvironmentSend, EnvironmentDeletedOnDiskFallsBackToNone) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openCollectionWith("pets", "http://127.0.0.1:1/", &editor);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    chooseInCombo("Dev");
    FIND(combo, QComboBox, *window, "environmentCombo");
    FIND(envStatus, QLabel, *window, "statusEnvironment");
    ASSERT_EQ(envStatus->text(), "Env: Dev");
    ASSERT_TRUE(QFile::remove(tmp.path() + "/pets/environments/dev.yaml"));
    ASSERT_TRUE(waitFor(
        [&] {
            return combo->currentText() == "No environment" && envStatus->text() == "Env: none";
        },
        [&] { return combo->currentText() + " / " + envStatus->text(); }));
    EXPECT_EQ(combo->count(), 1);
    EXPECT_FALSE(session->activeEnvironment().has_value());
}

TEST_F(EnvironmentSend, RememberedEnvironmentThatNoLongerExistsIsIgnored) {
    makeWindow();
    RequestEditor* editor = nullptr;
    ASSERT_NE(openCollectionWith("pets", "http://127.0.0.1:1/", &editor), nullptr);
    window.reset();
    {
        QSettings seeded(iniPath, QSettings::IniFormat);
        mr::ui::AppState(seeded).setActiveEnvironment(CollectionWiring::key(tmp.path() + "/pets"),
                                                      "gone");
    }
    makeWindow();
    CollectionSession* reopened = window->openCollection(tmp.path() + "/pets");
    ASSERT_NE(reopened, nullptr);
    EXPECT_FALSE(reopened->activeEnvironment().has_value());
}

TEST(TestIsolation, DefaultPathsAreTheQtTestModeOnes) {
    // The test main enables QStandardPaths test mode, so a default-constructed MainWindow never
    // reads the real app's globals.yaml.
    // Qt names the test-mode location ".qttest" on Unix and "qttest" on Windows.
    ASSERT_TRUE(QStandardPaths::isTestModeEnabled());
    const QString dir =
        QString::fromStdU16String(mr::ui::AppPaths::standard().configDir.u16string());
    EXPECT_EQ(dir,
              QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)));
    EXPECT_TRUE(dir.contains("qttest", Qt::CaseInsensitive)) << dir.toStdString();
}
