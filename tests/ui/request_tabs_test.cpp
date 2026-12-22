#include "mr/ui/code_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabBar>
#include <QTest>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <mutex>
#include <qt_wait.h>
#include <test_server.h>

namespace {

namespace core = mr::core;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;

mr::core::RequestItem makeItem(const std::string& name, const std::string& method = "GET",
                               const std::string& url = "") {
    mr::core::RequestItem item;
    item.slug = name;
    item.name = name;
    item.request.method = method;
    item.request.url = url;
    return item;
}

QAction* findSendAction(MainWindow& window) {
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->shortcut() == QKeySequence("Ctrl+Return")) {
            return action;
        }
    }
    return nullptr;
}

} // namespace

TEST(RequestTabs, StartsWithOneUntitledTab) {
    MainWindow window;
    FIND(tabs, RequestTabs, window, "requestTabs");
    EXPECT_EQ(tabs->count(), 1);
    EXPECT_EQ(tabs->tabText(0), "GET Untitled");
}

TEST(RequestTabs, OpenItemFocusesExistingTab) {
    RequestTabs tabs;
    RequestEditor* first = tabs.openItem("/c", {"a"}, makeItem("a"));
    tabs.openItem("/c", {"b"}, makeItem("b"));
    EXPECT_EQ(tabs.count(), 3);
    EXPECT_NE(tabs.currentEditor(), first);
    RequestEditor* again = tabs.openItem("/c", {"a"}, makeItem("a"));
    EXPECT_EQ(again, first);
    EXPECT_EQ(tabs.count(), 3);
    EXPECT_EQ(tabs.currentEditor(), first);
    EXPECT_EQ(tabs.editorFor("/c", {"b"}), tabs.widget(2));
    EXPECT_EQ(tabs.editorFor("/other", {"a"}), nullptr);
}

TEST(RequestTabs, ModifiedMarkerAndTitle) {
    RequestTabs tabs;
    RequestEditor* e = tabs.openItem("/c", {"p"}, makeItem("Create pet", "POST"));
    const int index = tabs.indexOf(e);
    EXPECT_EQ(tabs.tabText(index), "POST Create pet");
    tabs.setModified(e, true);
    EXPECT_EQ(tabs.tabText(index), "• POST Create pet");
    tabs.setModified(e, false);
    EXPECT_EQ(tabs.tabText(index), "POST Create pet");
}

TEST(RequestTabs, MiddleClickCloses) {
    RequestTabs tabs;
    tabs.show();
    RequestEditor* a = tabs.openItem("/c", {"a"}, makeItem("a"));
    RequestEditor* scratch = qobject_cast<RequestEditor*>(tabs.widget(0));
    ASSERT_EQ(tabs.count(), 2);
    QTabBar* bar = tabs.tabBar();
    QTest::mouseClick(bar, Qt::MiddleButton, {}, bar->tabRect(1).center());
    ASSERT_EQ(tabs.count(), 1);
    EXPECT_EQ(tabs.widget(0), scratch);
    EXPECT_EQ(tabs.editorFor("/c", {"a"}), nullptr);
    (void)a;
}

TEST(RequestTabs, CtrlTabCycles) {
    RequestTabs tabs;
    tabs.show();
    tabs.openItem("/c", {"a"}, makeItem("a"));
    tabs.openItem("/c", {"b"}, makeItem("b"));
    tabs.setCurrentIndex(0);
    ASSERT_TRUE(QTest::qWaitForWindowActive(&tabs));
    // Focus inside the editor: only the shortcuts (not QTabWidget's own key handling) can react.
    auto* body = tabs.currentEditor()->findChild<mr::ui::CodeEditor*>("bodyEditor");
    ASSERT_NE(body, nullptr);
    body->setFocus();
    QTest::keyClick(body, Qt::Key_Tab, Qt::ControlModifier);
    EXPECT_EQ(tabs.currentIndex(), 1);
    EXPECT_EQ(body->toPlainText(), "");
    auto* body1 = tabs.currentEditor()->findChild<mr::ui::CodeEditor*>("bodyEditor");
    body1->setFocus();
    QTest::keyClick(body1, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(tabs.currentIndex(), 0);
    body->setFocus();
    QTest::keyClick(body, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(tabs.currentIndex(), 2);
    EXPECT_EQ(body->toPlainText(), "");
}

TEST(RequestTabs, ClosingLastTabOpensScratch) {
    RequestTabs tabs;
    QSignalSpy closing(&tabs, &RequestTabs::aboutToClose);
    emit tabs.tabCloseRequested(0);
    EXPECT_EQ(closing.count(), 1);
    ASSERT_EQ(tabs.count(), 1);
    EXPECT_EQ(tabs.tabText(0), "GET Untitled");
}

TEST(RequestTabs, DeletingLastEditorDirectlyOpensScratch) {
    RequestTabs tabs;
    delete tabs.currentEditor();
    ASSERT_EQ(tabs.count(), 1);
    ASSERT_NE(tabs.currentEditor(), nullptr);
    EXPECT_EQ(tabs.tabText(0), "GET Untitled");
}

TEST(RequestTabs, ClosingTabMidRequestCancelsWithoutCrash) {
    TestServer server;
    std::atomic<bool> started{false};
    std::atomic<long long> handlerMillis{-1};
    // Streams a byte every 20 ms until the client goes away (a write fails), at most 2 s.
    server.server().Get("/slow", [&](const httplib::Request&, httplib::Response& res) {
        const auto begin = std::chrono::steady_clock::now();
        res.set_chunked_content_provider(
            "text/plain",
            [&, begin](size_t, httplib::DataSink& sink) {
                started = true;
                const auto elapsed = std::chrono::steady_clock::now() - begin;
                if (elapsed > std::chrono::seconds(2) || !sink.write("x", 1)) {
                    sink.done();
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                return true;
            },
            [&, begin](bool) {
                // Called once the transfer ended: normally, or because the client went away.
                handlerMillis = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - begin)
                                    .count();
            });
    });
    MainWindow window;
    window.show();
    FIND(tabs, RequestTabs, window, "requestTabs");
    QPointer<RequestEditor> editor = tabs->currentEditor();
    FIND(url, QLineEdit, *editor, "urlEdit");
    FIND(send, QPushButton, *editor, "sendButton");
    url->setText(QString::fromStdString(server.url("/slow")));
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return editor->isBusy() && started.load(); },
                        [] { return QString("not busy"); }));

    QStringList messages;
    QObject::connect(editor, &RequestEditor::statusMessage, editor,
                     [&](const QString& m) { messages << m; });
    emit tabs->tabCloseRequested(0);
    // No events have run yet: the editor is still alive (deleteLater) but cancel was requested.
    ASSERT_FALSE(editor.isNull());
    EXPECT_TRUE(messages.contains("Cancelling…")) << messages.join("|").toStdString();
    ASSERT_TRUE(waitFor([&] { return editor.isNull(); }, [] { return QString("editor alive"); }));
    ASSERT_TRUE(waitFor([&] { return handlerMillis.load() >= 0; },
                        [] { return QString("handler still running"); }));
    EXPECT_LT(handlerMillis.load(), 1000);
    ASSERT_EQ(tabs->count(), 1);
    EXPECT_FALSE(tabs->currentEditor()->isBusy());
}

TEST(RequestTabs, ClosingWindowMidRequestDoesNotCrash) {
    TestServer server;
    std::atomic<bool> received{false};
    server.server().Get("/slow", [&](const httplib::Request&, httplib::Response& res) {
        received = true;
        server.sleepInterruptibly(std::chrono::seconds(5));
        res.set_content("late", "text/plain");
    });
    auto* window = new MainWindow;
    window->show();
    auto* editor = window->findChild<RequestEditor*>();
    ASSERT_NE(editor, nullptr);
    auto* url = editor->findChild<QLineEdit*>("urlEdit");
    auto* send = editor->findChild<QPushButton*>("sendButton");
    ASSERT_NE(url, nullptr);
    ASSERT_NE(send, nullptr);
    url->setText(QString::fromStdString(server.url("/slow")));
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return editor->isBusy(); }, [] { return QString("not busy"); }));
    ASSERT_TRUE(waitFor([&] { return received.load(); }, [] { return QString("no request"); }));

    const auto start = std::chrono::steady_clock::now();
    delete window;
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_LT(elapsed, std::chrono::seconds(2));
}

TEST(RequestTabs, ToolbarSendActsOnCurrentTab) {
    TestServer server;
    std::mutex mutex;
    std::string lastPath;
    auto handler = [&](const httplib::Request& req, httplib::Response& res) {
        {
            std::scoped_lock lock(mutex);
            lastPath = req.path;
        }
        res.set_content("x", "text/plain");
    };
    server.server().Get("/one", handler);
    server.server().Get("/two", handler);
    MainWindow window;
    window.show();
    FIND(tabs, RequestTabs, window, "requestTabs");
    RequestEditor* first = tabs->currentEditor();
    RequestEditor* second = tabs->openScratch();
    first->setItem(makeItem("one", "GET", server.url("/one")));
    second->setItem(makeItem("two", "GET", server.url("/two")));
    ASSERT_EQ(tabs->currentEditor(), second);
    QAction* send = findSendAction(window);
    ASSERT_NE(send, nullptr);

    send->trigger();
    ASSERT_TRUE(waitFor(
        [&] {
            std::scoped_lock lock(mutex);
            return lastPath == "/two";
        },
        [&] {
            std::scoped_lock lock(mutex);
            return QString::fromStdString(lastPath);
        }));
    ASSERT_TRUE(waitFor([&] { return !second->isBusy(); }, [] { return QString("busy"); }));

    tabs->setCurrentIndex(0);
    send->trigger();
    ASSERT_TRUE(waitFor(
        [&] {
            std::scoped_lock lock(mutex);
            return lastPath == "/one";
        },
        [&] {
            std::scoped_lock lock(mutex);
            return QString::fromStdString(lastPath);
        }));
}

TEST(RequestTabs, EditedFiresOnUserEditOnly) {
    RequestEditor editor;
    editor.show();
    QSignalSpy edited(&editor, &RequestEditor::edited);
    editor.setItem(makeItem("a", "POST", "http://x/"));
    EXPECT_EQ(edited.count(), 0);
    EXPECT_EQ(editor.item().request.method, "POST");
    EXPECT_EQ(editor.item().name, "a");
    auto* url = editor.findChild<QLineEdit*>("urlEdit");
    ASSERT_NE(url, nullptr);
    QTest::keyClicks(url, "x");
    EXPECT_GE(edited.count(), 1);
    EXPECT_EQ(editor.item().request.url, "http://x/x");
}

TEST(RequestTabs, SetItemWithJsonBodyNeverEmitsEdited) {
    RequestEditor editor;
    editor.show();
    QSignalSpy edited(&editor, &RequestEditor::edited);
    core::RequestItem item = makeItem("j", "POST", "http://x/");
    item.request.body.kind = core::BodyKind::Json;
    item.request.body.text = "{\n  \"a\": 1\n}";
    editor.setItem(item);
    QTest::qWait(300); // let the highlighter settle; nothing may be emitted meanwhile
    EXPECT_EQ(edited.count(), 0);
    auto* body = editor.findChild<mr::ui::CodeEditor*>("bodyEditor");
    ASSERT_NE(body, nullptr);
    QTest::keyClicks(body, "x");
    EXPECT_EQ(edited.count(), 1);
}

TEST(RequestTabs, ItemRoundTripsThroughEditor) {
    core::RequestItem item = makeItem("Create pet", "POST", "http://x/{{id}}?q=1");
    item.request.headers = {{"Accept", "application/json", true}, {"X-Off", "1", false}};
    item.request.body.kind = core::BodyKind::Json;
    item.request.body.text = "{\"a\":1}";
    item.request.body.contentType = "application/vnd.api+json";
    item.preRequestScript = "pre();";
    item.testScript = "test();";
    RequestEditor editor;
    editor.setItem(item);
    EXPECT_EQ(editor.item(), item);
}
