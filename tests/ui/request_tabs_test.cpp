#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QLineEdit>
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
    tabs.openItem("/c", {"a"}, makeItem("a"));
    ASSERT_EQ(tabs.count(), 2);
    QTabBar* bar = tabs.tabBar();
    QTest::mouseClick(bar, Qt::MiddleButton, {}, bar->tabRect(1).center());
    EXPECT_EQ(tabs.count(), 1);
}

TEST(RequestTabs, CtrlTabCycles) {
    RequestTabs tabs;
    tabs.show();
    tabs.openItem("/c", {"a"}, makeItem("a"));
    tabs.openItem("/c", {"b"}, makeItem("b"));
    tabs.setCurrentIndex(0);
    ASSERT_TRUE(QTest::qWaitForWindowActive(&tabs));
    QTest::keyClick(&tabs, Qt::Key_Tab, Qt::ControlModifier);
    EXPECT_EQ(tabs.currentIndex(), 1);
    QTest::keyClick(&tabs, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(tabs.currentIndex(), 0);
    QTest::keyClick(&tabs, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(tabs.currentIndex(), 2);
}

TEST(RequestTabs, ClosingLastTabOpensScratch) {
    RequestTabs tabs;
    QSignalSpy closing(&tabs, &RequestTabs::aboutToClose);
    emit tabs.tabCloseRequested(0);
    EXPECT_EQ(closing.count(), 1);
    ASSERT_EQ(tabs.count(), 1);
    EXPECT_EQ(tabs.tabText(0), "GET Untitled");
}

TEST(RequestTabs, ClosingTabMidRequestCancelsWithoutCrash) {
    TestServer server;
    server.server().Get("/slow", [&server](const httplib::Request&, httplib::Response& res) {
        server.sleepInterruptibly(std::chrono::seconds(2));
        res.set_content("late", "text/plain");
    });
    MainWindow window;
    window.show();
    FIND(tabs, RequestTabs, window, "requestTabs");
    RequestEditor* editor = tabs->currentEditor();
    FIND(url, QLineEdit, *editor, "urlEdit");
    FIND(send, QPushButton, *editor, "sendButton");
    url->setText(QString::fromStdString(server.url("/slow")));
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return editor->isBusy(); }, [] { return QString("not busy"); }));

    emit tabs->tabCloseRequested(0);
    QTest::qWait(300);
    ASSERT_EQ(tabs->count(), 1);
    EXPECT_NE(tabs->currentEditor(), editor);
    EXPECT_FALSE(tabs->currentEditor()->isBusy());
}

TEST(RequestTabs, ClosingWindowMidRequestDoesNotCrash) {
    TestServer server;
    server.server().Get("/slow", [&server](const httplib::Request&, httplib::Response& res) {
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
    QTest::qWait(100);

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
