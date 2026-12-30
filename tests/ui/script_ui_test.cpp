#include "collection_wiring.h"
#include "collection_wiring_scripts.h"
#include "mr/core/collection.h"
#include "mr/storage/app_data.h"
#include "mr/storage/store.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/environment_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/preferences_dialog.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "test_results_view.h"
#include "variable_table.h"

#include <QAction>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFile>
#include <QGuiApplication>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QVariant>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>
#include <string>
#include <test_server.h>
#ifdef __linux__
#include <unistd.h>
#endif

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CodeEditor;
using mr::ui::CollectionSession;
using mr::ui::CollectionWiring;
using mr::ui::GlobalsDialog;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::VariableTable;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

QString readText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

void writeInPlace(const QString& path, const std::string& text) {
    std::ofstream out(pathOf(path), std::ios::binary | std::ios::trunc);
    out << text;
}

class ScriptUi : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        dir = tmp.path() + "/pets";
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
    }

    void TearDown() override {
        // Let the temporary directory be removed even after a test made a folder read-only.
        QFile::setPermissions(dir + "/environments", QFileDevice::ReadOwner |
                                                         QFileDevice::WriteOwner |
                                                         QFileDevice::ExeOwner);
    }

    /// Collection "Pets API" with environment "Dev", folder "Pets" and request "list" (URL `url`,
    /// scripts as given); opens it with Dev active and the request in a tab.
    void openCollection(const std::string& url, const std::string& requestPre = {},
                        const std::string& requestTest = {}, const std::string& folderPre = {}) {
        core::Collection c;
        c.name = "Pets API";
        c.environments.push_back({.slug = "dev", .name = "Dev", .variables = {}});
        const auto folder = core::addFolder(c, {}, "Pets");
        ASSERT_TRUE(folder.has_value());
        core::findFolder(c, *folder)->preRequestScript = folderPre;
        core::Request request;
        request.url = url;
        const auto path = core::addRequest(c, *folder, "list", request);
        ASSERT_TRUE(path.has_value());
        core::RequestItem* item = core::findRequest(c, *path);
        item->preRequestScript = requestPre;
        item->testScript = requestTest;
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
        ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), c).ok);
        session = window->openCollection(dir);
        ASSERT_NE(session, nullptr);
        ASSERT_TRUE(session->setActiveEnvironment("dev"));
        itemPath = *path;
        const core::RequestItem* loaded = core::findRequest(session->collection(), *path);
        ASSERT_NE(loaded, nullptr);
        editor = tabs->openItem(CollectionWiring::key(dir), *path, *loaded);
        ASSERT_NE(editor, nullptr);
    }

    void sendAndSettle() const {
        auto* send = editor->findChild<QPushButton*>("sendButton");
        QTest::mouseClick(send, Qt::LeftButton);
        EXPECT_TRUE(waitFor([&] { return send->text() == "Send"; },
                            [&] { return send->text() + " / " + editor->statusText(); }, 8000));
    }

    QTemporaryDir tmp;
    AppPaths paths;
    QString dir;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionSession* session = nullptr;
    RequestEditor* editor = nullptr;
    core::ItemPath itemPath;
};

QStringList rows(const QListWidget& list) {
    QStringList out;
    for (int i = 0; i < list.count(); ++i) {
        out << list.item(i)->text();
    }
    return out;
}

} // namespace

TEST_F(ScriptUi, ScriptTabsSaveToFiles) {
    openCollection("http://127.0.0.1:1/x");
    auto* parts = editor->findChild<QTabWidget*>("requestPartTabs");
    ASSERT_NE(parts, nullptr);
    EXPECT_EQ(parts->tabText(5), "Pre-request Script");
    EXPECT_EQ(parts->tabText(6), "Tests");
    FIND(pre, CodeEditor, *editor, "preScriptEditor");
    FIND(test, CodeEditor, *editor, "testScriptEditor");
    pre->setFocus();
    QTest::keyClicks(pre, "console.log(1);");
    test->setFocus();
    QTest::keyClicks(test, "test('t', () => {});");
    EXPECT_TRUE(tabs->isModified(tabs->currentEditor()));
    EXPECT_TRUE(tabs->unsavedReason(tabs->currentEditor()).isEmpty()); // only waits for autosave
    ASSERT_TRUE(waitFor([&] { return readText(dir + "/pets/list.pre.js") == "console.log(1);"; },
                        [&] { return readText(dir + "/pets/list.pre.js"); }));
    ASSERT_TRUE(
        waitFor([&] { return readText(dir + "/pets/list.test.js") == "test('t', () => {});"; },
                [&] { return readText(dir + "/pets/list.test.js"); }));
    // Emptying a script removes its file.
    pre->clear();
    ASSERT_TRUE(waitFor([&] { return !QFile::exists(dir + "/pets/list.pre.js"); },
                        [&] { return QString("still there"); }));
}

TEST_F(ScriptUi, FolderScriptsInProperties) {
    openCollection("http://127.0.0.1:1/x", {}, {}, "console.log('v1');");
    {
        mr::ui::PropertiesDialog dialog(session, {"pets"});
        dialog.show();
        FIND(pre, CodeEditor, dialog, "propertiesPreScript");
        FIND(test, CodeEditor, dialog, "propertiesTestScript");
        EXPECT_EQ(pre->toPlainText(), "console.log('v1');");
        test->setPlainText("test('f', () => {});");
        dialog.accept();
        EXPECT_EQ(dialog.result(), QDialog::Accepted);
    }
    EXPECT_EQ(readText(dir + "/pets/_folder.test.js"), "test('f', () => {});");
    EXPECT_EQ(readText(dir + "/pets/_folder.pre.js"), "console.log('v1');");
    {
        mr::ui::PropertiesDialog dialog(session, {});
        dialog.show();
        FIND(pre, CodeEditor, dialog, "propertiesPreScript");
        pre->setPlainText("console.log('c');");
        dialog.accept();
    }
    EXPECT_EQ(readText(dir + "/_collection.pre.js"), "console.log('c');");
    EXPECT_EQ(session->collection().root.preRequestScript, "console.log('c');");
}

TEST_F(ScriptUi, PropertiesKeepsDiskEditsToUntouchedScripts) {
    openCollection("http://127.0.0.1:1/x", {}, {}, "console.log('v1');");
    mr::ui::PropertiesDialog dialog(session, {"pets"});
    dialog.show();
    FIND(test, CodeEditor, dialog, "propertiesTestScript");
    // The folder's pre-request script changes on disk while the dialog is open.
    writeInPlace(dir + "/pets/_folder.pre.js", "console.log('v2');");
    ASSERT_TRUE(waitFor(
        [&] {
            return core::findFolder(session->collection(), {"pets"})->preRequestScript ==
                   "console.log('v2');";
        },
        [&] { return QString("not reloaded"); }));
    test->setPlainText("test('f', () => {});"); // only the tests are edited in the dialog
    dialog.accept();
    EXPECT_EQ(readText(dir + "/pets/_folder.pre.js"), "console.log('v2');");
    EXPECT_EQ(readText(dir + "/pets/_folder.test.js"), "test('f', () => {});");
}

TEST_F(ScriptUi, PropertiesWritesEditedScriptOverDiskChange) {
    openCollection("http://127.0.0.1:1/x", {}, {}, "console.log('v1');");
    mr::ui::PropertiesDialog dialog(session, {"pets"});
    dialog.show();
    FIND(pre, CodeEditor, dialog, "propertiesPreScript");
    pre->setPlainText("console.log('mine');");
    writeInPlace(dir + "/pets/_folder.pre.js", "console.log('v2');");
    ASSERT_TRUE(waitFor(
        [&] {
            return core::findFolder(session->collection(), {"pets"})->preRequestScript ==
                   "console.log('v2');";
        },
        [&] { return QString("not reloaded"); }));
    dialog.accept();
    // What the user typed in the dialog is what is saved, whatever happened meanwhile.
    EXPECT_EQ(readText(dir + "/pets/_folder.pre.js"), "console.log('mine');");
}

TEST_F(ScriptUi, TestResultsTabShowsCounts) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"), {},
                   "test('good', () => {});\ntest('bad', () => { throw new Error('nope'); });");
    sendAndSettle();
    FIND(results, QListWidget, *editor, "testResultsView");
    auto* responseTabs = editor->findChild<QTabWidget*>("responseTabs");
    ASSERT_NE(responseTabs, nullptr);
    EXPECT_EQ(responseTabs->tabText(2), "Test Results (1/2)");
    EXPECT_EQ(responseTabs->tabText(3), "Console");
    ASSERT_EQ(results->count(), 2);
    EXPECT_EQ(results->item(0)->text(), QString::fromUtf8("\u2713 good"));
    EXPECT_TRUE(results->item(1)->text().startsWith(QString::fromUtf8("\u2717 bad \u2014 ")));
    EXPECT_EQ(results->item(1)->foreground().color(), QColor("#c00000"));
    EXPECT_EQ(results->item(1)->toolTip(), "Request tests");
}

TEST_F(ScriptUi, ThrowingTestScriptShowsScriptErrorRow) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"), {}, "throw new Error('kaboom');");
    sendAndSettle();
    FIND(results, QListWidget, *editor, "testResultsView");
    ASSERT_EQ(results->count(), 1);
    EXPECT_TRUE(results->item(0)->text().contains("Script error"));
    EXPECT_TRUE(results->item(0)->text().contains("kaboom"));
    EXPECT_EQ(editor->findChild<QTabWidget*>("responseTabs")->tabText(2), "Test Results (0/1)");
}

TEST_F(ScriptUi, ConsoleShowsLevels) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"),
                   "console.log('a'); console.info('b'); console.warn('c'); console.error('d');");
    sendAndSettle();
    FIND(console, QListWidget, *editor, "consoleView");
    EXPECT_EQ(rows(*console), (QStringList{"a", "[info] b", "[warn] c", "[error] d"}));
    EXPECT_EQ(console->item(0)->toolTip(), "Request pre-request");
    sendAndSettle(); // cleared on each send: not 8 rows
    EXPECT_EQ(console->count(), 4);
}

TEST_F(ScriptUi, PreferencesChangeLimits) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"), "while (true) {}");
    auto* action = window->findChild<QAction*>("preferencesAction");
    ASSERT_NE(action, nullptr);
    action->trigger();
    auto* dialog = window->findChild<mr::ui::PreferencesDialog*>("preferencesDialog");
    ASSERT_NE(dialog, nullptr);
    auto* time = dialog->findChild<QSpinBox*>("timeLimitSpin");
    auto* memory = dialog->findChild<QSpinBox*>("memoryLimitSpin");
    ASSERT_NE(time, nullptr);
    ASSERT_NE(memory, nullptr);
    EXPECT_EQ(time->value(), 5);
    EXPECT_EQ(time->minimum(), 1);
    EXPECT_EQ(time->maximum(), 300);
    EXPECT_EQ(memory->value(), 64);
    EXPECT_EQ(memory->minimum(), 8);
    EXPECT_EQ(memory->maximum(), 1024);
    // Cancel discards.
    time->setValue(2);
    dialog->reject();
    EXPECT_FALSE(settings->contains("scripts/timeLimitMs"));

    // The closed dialog deletes itself on the next event-loop turn: make sure it is gone first.
    QPointer<mr::ui::PreferencesDialog> old(dialog);
    ASSERT_TRUE(waitFor([&] { return old.isNull(); }, [] { return QString("still alive"); }));
    action->trigger();
    dialog = window->findChild<mr::ui::PreferencesDialog*>("preferencesDialog");
    ASSERT_NE(dialog, nullptr);
    EXPECT_EQ(dialog->findChild<QSpinBox*>("timeLimitSpin")->value(), 5); // discarded
    dialog->findChild<QSpinBox*>("timeLimitSpin")->setValue(1);
    dialog->findChild<QSpinBox*>("memoryLimitSpin")->setValue(32);
    dialog->accept();
    EXPECT_EQ(settings->value("scripts/timeLimitMs").toInt(), 1000);
    EXPECT_EQ(settings->value("scripts/memoryLimitMb").toInt(), 32);

    old = dialog;
    ASSERT_TRUE(waitFor([&] { return old.isNull(); }, [] { return QString("still alive"); }));
    action->trigger(); // a reopened dialog shows what was saved
    dialog = window->findChild<mr::ui::PreferencesDialog*>("preferencesDialog");
    ASSERT_NE(dialog, nullptr);
    EXPECT_EQ(dialog->findChild<QSpinBox*>("timeLimitSpin")->value(), 1);
    EXPECT_EQ(dialog->findChild<QSpinBox*>("memoryLimitSpin")->value(), 32);
    dialog->reject();

    sendAndSettle();
    EXPECT_TRUE(editor->statusText().endsWith(
        QString::fromUtf8("Script stopped after 1 s (limit in Tools \u203A Preferences)")))
        << editor->statusText().toStdString();
}

TEST_F(ScriptUi, LocalOnlyRowsShowAndDeclare) {
    VariableTable table;
    table.load({core::Variable{.name = "a", .value = "1", .secret = false}},
               {{"a", "2"}, {"zed", "9"}});
    ASSERT_EQ(table.rowCount(), 3); // a, zed, blank
    EXPECT_FALSE(table.isLocalOnly(0));
    ASSERT_TRUE(table.isLocalOnly(1));
    EXPECT_TRUE(table.item(1, VariableTable::Name)->font().italic());
    EXPECT_FALSE(table.item(0, VariableTable::Name)->font().italic());
    EXPECT_EQ(table.item(1, VariableTable::Name)->toolTip(),
              "Set on this machine only (not declared in the collection)");
    EXPECT_EQ(table.variables().size(), 1U); // not declared
    EXPECT_EQ(table.currentValues().at("zed"), "9");
    // Only the current value counts on an undeclared row.
    EXPECT_FALSE(table.item(1, VariableTable::Stored)->flags().testFlag(Qt::ItemIsEditable));
    EXPECT_FALSE(table.item(1, VariableTable::Secret)->flags().testFlag(Qt::ItemIsUserCheckable));
    table.declare(1);
    EXPECT_TRUE(table.item(1, VariableTable::Stored)->flags().testFlag(Qt::ItemIsEditable));
    EXPECT_TRUE(table.item(1, VariableTable::Secret)->flags().testFlag(Qt::ItemIsUserCheckable));
    EXPECT_FALSE(table.isLocalOnly(1));
    EXPECT_FALSE(table.item(1, VariableTable::Name)->font().italic());
    ASSERT_EQ(table.variables().size(), 2U);
    EXPECT_EQ(table.variables()[1].name, "zed");
    EXPECT_EQ(table.variables()[1].value, "");
    EXPECT_EQ(table.currentValues().at("zed"), "9");
}

TEST_F(ScriptUi, EnvironmentEditorDeclaresAndDeletesLocalOnly) {
    openCollection("http://127.0.0.1:1/x");
    ASSERT_TRUE(
        session->applyVariableEdits("dev", {{core::EditScope::Environment, "tmp", "1", {}},
                                            {core::EditScope::Environment, "keep", "2", {}}}));
    mr::ui::EnvironmentEditor env(session);
    env.show();
    auto* list = env.findChild<QListWidget*>("environmentList");
    auto* table = env.findChild<VariableTable*>("variableTable");
    ASSERT_NE(list, nullptr);
    ASSERT_NE(table, nullptr);
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->data(Qt::UserRole).toString() == "dev") {
            list->setCurrentRow(i);
        }
    }
    ASSERT_EQ(table->rowCount(), 3); // keep, tmp, blank
    ASSERT_TRUE(table->isLocalOnly(0));
    ASSERT_TRUE(table->isLocalOnly(1));
    table->declare(0);   // keep: becomes a declared variable with an empty stored value
    table->deleteRow(1); // tmp: its value is cleared
    ASSERT_TRUE(env.apply());
    const core::Collection& c = session->collection();
    ASSERT_EQ(c.environments.size(), 1U);
    ASSERT_EQ(c.environments[0].variables.size(), 1U);
    EXPECT_EQ(c.environments[0].variables[0].name, "keep");
    EXPECT_EQ(c.environments[0].variables[0].value, "");
    const auto& local = session->localState().environments.at("dev");
    EXPECT_EQ(local.at("keep"), "2");
    EXPECT_FALSE(local.contains("tmp"));
}

#ifdef __linux__
TEST_F(ScriptUi, FailedVariableSaveShowsInConsole) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"), "env.set('v', '1');");
    // Nothing can be written in environments/: saving the local value fails.
    ASSERT_TRUE(QFile::setPermissions(dir + "/environments",
                                      QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    if (QFile::exists("/proc/self/status") && geteuid() == 0) {
        GTEST_SKIP() << "root ignores directory permissions";
    }
    sendAndSettle();
    bool found = false;
    for (const auto& line : editor->consoleLines()) {
        found = found || (line.origin == "Variables" &&
                          line.level == mr::scripting::LogLevel::Error && !line.text.empty());
    }
    EXPECT_TRUE(found);
    FIND(console, QListWidget, *editor, "consoleView");
    ASSERT_GE(console->count(), 1);
    EXPECT_TRUE(console->item(console->count() - 1)->text().startsWith("[error] "));
    EXPECT_EQ(console->item(console->count() - 1)->toolTip(), "Variables");
    EXPECT_NE(editor->statusText(), "Ready"); // the problem stays on the status bar
}
#endif

TEST_F(ScriptUi, GlobalsDialogKeepsValuesScriptsSetMeanwhile) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"), "globals.set('from_script', 'S');");
    window->findChild<QAction*>("globalsAction")->trigger();
    auto* dialog = window->findChild<GlobalsDialog*>("globalsDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(table, VariableTable, *dialog, "variableTable");
    table->item(0, VariableTable::Name)->setText("mine");
    table->item(0, VariableTable::Current)->setText("M");
    sendAndSettle(); // the script sets a global while the dialog is open
    ASSERT_TRUE(dialog->apply());
    std::string error;
    const core::Globals saved = mr::storage::loadGlobals(paths.configDir / "globals.yaml", error);
    EXPECT_EQ(error, "");
    EXPECT_EQ(saved.current.at("mine"), "M");
    ASSERT_TRUE(saved.current.contains("from_script"));
    EXPECT_EQ(saved.current.at("from_script"), "S");
    // A second apply, with the user clearing a row, still keeps the script's value.
    table->item(0, VariableTable::Current)->setText("");
    ASSERT_TRUE(dialog->apply());
    const core::Globals again = mr::storage::loadGlobals(paths.configDir / "globals.yaml", error);
    EXPECT_FALSE(again.current.contains("mine"));
    EXPECT_EQ(again.current.at("from_script"), "S");
    dialog->reject();
}

TEST_F(ScriptUi, FolderScriptEditedOnDiskIsUsedByNextSend) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"), {}, {}, "console.log('v1');");
    sendAndSettle();
    ASSERT_EQ(editor->consoleLines().size(), 1U);
    EXPECT_EQ(editor->consoleLines()[0].text, "v1");
    writeInPlace(dir + "/pets/_folder.pre.js", "console.log('v2');");
    ASSERT_TRUE(waitFor(
        [&] {
            return core::findFolder(session->collection(), {"pets"})->preRequestScript ==
                   "console.log('v2');";
        },
        [&] { return QString("not reloaded"); }));
    sendAndSettle();
    ASSERT_EQ(editor->consoleLines().size(), 1U);
    EXPECT_EQ(editor->consoleLines()[0].text, "v2");
    EXPECT_EQ(editor->consoleLines()[0].origin, "Folder \"Pets\" pre-request");
}

TEST_F(ScriptUi, GlobalsLocalOnlyTooltipNamesGlobals) {
    core::Globals g;
    g.current["x"] = "1";
    GlobalsDialog dialog(g, paths.configDir / "globals.yaml");
    FIND(table, VariableTable, dialog, "variableTable");
    ASSERT_TRUE(table->isLocalOnly(0));
    EXPECT_EQ(table->item(0, VariableTable::Name)->toolTip(),
              "Set on this machine only (not declared in Globals)");
}

TEST_F(ScriptUi, CrlfFolderScriptSurvivesPropertiesOk) {
    const std::string crlf = "console.log('a');\r\nconsole.log('b');\r\n";
    openCollection("http://127.0.0.1:1/x", {}, {}, crlf);
    ASSERT_EQ(readText(dir + "/pets/_folder.pre.js").toStdString(), crlf);
    mr::ui::PropertiesDialog dialog(session, {"pets"});
    dialog.show();
    FIND(test, CodeEditor, dialog, "propertiesTestScript");
    test->setPlainText("test('f', () => {});");
    // A disk change while the dialog is open (also CRLF) must not be undone by OK.
    const std::string changed = "console.log('c');\r\n";
    writeInPlace(dir + "/pets/_folder.pre.js", changed);
    ASSERT_TRUE(waitFor(
        [&] {
            return core::findFolder(session->collection(), {"pets"})->preRequestScript == changed;
        },
        [] { return QString("not reloaded"); }));
    dialog.accept();
    EXPECT_EQ(readText(dir + "/pets/_folder.pre.js").toStdString(), changed);
    EXPECT_EQ(readText(dir + "/pets/_folder.test.js"), "test('f', () => {});");
}

TEST_F(ScriptUi, CrlfRequestScriptIsNotRewrittenByAnUrlEdit) {
    const std::string crlf = "console.log('a');\r\nconsole.log('b');\r\n";
    openCollection("http://127.0.0.1:1/x", crlf);
    QFile raw(dir + "/pets/list.pre.js");
    ASSERT_TRUE(raw.open(QIODevice::ReadOnly));
    const QByteArray before = raw.readAll();
    raw.close();
    ASSERT_EQ(before.toStdString(), crlf);
    auto* url = editor->findChild<QLineEdit*>("urlEdit");
    url->setFocus();
    QTest::keyClicks(url, "y");
    ASSERT_TRUE(waitFor([&] { return readText(dir + "/pets/list.request.yaml").contains("/xy"); },
                        [] { return QString("url not saved"); }));
    ASSERT_TRUE(raw.open(QIODevice::ReadOnly));
    EXPECT_EQ(raw.readAll(), before);
}

TEST_F(ScriptUi, OpeningARequestWithScriptsIsNotAnEdit) {
    openCollection("http://127.0.0.1:1/x", "console.log(1);", "test('t', () => {});");
    core::RequestItem item = editor->item();
    RequestEditor fresh;
    QSignalSpy spy(&fresh, &RequestEditor::edited);
    fresh.setItem(item);
    QTest::qWait(150); // re-highlighting fires textChanged on a later turn
    EXPECT_EQ(spy.count(), 0);
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(ScriptUi, ConsoleCopiesSelectedLines) {
    TestServer server;
    server.server().Get("/x", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });
    openCollection(server.url("/x"), "console.log('a'); console.warn('b'); console.log('c');");
    sendAndSettle();
    auto* console = editor->findChild<mr::ui::ConsoleView*>("consoleView");
    ASSERT_NE(console, nullptr);
    console->item(0)->setSelected(true);
    console->item(1)->setSelected(true);
    console->setFocus();
    QGuiApplication::clipboard()->setText("");
    QTest::keyClick(console, Qt::Key_C, Qt::ControlModifier);
    EXPECT_EQ(QGuiApplication::clipboard()->text(), "a\n[warn] b");
}

TEST_F(ScriptUi, UpdateFolderScriptsReportsAVanishedFolder) {
    openCollection("http://127.0.0.1:1/x");
    QSignalSpy problems(session, &CollectionSession::problem);
    EXPECT_FALSE(session->updateFolderScripts({"nope"}, std::string("x"), std::nullopt));
    EXPECT_EQ(problems.count(), 1);
}

#ifdef __linux__
TEST_F(ScriptUi, SendFailureKeepsTheVariablesProblemOnTheStatusBar) {
    openCollection("http://127.0.0.1:1/x", "env.set('v', '1'); throw new Error('boom');");
    ASSERT_TRUE(QFile::setPermissions(dir + "/environments",
                                      QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    if (geteuid() == 0) {
        GTEST_SKIP() << "root ignores directory permissions";
    }
    sendAndSettle();
    EXPECT_TRUE(editor->statusText().contains("Pre-request script error"))
        << editor->statusText().toStdString();
    EXPECT_TRUE(editor->statusText().contains(QString::fromUtf8(" \u2014 ")))
        << editor->statusText().toStdString();
    bool found = false;
    for (const auto& line : editor->consoleLines()) {
        found = found || line.origin == "Variables";
    }
    EXPECT_TRUE(found);
}
#endif

TEST(ScriptLimits, HandEditedLimitsAreClamped) {
    QTemporaryDir dir;
    QSettings settings(dir.filePath("s.ini"), QSettings::IniFormat);
    const auto limits = [&](const QVariant& timeMs, const QVariant& memoryMb) {
        settings.setValue("scripts/timeLimitMs", timeMs);
        settings.setValue("scripts/memoryLimitMb", memoryMb);
        return mr::ui::detail::scriptLimits(&settings);
    };
    constexpr std::size_t mb = 1024 * 1024;
    auto l = limits(2000000000, 64);
    EXPECT_EQ(l.wallTime.count(), 300000);
    l = limits(0, 1);
    EXPECT_EQ(l.wallTime.count(), 1000);
    EXPECT_EQ(l.memoryBytes, 8 * mb);
    l = limits(5000, 99999);
    EXPECT_EQ(l.memoryBytes, 1024 * mb);
    l = limits("abc", "abc");
    EXPECT_EQ(l.wallTime.count(), 5000);
    EXPECT_EQ(l.memoryBytes, 64 * mb);
}
