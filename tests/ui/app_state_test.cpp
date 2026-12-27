#include "collection_wiring.h"
#include "mr/ui/app_state.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::AppState;
using mr::ui::CollectionSession;
using mr::ui::MainWindow;
using mr::ui::OpenTab;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::SavedState;

/// A temp folder with an INI settings file, a collection "Petstore" and window helpers.
class AppStateTest : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        iniPath = tmp.path() + "/settings.ini";
        dir = tmp.path() + "/petstore";
    }

    /// A fresh window on its own QSettings over the same INI file.
    std::unique_ptr<MainWindow> makeWindow() {
        settings = std::make_unique<QSettings>(iniPath, QSettings::IniFormat);
        auto window = std::make_unique<MainWindow>(settings.get());
        window->show();
        return window;
    }

    /// Creates the collection with requests "One" and "Two" (flushed to disk).
    void seedCollection(MainWindow& window) {
        CollectionSession* session = window.createCollection(dir, "Petstore");
        ASSERT_NE(session, nullptr);
        ASSERT_TRUE(session->addRequest({}, "One").has_value());
        ASSERT_TRUE(session->addRequest({}, "Two").has_value());
        ASSERT_TRUE(session->flush());
    }

    static RequestTabs* tabsOf(MainWindow& window) {
        return window.findChild<RequestTabs*>("requestTabs");
    }

    static QStringList titles(const RequestTabs* tabs) {
        QStringList texts;
        for (int i = 0; i < tabs->count(); ++i) {
            texts << tabs->tabText(i);
        }
        return texts;
    }

    QTemporaryDir tmp;
    QString iniPath;
    QString dir;
    std::unique_ptr<QSettings> settings;
};

} // namespace

TEST_F(AppStateTest, SaveLoadRoundTrip) {
    QSettings ini(iniPath, QSettings::IniFormat);
    AppState state(ini);
    SavedState saved;
    saved.collections = {"/a/b", "/c|d"};
    saved.tabs = {{"/a/b", "pets/list-pets"}, {"/c|d", "x"}};
    saved.activeTab = 1;
    state.save(saved);

    QSettings again(iniPath, QSettings::IniFormat);
    const SavedState loaded = AppState(again).load();
    EXPECT_EQ(loaded.collections, saved.collections);
    EXPECT_EQ(loaded.tabs, saved.tabs);
    EXPECT_EQ(loaded.activeTab, 1);
}

TEST_F(AppStateTest, RestoresCollectionsAndTabs) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        RequestTabs* tabs = tabsOf(*window);
        CollectionSession* session = window->openCollection(dir);
        const auto* one = core::findRequest(session->collection(), {"one"});
        const auto* two = core::findRequest(session->collection(), {"two"});
        ASSERT_NE(one, nullptr);
        ASSERT_NE(two, nullptr);
        tabs->openItem(QDir::cleanPath(QFileInfo(dir).absoluteFilePath()), {"one"}, *one);
        tabs->openItem(QDir::cleanPath(QFileInfo(dir).absoluteFilePath()), {"two"}, *two);
        EXPECT_TRUE(window->close());
    }
    auto window = makeWindow();
    RequestTabs* tabs = tabsOf(*window);
    FIND(treeRoot, mr::ui::CollectionTree, *window, "collectionTree");
    ASSERT_EQ(treeRoot->topLevelItemCount(), 1);
    EXPECT_EQ(treeRoot->topLevelItem(0)->text(0), "Petstore");
    ASSERT_EQ(tabs->count(), 2);
    EXPECT_EQ(titles(tabs), (QStringList{"GET One", "GET Two"}));
    EXPECT_EQ(tabs->currentIndex(), 1);
    EXPECT_FALSE(tabs->isModified(tabs->currentEditor()));
    EXPECT_FALSE(tabs->isModified(qobject_cast<RequestEditor*>(tabs->widget(0))));
}

TEST_F(AppStateTest, SkipsMissingCollection) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        EXPECT_TRUE(window->close());
    }
    ASSERT_TRUE(QDir(dir).removeRecursively());
    auto window = makeWindow();
    FIND(message, QLabel, *window, "statusMessage");
    EXPECT_TRUE(message->text().startsWith("Could not reopen")) << message->text().toStdString();
    FIND(treeRoot, mr::ui::CollectionTree, *window, "collectionTree");
    EXPECT_EQ(treeRoot->topLevelItemCount(), 0);
    EXPECT_EQ(tabsOf(*window)->count(), 1); // the usual scratch tab
}

TEST_F(AppStateTest, MissingCollectionStaysRemembered) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        EXPECT_TRUE(window->close());
    }
    ASSERT_TRUE(QDir().rename(dir, dir + "-away"));
    {
        auto window = makeWindow();
        FIND(message, QLabel, *window, "statusMessage");
        EXPECT_TRUE(message->text().startsWith("Could not reopen"))
            << message->text().toStdString();
        QSettings check(iniPath, QSettings::IniFormat);
        EXPECT_EQ(AppState(check).load().collections.size(), 1); // not rewritten after the skip
        EXPECT_TRUE(window->close());
    }
    QSettings check(iniPath, QSettings::IniFormat);
    const SavedState afterQuit = AppState(check).load();
    ASSERT_EQ(afterQuit.collections.size(), 1); // nor on quit
    // The drive is back: the next start opens it.
    ASSERT_TRUE(QDir().rename(dir + "-away", dir));
    auto window = makeWindow();
    FIND(treeRoot, mr::ui::CollectionTree, *window, "collectionTree");
    ASSERT_EQ(treeRoot->topLevelItemCount(), 1);
    EXPECT_EQ(treeRoot->topLevelItem(0)->text(0), "Petstore");
    QSettings again(iniPath, QSettings::IniFormat);
    EXPECT_EQ(AppState(again).load().collections.size(), 1);
}

TEST_F(AppStateTest, SkipsMissingRequestTab) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        RequestTabs* tabs = tabsOf(*window);
        CollectionSession* session = window->openCollection(dir);
        const QString key = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
        tabs->openItem(key, {"one"}, *core::findRequest(session->collection(), {"one"}));
        tabs->openItem(key, {"two"}, *core::findRequest(session->collection(), {"two"}));
        EXPECT_TRUE(window->close());
    }
    ASSERT_TRUE(QFile::remove(dir + "/one.request.yaml"));
    auto window = makeWindow();
    RequestTabs* tabs = tabsOf(*window);
    EXPECT_EQ(titles(tabs), (QStringList{"GET Two"}));
    EXPECT_EQ(tabs->currentIndex(), 0); // the saved active tab (Two) shifted to index 0
}

TEST_F(AppStateTest, ScratchTabsAreNotRestored) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        RequestTabs* tabs = tabsOf(*window);
        CollectionSession* session = window->openCollection(dir);
        const QString key = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
        tabs->openItem(key, {"one"}, *core::findRequest(session->collection(), {"one"}));
        tabs->openScratch(); // active at close
        EXPECT_TRUE(window->close());
    }
    QSettings check(iniPath, QSettings::IniFormat);
    const SavedState saved = AppState(check).load();
    EXPECT_EQ(saved.tabs.size(), 1);
    EXPECT_EQ(saved.activeTab, -1);
    auto window = makeWindow();
    EXPECT_EQ(titles(tabsOf(*window)), (QStringList{"GET One"}));
}

TEST_F(AppStateTest, OpenCollectionsAreRememberedWithoutClosing) {
    auto window = makeWindow();
    seedCollection(*window);
    QSettings check(iniPath, QSettings::IniFormat);
    EXPECT_EQ(AppState(check).load().collections.size(), 1); // saved at open, before any close
}

TEST_F(AppStateTest, RestoresActiveTabThatIsNotTheLastOpened) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        RequestTabs* tabs = tabsOf(*window);
        CollectionSession* session = window->openCollection(dir);
        const QString key = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
        RequestEditor* one =
            tabs->openItem(key, {"one"}, *core::findRequest(session->collection(), {"one"}));
        tabs->openItem(key, {"two"}, *core::findRequest(session->collection(), {"two"}));
        tabs->setCurrentWidget(one);
        EXPECT_TRUE(window->close());
    }
    auto window = makeWindow();
    RequestTabs* tabs = tabsOf(*window);
    ASSERT_EQ(tabs->count(), 2);
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), "GET One");
}

TEST_F(AppStateTest, DuplicateSavedCollectionOpensOnce) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        EXPECT_TRUE(window->close());
    }
    {
        QSettings s(iniPath, QSettings::IniFormat);
        AppState(s).saveCollections({dir, dir + "/../petstore", tmp.path() + "/gone"});
    }
    auto window = makeWindow();
    FIND(treeRoot, mr::ui::CollectionTree, *window, "collectionTree");
    EXPECT_EQ(treeRoot->topLevelItemCount(), 1);
    // Restoring does not rewrite the saved list; the next explicit save lists the collection
    // once and keeps the missing one.
    {
        QSettings check(iniPath, QSettings::IniFormat);
        EXPECT_EQ(AppState(check).load().collections.size(), 3);
    }
    EXPECT_TRUE(window->close());
    QSettings after(iniPath, QSettings::IniFormat);
    const QStringList saved = AppState(after).load().collections;
    ASSERT_EQ(saved.size(), 2);
    EXPECT_EQ(saved.at(1), tmp.path() + "/gone");
}

TEST_F(AppStateTest, BarsInDirectoryAndPathRoundTrip) {
    QSettings ini(iniPath, QSettings::IniFormat);
    SavedState saved;
    saved.collections = {"/c|d"};
    saved.tabs = {{"/c|d", "a|b/x|y"}, {"/e", "plain"}};
    saved.activeTab = 0;
    AppState(ini).save(saved);
    QSettings again(iniPath, QSettings::IniFormat);
    const SavedState loaded = AppState(again).load();
    EXPECT_EQ(loaded.tabs, saved.tabs);
    EXPECT_EQ(loaded.activeTab, 0);
}

TEST_F(AppStateTest, ReadsTheOldTabFormatOnce) {
    {
        QSettings ini(iniPath, QSettings::IniFormat);
        ini.setValue("collections/open", QStringList{"/a/b"});
        ini.setValue("tabs/open", QStringList{"/a/b|pets/list-pets", "/a/b|x"});
        ini.setValue("tabs/active", 1);
    }
    QSettings ini(iniPath, QSettings::IniFormat);
    AppState state(ini);
    SavedState loaded = state.load();
    EXPECT_EQ(loaded.tabs, (QList<OpenTab>{{"/a/b", "pets/list-pets"}, {"/a/b", "x"}}));
    EXPECT_EQ(loaded.activeTab, 1);
    loaded.tabs.pop_back();
    loaded.activeTab = 0;
    state.save(loaded);
    QSettings again(iniPath, QSettings::IniFormat);
    EXPECT_FALSE(again.contains("tabs/open"));
    EXPECT_EQ(AppState(again).load().tabs, (QList<OpenTab>{{"/a/b", "pets/list-pets"}}));
}

namespace {

/// The "Recent Collections" submenu and its entries' texts (separators skipped).
QMenu* recentMenu(MainWindow& window) { return window.findChild<QMenu*>("recentCollectionsMenu"); }

QAction* actionNamed(QMenu* menu, const QString& name) {
    for (QAction* action : menu->actions()) {
        if (action->objectName() == name) {
            return action;
        }
    }
    return nullptr;
}

/// The collection entries: those that are not the two fixed commands.
QList<QAction*> recentEntries(QMenu* menu) {
    QList<QAction*> entries;
    for (QAction* action : menu->actions()) {
        if (!action->isSeparator() && action->objectName() != "clearRecentAction" &&
            action->objectName() != "forgetMissingAction") {
            entries << action;
        }
    }
    return entries;
}

} // namespace

TEST_F(AppStateTest, RecentListOrderAndCap) {
    // The settings list: newest first, deduplicated by canonical folder, at most 10.
    {
        QSettings ini(iniPath, QSettings::IniFormat);
        AppState state(ini);
        QStringList made;
        for (int i = 0; i < 12; ++i) {
            const QString d = tmp.path() + "/c" + QString::number(i);
            ASSERT_TRUE(QDir().mkpath(d));
            made << d;
            state.addRecentCollection(d);
        }
        QStringList expected;
        for (int i = 11; i >= 2; --i) {
            expected << QDir::cleanPath(QFileInfo(made[i]).absoluteFilePath());
        }
        EXPECT_EQ(state.recentCollections(), expected);
        // The read side cuts a longer stored list (an older or hand-edited file) to 10.
        QStringList longList;
        for (int i = 0; i < 14; ++i) {
            longList << tmp.path() + "/stored" + QString::number(i);
        }
        ini.setValue("recent/collections", longList);
        EXPECT_EQ(state.recentCollections(), longList.mid(0, AppState::kMaxRecentCollections));
        ini.setValue("recent/collections", expected);
        // Reopening an older one, spelled differently, moves it to the front once.
        state.addRecentCollection(tmp.path() + "/c5/../c5/");
        ASSERT_EQ(state.recentCollections().size(), 10);
        const QString c5 = QDir::cleanPath(QFileInfo(made[5]).absoluteFilePath());
        EXPECT_EQ(state.recentCollections().first(), c5);
        EXPECT_EQ(state.recentCollections().count(c5), 1);
        state.clearRecentCollections();
        EXPECT_TRUE(state.recentCollections().isEmpty());
    }

    // The window: opening collections fills the menu, newest first.
    auto window = makeWindow();
    QMenu* menu = recentMenu(*window);
    ASSERT_NE(menu, nullptr);
    EXPECT_EQ(menu->title(), "Recent &Collections");
    EXPECT_TRUE(recentEntries(menu).isEmpty());
    const QString a = tmp.path() + "/a";
    const QString b = tmp.path() + "/b";
    ASSERT_NE(window->createCollection(a, "A"), nullptr);
    ASSERT_NE(window->createCollection(b, "B"), nullptr);
    ASSERT_NE(window->openCollection(a), nullptr); // already open: moves to the front
    const QList<QAction*> entries = recentEntries(menu);
    ASSERT_EQ(entries.size(), 2);
    EXPECT_EQ(entries[0]->text(), QDir::cleanPath(QFileInfo(a).absoluteFilePath()));
    EXPECT_EQ(entries[1]->text(), QDir::cleanPath(QFileInfo(b).absoluteFilePath()));
    EXPECT_TRUE(entries[0]->isEnabled());
    QAction* clear = actionNamed(menu, "clearRecentAction");
    ASSERT_NE(clear, nullptr);
    EXPECT_EQ(clear->text(), "Clear Recent List");
    EXPECT_EQ(menu->actions().last(), clear);
    clear->trigger();
    EXPECT_TRUE(recentEntries(menu).isEmpty());
    QSettings check(iniPath, QSettings::IniFormat);
    EXPECT_TRUE(AppState(check).recentCollections().isEmpty());
}

#ifndef Q_OS_WIN
TEST_F(AppStateTest, RecentListShowsThePathTheUserOpened) {
    const QString real = tmp.path() + "/real";
    const QString link = tmp.path() + "/link";
    ASSERT_TRUE(QDir().mkpath(real));
    ASSERT_TRUE(QFile::link(real, link));
    QSettings ini(iniPath, QSettings::IniFormat);
    AppState state(ini);
    state.addRecentCollection(link + "/./");
    EXPECT_EQ(state.recentCollections(), QStringList{link});
    // The same folder by its real path is the same entry: it moves, and shows the new spelling.
    state.addRecentCollection(real);
    EXPECT_EQ(state.recentCollections(), QStringList{real});
    state.forgetRecentCollections({link});
    EXPECT_TRUE(state.recentCollections().isEmpty());
}

TEST_F(AppStateTest, MissingFolderUnderASymlinkedParentIsOneEntry) {
    // A folder that is gone is still the same folder whichever way its parent was spelled.
    const QString real = tmp.path() + "/real";
    const QString link = tmp.path() + "/link";
    ASSERT_TRUE(QDir().mkpath(real));
    ASSERT_TRUE(QFile::link(real, link));
    QSettings ini(iniPath, QSettings::IniFormat);
    AppState state(ini);
    state.addRecentCollection(link + "/gone");
    state.addRecentCollection(real + "/gone");
    EXPECT_EQ(state.recentCollections(), QStringList{real + "/gone"});
    state.forgetRecentCollections({link + "/gone"});
    EXPECT_TRUE(state.recentCollections().isEmpty());
}

TEST_F(AppStateTest, MissingCollectionUnderASymlinkedParentIsListedOnce) {
    // macOS: the temp folder is under /var, a link to /private/var. The open list keeps the
    // canonical path and the recent list the typed one; once the folder is gone both must still
    // be one entry, and forgetting it forgets both.
    const QString real = tmp.path() + "/real";
    const QString link = tmp.path() + "/link";
    ASSERT_TRUE(QDir().mkpath(real));
    ASSERT_TRUE(QFile::link(real, link));
    dir = link + "/petstore";
    {
        auto window = makeWindow();
        seedCollection(*window);
        EXPECT_TRUE(window->close());
    }
    ASSERT_TRUE(QDir(real + "/petstore").removeRecursively());
    auto window = makeWindow();
    QMenu* menu = recentMenu(*window);
    ASSERT_NE(menu, nullptr);
    const QList<QAction*> entries = recentEntries(menu);
    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0]->text(), link + "/petstore (not found)");
    QAction* forget = actionNamed(menu, "forgetMissingAction");
    ASSERT_NE(forget, nullptr);
    forget->trigger();
    EXPECT_TRUE(recentEntries(menu).isEmpty());
    QSettings check(iniPath, QSettings::IniFormat);
    EXPECT_TRUE(AppState(check).load().collections.isEmpty());
    EXPECT_TRUE(AppState(check).recentCollections().isEmpty());
    EXPECT_TRUE(window->close());
}
#endif

TEST_F(AppStateTest, MissingCollectionCanBeForgotten) {
    {
        auto window = makeWindow();
        seedCollection(*window);
        EXPECT_TRUE(window->close());
    }
    ASSERT_TRUE(QDir(dir).removeRecursively());
    {
        auto window = makeWindow();
        QMenu* menu = recentMenu(*window);
        ASSERT_NE(menu, nullptr);
        const QList<QAction*> entries = recentEntries(menu);
        ASSERT_EQ(entries.size(), 1);
        EXPECT_TRUE(entries[0]->text().endsWith("petstore (not found)"))
            << entries[0]->text().toStdString();
        EXPECT_FALSE(entries[0]->isEnabled());
        QAction* forget = actionNamed(menu, "forgetMissingAction");
        ASSERT_NE(forget, nullptr);
        EXPECT_EQ(forget->text(), "Forget Missing Collections");
        EXPECT_TRUE(forget->isEnabled());
        forget->trigger();
        EXPECT_TRUE(recentEntries(menu).isEmpty());
        EXPECT_FALSE(forget->isEnabled());
        QSettings check(iniPath, QSettings::IniFormat);
        EXPECT_TRUE(AppState(check).load().collections.isEmpty());
        EXPECT_TRUE(AppState(check).recentCollections().isEmpty());
        EXPECT_TRUE(window->close());
    }
    // Forgotten for good: the next start does not try to reopen it.
    auto window = makeWindow();
    FIND(message, QLabel, *window, "statusMessage");
    EXPECT_EQ(message->text(), "Ready");
    EXPECT_TRUE(recentEntries(recentMenu(*window)).isEmpty());
}

/// On Windows a collection on an unreachable share keeps its `//server/share/...` key: the walk
/// up stops at the share root (it never reaches `/`, which Qt resolves against the current drive)
/// and looks at nothing above it, as each look at a dead share can wait for the network.
TEST(AppState, UncKeyStopsAtTheShare) {
#ifdef _WIN32
    const QString dir = "//mr-unreachable.invalid/share/x";
    const int before = mr::ui::CollectionWiring::keyStatsForTest();
    EXPECT_EQ(mr::ui::CollectionWiring::key(dir).toStdString(), dir.toStdString());
    // `x`, then the share root: nothing past it.
    EXPECT_LE(mr::ui::CollectionWiring::keyStatsForTest() - before, 2);
#else
    GTEST_SKIP() << "UNC paths are Windows only";
#endif
}
