// Insert example: the snippet table runs in the real engine, inserting is one undo step, and every
// script editor has the button.
#include "mr/core/collection.h"
#include "mr/core/digest.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/scripting/api.h"
#include "mr/storage/store.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/main_window.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_editor.h"
#include "script_examples.h"

#include <QAction>
#include <QDialog>
#include <QGridLayout>
#include <QMenu>
#include <QSettings>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QToolButton>
#include <QWidget>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <gtest/gtest.h>
#include <qt_wait.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace core = mr::core;
namespace scripting = mr::scripting;
using mr::ui::CodeEditor;
using mr::ui::detail::ScriptExample;
using mr::ui::detail::scriptExamples;
using mr::ui::detail::ScriptKind;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

const std::string kBody = R"({"name":"Rex"})";
const std::string kSigningKey = "test-key";

core::Request cannedRequest() {
    core::Request r;
    r.method = "POST";
    r.url = "http://127.0.0.1:1/pets";
    r.headers = {{"Accept", "application/json", true}};
    r.body.kind = core::BodyKind::Json;
    r.body.text = kBody;
    return r;
}

core::ScopeValues cannedScopes() {
    core::ScopeValues scopes;
    scopes.environment = core::VariableMap{{"signing_key", kSigningKey}};
    return scopes;
}

core::Response cannedResponse() {
    core::Response r;
    r.status = 200;
    r.reason = "OK";
    r.headers = {{"Content-Type", "application/json", true}};
    r.body = R"({"id": 7, "token": "abc", "items": [1,2]})";
    r.timings.total = std::chrono::milliseconds(120);
    return r;
}

ScriptExample exampleNamed(const QString& title) {
    for (const ScriptExample& example : scriptExamples()) {
        if (example.title == title) {
            return example;
        }
    }
    throw std::runtime_error("no example " + title.toStdString());
}

QStringList titlesOf(ScriptKind kind) {
    QStringList titles;
    for (const ScriptExample& example : scriptExamples()) {
        if (example.kind == kind) {
            titles << example.title;
        }
    }
    return titles;
}

QStringList menuTitles(const QToolButton* button) {
    QStringList titles;
    if (button->menu() != nullptr) {
        for (const QAction* action : button->menu()->actions()) {
            titles << action->text();
        }
    }
    return titles;
}

QAction* menuAction(const QToolButton* button, const QString& title) {
    if (button->menu() == nullptr) {
        return nullptr;
    }
    for (QAction* action : button->menu()->actions()) {
        if (action->text() == title) {
            return action;
        }
    }
    return nullptr;
}

/// The `insertExample` button that shares a parent with `editor` (the one above it).
QToolButton* buttonOf(const CodeEditor* editor) {
    QWidget* page = editor->parentWidget();
    return page == nullptr
               ? nullptr
               : page->findChild<QToolButton*>("insertExample", Qt::FindDirectChildrenOnly);
}

const QStringList kPreTitles{"Set a header", "Set a variable", "Sign with HMAC"};
const QStringList kTestTitles{"Check the status", "Read a JSON field",
                              "Save a value into a variable", "Chain a token to the next request",
                              "Check the response time"};

} // namespace

TEST(ScriptExamples, TitlesAndKinds) {
    const std::vector<ScriptExample>& examples = scriptExamples();
    ASSERT_EQ(examples.size(), 8U);
    QStringList titles;
    for (const ScriptExample& example : examples) {
        titles << example.title;
        EXPECT_FALSE(example.code.trimmed().isEmpty()) << example.title.toStdString();
    }
    EXPECT_EQ(titles, kPreTitles + kTestTitles);
    for (std::size_t i = 0; i < examples.size(); ++i) {
        EXPECT_EQ(examples[i].kind, i < 3 ? ScriptKind::PreRequest : ScriptKind::Test)
            << examples[i].title.toStdString();
    }
}

TEST(ScriptExamples, EverySnippetRuns) {
    for (const ScriptExample& example : scriptExamples()) {
        SCOPED_TRACE(example.title.toStdString());
        const std::string code = example.code.toStdString();
        // Short, commented in its first line, ends with a newline, no `{{...}}` outside comments.
        EXPECT_TRUE(code.starts_with("// "));
        EXPECT_TRUE(code.ends_with("\n"));
        EXPECT_LE(example.code.count('\n'), 8);
        for (const QString& line : example.code.split('\n')) {
            if (!line.trimmed().startsWith(QStringLiteral("//"))) {
                EXPECT_FALSE(line.contains(QStringLiteral("{{"))) << line.toStdString();
            }
        }
        if (example.kind == ScriptKind::PreRequest) {
            scripting::PreRequestInput in;
            in.request = cannedRequest();
            in.scopes = cannedScopes();
            in.stored = in.scopes;
            in.hasEnvironment = true;
            const scripting::PreRequestOutput out =
                scripting::runPreRequest({{"Request pre-request", "pre.js", code}}, in, {}, {});
            ASSERT_FALSE(out.run.error) << out.run.error->message;
            for (const scripting::TestResult& result : out.tests) {
                EXPECT_TRUE(result.passed) << result.name << ": " << result.message;
            }
            if (example.title == "Set a header") {
                EXPECT_NE(out.request.headers, cannedRequest().headers);
            }
            if (example.title == "Set a variable") {
                ASSERT_FALSE(out.edits.empty());
                for (const core::VariableEdit& edit : out.edits) {
                    EXPECT_TRUE(core::isValidVariableName(edit.name)) << edit.name;
                    EXPECT_TRUE(edit.value.has_value());
                }
            }
            if (example.title == "Sign with HMAC") {
                const std::string expected =
                    core::toHex(core::hmac(core::Algorithm::Sha256, kSigningKey, kBody));
                bool found = false;
                for (const core::Header& header : out.request.headers) {
                    found = found || (header.enabled && header.value == expected);
                }
                EXPECT_TRUE(found) << "no header carries " << expected;
            }
        } else {
            scripting::TestsInput in;
            in.sentRequest = cannedRequest();
            in.response = cannedResponse();
            in.scopes = cannedScopes();
            in.stored = in.scopes;
            in.hasEnvironment = true;
            const scripting::TestsOutput out =
                scripting::runTests({{"Request tests", "tests.js", code}}, in, {}, {});
            EXPECT_TRUE(out.errors.empty()) << out.errors.front().message;
            for (const scripting::TestResult& result : out.results) {
                EXPECT_TRUE(result.passed) << result.name << ": " << result.message;
            }
            if (example.title != "Save a value into a variable") {
                EXPECT_FALSE(out.results.empty());
            }
            if (example.title == "Save a value into a variable" ||
                example.title == "Chain a token to the next request") {
                ASSERT_FALSE(out.edits.empty());
                for (const core::VariableEdit& edit : out.edits) {
                    EXPECT_TRUE(core::isValidVariableName(edit.name)) << edit.name;
                    EXPECT_TRUE(edit.value.has_value());
                }
            }
            if (example.title == "Save a value into a variable") {
                EXPECT_EQ(out.edits.front().value, "7");
            }
            if (example.title == "Chain a token to the next request") {
                EXPECT_EQ(out.edits.front().name, "auth_token");
                EXPECT_EQ(out.edits.front().value, "abc");
                EXPECT_TRUE(example.code.contains("{{auth_token}}"));
            }
        }
    }
}

TEST(ScriptExamples, InsertReplacesSelectionInOneUndo) {
    CodeEditor editor;
    editor.setPlainText("abc def");
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(4);
    cursor.setPosition(7, QTextCursor::KeepAnchor);
    editor.setTextCursor(cursor);
    ASSERT_EQ(editor.textCursor().selectedText(), "def");
    const ScriptExample status = exampleNamed("Check the status");
    mr::ui::detail::insertExample(&editor, status);
    // The code ends with a newline already; none is doubled.
    QString expected = "abc \n" + status.code;
    if (!expected.endsWith('\n')) {
        expected += '\n';
    }
    EXPECT_EQ(editor.toPlainText(), expected);
    editor.undo();
    EXPECT_EQ(editor.toPlainText(), "abc def");

    // At a line start nothing goes first; the cursor ends after the snippet.
    CodeEditor empty;
    mr::ui::detail::insertExample(&empty, status);
    EXPECT_EQ(empty.toPlainText(), status.code);
    EXPECT_EQ(empty.textCursor().position(), empty.toPlainText().size());
    // Inserting in front of text: the snippet ends on its own line.
    CodeEditor before;
    before.setPlainText("next();");
    mr::ui::detail::insertExample(&before, status);
    EXPECT_EQ(before.toPlainText(), status.code + "next();");
}

TEST(ScriptExamples, ButtonInEveryScriptEditor) {
    mr::ui::RequestEditor requestEditor;
    requestEditor.show();
    QSignalSpy edited(&requestEditor, &mr::ui::RequestEditor::edited);
    FIND(pre, CodeEditor, requestEditor, "preScriptEditor");
    FIND(tests, CodeEditor, requestEditor, "testScriptEditor");
    FIND(parts, QTabWidget, requestEditor, "requestPartTabs");
    for (CodeEditor* editor : {pre, tests}) {
        const bool isPre = editor == pre;
        SCOPED_TRACE(isPre ? "request pre-request" : "request tests");
        QToolButton* button = buttonOf(editor);
        ASSERT_NE(button, nullptr);
        EXPECT_EQ(button->text(), "Insert example");
        EXPECT_EQ(menuTitles(button), isPre ? kPreTitles : kTestTitles);
        EXPECT_EQ(menuTitles(button), titlesOf(isPre ? ScriptKind::PreRequest : ScriptKind::Test));
        // The editor's page is a tab of the request.
        EXPECT_GE(parts->indexOf(editor->parentWidget()), 0);
        parts->setCurrentWidget(editor->parentWidget());
        EXPECT_TRUE(button->isVisible());
        const int before = static_cast<int>(edited.count());
        const QString title = isPre ? "Set a header" : "Check the status";
        QAction* action = menuAction(button, title);
        ASSERT_NE(action, nullptr);
        action->trigger();
        EXPECT_TRUE(editor->toPlainText().contains(exampleNamed(title).code));
        EXPECT_GT(edited.count(), before);
    }
    const core::RequestItem item = requestEditor.item();
    EXPECT_EQ(QString::fromStdString(item.preRequestScript), exampleNamed("Set a header").code);
    EXPECT_EQ(QString::fromStdString(item.testScript), exampleNamed("Check the status").code);
    // Inserting runs nothing.
    EXPECT_TRUE(requestEditor.testResults().empty());
    EXPECT_TRUE(requestEditor.consoleLines().empty());
    EXPECT_FALSE(requestEditor.isBusy());

    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                                 .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/settings.ini", QSettings::IniFormat);
    mr::ui::MainWindow window(paths, &settings);
    const QString dir = tmp.path() + "/pets";
    core::Collection collection;
    collection.name = "Pets API";
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), collection.name).ok);
    ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), collection).ok);
    mr::ui::CollectionSession* session = window.openCollection(dir);
    ASSERT_NE(session, nullptr);
    mr::ui::PropertiesDialog dialog(session, {}, &window);
    FIND(propsPre, CodeEditor, dialog, "propertiesPreScript");
    FIND(propsTests, CodeEditor, dialog, "propertiesTestScript");
    for (CodeEditor* editor : {propsPre, propsTests}) {
        const bool isPre = editor == propsPre;
        SCOPED_TRACE(isPre ? "properties pre-request" : "properties tests");
        QToolButton* button = buttonOf(editor);
        ASSERT_NE(button, nullptr);
        EXPECT_EQ(button->text(), "Insert example");
        EXPECT_EQ(menuTitles(button), isPre ? kPreTitles : kTestTitles);
        const QString title = isPre ? "Sign with HMAC" : "Check the response time";
        QAction* action = menuAction(button, title);
        ASSERT_NE(action, nullptr);
        action->trigger();
        EXPECT_EQ(editor->toPlainText(), exampleNamed(title).code);
    }
    // OK stores both scripts, in the session and on disk.
    dialog.accept();
    EXPECT_EQ(dialog.result(), QDialog::Accepted);
    const std::string storedPre = exampleNamed("Sign with HMAC").code.toStdString();
    const std::string storedTests = exampleNamed("Check the response time").code.toStdString();
    EXPECT_EQ(session->collection().root.preRequestScript, storedPre);
    EXPECT_EQ(session->collection().root.testScript, storedTests);
    const mr::storage::LoadResult loaded = mr::storage::loadCollection(pathOf(dir));
    ASSERT_TRUE(loaded.collection.has_value()) << loaded.error;
    EXPECT_EQ(loaded.collection->root.preRequestScript, storedPre);
    EXPECT_EQ(loaded.collection->root.testScript, storedTests);
}

TEST(ScriptExamples, NoButtonWithoutBoxLayout) {
    CodeEditor alone;
    EXPECT_EQ(mr::ui::detail::addInsertExampleButton(&alone, ScriptKind::Test), nullptr);
    QWidget page;
    auto* inPage = new CodeEditor(&page); // a parent without a layout
    EXPECT_EQ(mr::ui::detail::addInsertExampleButton(inPage, ScriptKind::Test), nullptr);
    EXPECT_EQ(page.findChild<QToolButton*>(), nullptr);
    QWidget grid;
    auto* layout = new QGridLayout(&grid);
    auto* inGrid = new CodeEditor;
    layout->addWidget(inGrid, 0, 0);
    EXPECT_EQ(mr::ui::detail::addInsertExampleButton(inGrid, ScriptKind::PreRequest), nullptr);
    EXPECT_EQ(grid.findChild<QToolButton*>(), nullptr);
}
