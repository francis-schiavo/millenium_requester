#include "mr/ui/code_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/skin.h"

#include <QAction>
#include <QFontInfo>
#include <QImage>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QStyle>
#include <QTabBar>
#include <QTest>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <iostream>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <test_server.h>
#include <ui_helpers.h>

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

QStringList titlesOf(const RequestTabs& tabs) {
    QStringList titles;
    for (int i = 0; i < tabs.count(); ++i) {
        titles << tabs.tabText(i);
    }
    return titles;
}

/// A tabs widget holding exactly the collection tabs "GET a" .. for the given names.
void openNames(RequestTabs& tabs, const QStringList& names) {
    for (const QString& name : names) {
        const std::string n = name.toStdString();
        tabs.openItem("/c", {n}, makeItem(n));
    }
    tabs.closeTabs(RequestTabs::CloseScope::This, 0); // the initial scratch tab
}

void type(RequestEditor* editor) {
    auto* url = editor->findChild<QLineEdit*>("urlEdit");
    ASSERT_NE(url, nullptr);
    QTest::keyClicks(url, "x");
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

TEST(RequestTabs, ModifiedNoLongerChangesTitle) {
    RequestTabs tabs;
    RequestEditor* e = tabs.openItem("/c", {"p"}, makeItem("Create pet", "POST"));
    tabs.setModified(e, true);
    EXPECT_EQ(tabs.tabText(tabs.indexOf(e)), "POST Create pet");
    EXPECT_TRUE(tabs.isModified(e));
}

TEST(RequestTabs, UnsavedReasonMarksTitleAndTooltip) {
    RequestTabs tabs;
    RequestEditor* e = tabs.openItem("/c", {"p"}, makeItem("Create pet", "POST"));
    const int i = tabs.indexOf(e);
    tabs.setUnsavedReason(e, "the file was removed");
    EXPECT_EQ(tabs.unsavedReason(e), "the file was removed");
    EXPECT_EQ(tabs.tabText(i), QString(QChar(0x200B)) + "POST Create pet");
    EXPECT_EQ(tabs.tabToolTip(i), "Not saved: the file was removed");
    tabs.setUnsavedReason(e, {});
    EXPECT_EQ(tabs.tabText(i), "POST Create pet");
    EXPECT_TRUE(tabs.tabToolTip(i).isEmpty());
}

TEST(RequestTabs, TypedScratchIsUnsaved) {
    RequestTabs tabs;
    RequestEditor* e = tabs.openScratch();
    EXPECT_TRUE(tabs.unsavedReason(e).isEmpty());
    QTest::keyClicks(e->findChild<QLineEdit*>("urlEdit"), "x");
    EXPECT_EQ(tabs.unsavedReason(e), "typed in a new tab");
    EXPECT_EQ(tabs.tabToolTip(tabs.indexOf(e)), "Not saved: typed in a new tab");
}

TEST(RequestTabs, HistoryTabUntypedIsNotUnsaved) {
    RequestTabs tabs;
    core::HistoryEntry entry;
    entry.request.method = "GET";
    entry.request.url = "http://x/";
    RequestEditor* e = tabs.openFromHistory(entry);
    EXPECT_TRUE(tabs.unsavedReason(e).isEmpty());
    EXPECT_TRUE(tabs.tabToolTip(tabs.indexOf(e)).isEmpty());
}

TEST(RequestTabs, ItalicTitleIsDrawnAndSizedForIt) {
    // Under each built-in skin's style, as the app always runs one (the platform's own style may
    // draw tab labels without the bar's title painter).
    struct SkinReset {
        SkinReset(const SkinReset&) = delete;
        SkinReset& operator=(const SkinReset&) = delete;
        SkinReset() = default;
        ~SkinReset() { mr::ui::applySkin(*qApp, mr::ui::builtInSkins().front()); }
    } reset;
    for (const auto& skin : mr::ui::builtInSkins()) {
        mr::ui::applySkin(*qApp, skin);
        RequestTabs tabs;
        RequestEditor* a = tabs.openItem("/c", {"a"}, makeItem("Same title", "GET"));
        RequestEditor* b = tabs.openItem("/c", {"b"}, makeItem("Same title", "GET"));
        tabs.resize(800, 300);
        tabs.show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(&tabs));
        QTabBar* bar = tabs.tabBar();
        const QImage plain = bar->grab(bar->tabRect(tabs.indexOf(b))).toImage();
        tabs.setUnsavedReason(b, "x");
        const QImage italic = bar->grab(bar->tabRect(tabs.indexOf(b))).toImage();
        EXPECT_NE(plain, italic) << skin.id.toStdString();
        // Laid out from the size hints: the italic title gets at least the room of the plain one.
        EXPECT_GE(bar->tabRect(tabs.indexOf(b)).width(), bar->tabRect(tabs.indexOf(a)).width())
            << skin.id.toStdString();
    }
}

TEST(RequestTabs, DiagItalic) {
    struct SkinReset {
        SkinReset(const SkinReset&) = delete;
        SkinReset& operator=(const SkinReset&) = delete;
        SkinReset() = default;
        ~SkinReset() { mr::ui::applySkin(*qApp, mr::ui::builtInSkins().front()); }
    } reset;
    for (const auto& skin : mr::ui::builtInSkins()) {
        mr::ui::applySkin(*qApp, skin);
        RequestTabs tabs;
        tabs.openItem("/c", {"a"}, makeItem("Same title", "GET"));
        RequestEditor* b = tabs.openItem("/c", {"b"}, makeItem("Same title", "GET"));
        tabs.resize(800, 300);
        tabs.show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(&tabs));
        QTabBar* bar = tabs.tabBar();
        QFont f = bar->font();
        QFont fi = f;
        fi.setItalic(true);
        const QFontInfo info(f);
        const QFontInfo infoI(fi);
        const QRect r0 = bar->tabRect(tabs.indexOf(b));
        const QImage plain = bar->grab(r0).toImage();
        tabs.setUnsavedReason(b, "x");
        const QRect r1 = bar->tabRect(tabs.indexOf(b));
        const QImage italic = bar->grab(r1).toImage();
        QImage p1(200, 40, QImage::Format_ARGB32);
        p1.fill(Qt::white);
        QImage p2 = p1;
        {
            QPainter pa(&p1);
            pa.setFont(f);
            pa.drawText(5, 25, "GET Same title");
        }
        {
            QPainter pa(&p2);
            pa.setFont(fi);
            pa.drawText(5, 25, "GET Same title");
        }
        std::cout << "DIAG skin=" << skin.id.toStdString()
                  << " style=" << bar->style()->name().toStdString()
                  << " fam=" << info.family().toStdString()
                  << " styleName=" << info.styleName().toStdString()
                  << " ifam=" << infoI.family().toStdString() << " iitalic=" << infoI.italic()
                  << " istyleName=" << infoI.styleName().toStdString() << " r0=" << r0.width()
                  << "x" << r0.height() << " r1=" << r1.width() << "x" << r1.height()
                  << " img0=" << plain.width() << "x" << plain.height()
                  << " img1=" << italic.width() << "x" << italic.height()
                  << " same=" << (plain == italic)
                  << " text=" << tabs.tabText(tabs.indexOf(b)).size()
                  << " directItalicDiffers=" << (p1 != p2) << " dpr=" << bar->devicePixelRatioF()
                  << "\n";
        ADD_FAILURE() << "show diag";
    }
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

/// The modifier of the tab-cycling shortcut: Control everywhere; on macOS Qt::META, the physical
/// Control key (Qt's Control there is Command), as in `request_tabs.cpp`.
#ifdef Q_OS_MACOS
constexpr Qt::KeyboardModifier kCycleModifier = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier kCycleModifier = Qt::ControlModifier;
#endif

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
    QTest::keyClick(body, Qt::Key_Tab, kCycleModifier);
    EXPECT_EQ(tabs.currentIndex(), 1);
    EXPECT_EQ(body->toPlainText(), "");
    auto* body1 = tabs.currentEditor()->findChild<mr::ui::CodeEditor*>("bodyEditor");
    body1->setFocus();
    QTest::keyClick(body1, Qt::Key_Tab, kCycleModifier | Qt::ShiftModifier);
    EXPECT_EQ(tabs.currentIndex(), 0);
    body->setFocus();
    QTest::keyClick(body, Qt::Key_Tab, kCycleModifier | Qt::ShiftModifier);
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
    std::atomic<bool> started{false};
    std::atomic<long long> handlerMillis{-1};
    TestServer server;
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
    std::atomic<bool> received{false};
    TestServer server;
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
    std::mutex mutex;
    std::string lastPath;
    TestServer server;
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
    QAction* send = sendAction(window);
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

TEST(RequestTabs, MenuEntriesAndEnabledState) {
    RequestTabs tabs;
    tabs.show();
    openNames(tabs, {"A", "B", "C"});
    const auto check = [&](int index) {
        QMenu* menu = tabs.tabMenu(index);
        QStringList texts;
        for (QAction* action : menu->actions()) {
            texts << action->text();
        }
        EXPECT_EQ(texts, (QStringList{"Close", "Close Others", "Close to the Left",
                                      "Close to the Right", "Close All"}));
        return menu;
    };
    QMenu* first = check(0);
    EXPECT_FALSE(first->findChild<QAction*>("closeLeft")->isEnabled());
    EXPECT_TRUE(first->findChild<QAction*>("closeRight")->isEnabled());
    EXPECT_TRUE(first->findChild<QAction*>("closeOthers")->isEnabled());
    QMenu* last = check(2);
    EXPECT_FALSE(last->findChild<QAction*>("closeRight")->isEnabled());
    EXPECT_TRUE(last->findChild<QAction*>("closeLeft")->isEnabled());

    tabs.closeTabs(RequestTabs::CloseScope::Others, 0);
    ASSERT_EQ(tabs.count(), 1);
    QMenu* only = check(0);
    for (const char* name : {"closeOthers", "closeLeft", "closeRight"}) {
        EXPECT_FALSE(only->findChild<QAction*>(name)->isEnabled()) << name;
    }
    EXPECT_TRUE(only->findChild<QAction*>("closeTab")->isEnabled());
    EXPECT_TRUE(only->findChild<QAction*>("closeAll")->isEnabled());
}

TEST(RequestTabs, MenuActsOnItsTabAfterOthersClosed) {
    RequestTabs tabs;
    tabs.show();
    openNames(tabs, {"A", "B", "C"});
    std::unique_ptr<QMenu> menu(tabs.tabMenu(1));     // opened on "B"
    tabs.closeTabs(RequestTabs::CloseScope::This, 0); // "A" goes while the menu is open
    ASSERT_EQ(titlesOf(tabs), (QStringList{"GET B", "GET C"}));
    menu->findChild<QAction*>("closeOthers")->trigger();
    EXPECT_EQ(titlesOf(tabs), (QStringList{"GET B"}));

    // The menu's tab itself went away: its entries do nothing.
    tabs.openItem("/c", {"D"}, makeItem("D"));
    ASSERT_EQ(titlesOf(tabs), (QStringList{"GET B", "GET D"}));
    std::unique_ptr<QMenu> gone(tabs.tabMenu(1)); // on "D"
    tabs.closeTabs(RequestTabs::CloseScope::This, 1);
    gone->findChild<QAction*>("closeAll")->trigger();
    EXPECT_EQ(titlesOf(tabs), (QStringList{"GET B"}));
}

TEST(RequestTabs, CloseScopes) {
    using Scope = RequestTabs::CloseScope;
    const QStringList all{"GET A", "GET B", "GET C", "GET D", "GET E"};
    const auto fresh = [&](RequestTabs& tabs) { openNames(tabs, {"A", "B", "C", "D", "E"}); };
    {
        RequestTabs tabs;
        fresh(tabs);
        ASSERT_EQ(titlesOf(tabs), all);
        tabs.closeTabs(Scope::Others, 2);
        EXPECT_EQ(titlesOf(tabs), (QStringList{"GET C"}));
    }
    {
        RequestTabs tabs;
        fresh(tabs);
        tabs.closeTabs(Scope::Left, 2);
        EXPECT_EQ(titlesOf(tabs), (QStringList{"GET C", "GET D", "GET E"}));
    }
    {
        RequestTabs tabs;
        fresh(tabs);
        tabs.closeTabs(Scope::Right, 2);
        EXPECT_EQ(titlesOf(tabs), (QStringList{"GET A", "GET B", "GET C"}));
    }
    {
        RequestTabs tabs;
        fresh(tabs);
        tabs.closeTabs(Scope::All, 0);
        EXPECT_EQ(titlesOf(tabs), (QStringList{"GET Untitled"}));
    }
    {
        RequestTabs tabs;
        fresh(tabs);
        tabs.closeTabs(Scope::This, 1);
        EXPECT_EQ(titlesOf(tabs), (QStringList{"GET A", "GET C", "GET D", "GET E"}));
    }
}

TEST(RequestTabs, BulkCloseAsksOnlyForTypedScratch) {
    using Scope = RequestTabs::CloseScope;
    RequestTabs tabs;
    tabs.show();
    int asked = -1;
    int calls = 0;
    bool answer = false;
    tabs.setCloseConfirmForTesting([&](int n) {
        asked = n;
        ++calls;
        return answer;
    });
    RequestEditor* scratch = qobject_cast<RequestEditor*>(tabs.widget(0));
    type(scratch);
    tabs.openItem("/c", {"a"}, makeItem("a"));
    EXPECT_TRUE(tabs.isTypedScratch(scratch));

    tabs.closeTabs(Scope::All, 0);
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(tabs.count(), 2) << "Cancel closes nothing";

    answer = true;
    tabs.closeTabs(Scope::All, 0);
    EXPECT_EQ(calls, 2);
    EXPECT_EQ(tabs.count(), 1);
    EXPECT_EQ(tabs.tabText(0), "GET Untitled");

    // An untouched scratch tab and a History tab are never asked about.
    calls = 0;
    core::HistoryEntry entry;
    entry.request.method = "GET";
    entry.request.url = "http://x/";
    RequestEditor* history = tabs.openFromHistory(entry);
    EXPECT_FALSE(tabs.isTypedScratch(history));
    tabs.closeTabs(Scope::All, 0);
    EXPECT_EQ(calls, 0);
    EXPECT_EQ(tabs.count(), 1);

    // Closing just the typed tab is never asked about.
    type(tabs.currentEditor());
    EXPECT_TRUE(tabs.isTypedScratch(tabs.currentEditor()));
    tabs.closeTabs(Scope::This, 0);
    EXPECT_EQ(calls, 0);
    EXPECT_EQ(tabs.count(), 1);
}

TEST(RequestTabs, QuestionText) {
    RequestTabs tabs;
    tabs.show();
    type(qobject_cast<RequestEditor*>(tabs.widget(0)));
    tabs.openScratch();
    type(tabs.currentEditor());
    QString title;
    QString text;
    QStringList buttons;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box == nullptr) {
            return;
        }
        poll.stop();
        title = box->windowTitle();
        text = box->text();
        for (QAbstractButton* button : box->buttons()) {
            buttons << button->text();
        }
        box->reject();
    });
    poll.start(10);
    tabs.closeTabs(RequestTabs::CloseScope::All, 0);
#ifndef Q_OS_MACOS
    EXPECT_EQ(title, "Close tabs"); // macOS message boxes have no title; Qt drops it there
#endif
    EXPECT_EQ(text, "Close 2 Untitled tabs you typed in? They are not saved.");
    EXPECT_TRUE(buttons.contains("Close anyway"));
    EXPECT_TRUE(buttons.contains("Cancel"));
    EXPECT_EQ(tabs.count(), 2);
}

TEST(RequestTabs, BulkCloseCancelsRunningSend) {
    std::atomic<bool> received{false};
    TestServer server;
    server.server().Get("/slow", [&](const httplib::Request&, httplib::Response& res) {
        received = true;
        server.sleepInterruptibly(std::chrono::seconds(5));
        res.set_content("late", "text/plain");
    });
    RequestTabs tabs;
    tabs.show();
    tabs.openScratch();
    QPointer<RequestEditor> editor = tabs.currentEditor();
    FIND(url, QLineEdit, *editor, "urlEdit");
    FIND(send, QPushButton, *editor, "sendButton");
    url->setText(QString::fromStdString(server.url("/slow")));
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return editor->isBusy() && received.load(); },
                        [] { return QString("not busy"); }));
    tabs.setCloseConfirmForTesting([](int) { return true; });
    tabs.closeTabs(RequestTabs::CloseScope::All, 0);
    ASSERT_TRUE(waitFor([&] { return editor.isNull(); }, [] { return QString("editor alive"); }));
    ASSERT_EQ(tabs.count(), 1);
    EXPECT_EQ(tabs.tabText(0), "GET Untitled");
    EXPECT_FALSE(tabs.currentEditor()->isBusy());
}
