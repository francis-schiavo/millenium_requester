#include "method_delegate.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/history_store.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/skin.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QImage>
#include <QListWidget>
#include <QMouseEvent>
#include <QProxyStyle>
#include <QSettings>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>
#include <string>
#include <tuple>
#include <utility>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionTree;
using mr::ui::HistoryStore;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::detail::methodSpan;
using Span = std::pair<qsizetype, qsizetype>;

constexpr int kTolerance = 24;
constexpr int kMinPixels = 3; // a method word draws far more; a few rule out stray antialiasing

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

bool closeTo(QColor a, QColor b) {
    return std::abs(a.red() - b.red()) <= kTolerance &&
           std::abs(a.green() - b.green()) <= kTolerance &&
           std::abs(a.blue() - b.blue()) <= kTolerance;
}

/// The pixels of `image` inside `area` that are near `colour`.
struct Ink {
    int count = 0;
    int minX = INT_MAX;
    int maxX = INT_MIN;
};

Ink inkOf(const QImage& image, const QRect& area, const QColor& colour) {
    Ink ink;
    const QRect clipped = area.intersected(image.rect());
    for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
        for (int x = clipped.left(); x <= clipped.right(); ++x) {
            if (closeTo(image.pixelColor(x, y), colour)) {
                ++ink.count;
                ink.minX = std::min(ink.minX, x);
                ink.maxX = std::max(ink.maxX, x);
            }
        }
    }
    return ink;
}

void applySkin(const QString& id) {
    static const auto skins = mr::ui::builtInSkins();
    const auto* skin = mr::ui::findSkin(skins, id);
    ASSERT_NE(skin, nullptr) << id.toStdString();
    mr::ui::applySkin(*qApp, *skin);
    QApplication::processEvents();
}

/// Puts the application back on Windows 2000 when a test ends.
struct SkinReset {
    SkinReset() = default;
    SkinReset(const SkinReset&) = delete;
    SkinReset& operator=(const SkinReset&) = delete;
    ~SkinReset() { mr::ui::applySkin(*qApp, mr::ui::builtInSkins().front()); }
};

/// Names `QTabBar::tabSizeHint` (protected) so the tests can call it on any tab bar.
struct SizeHintAccess : QTabBar {
    using QTabBar::tabSizeHint;
};

int hintWidth(const QTabBar* bar, int index) {
    constexpr QSize (QTabBar::*hint)(int) const = &SizeHintAccess::tabSizeHint;
    return (bar->*hint)(index).width();
}

const QColor kWinGet("#0f5c24");
const QColor kWinPost("#7f3d00");
const QColor kDarkGet("#6cd38a");

/// A window (Windows 2000 skin) with collection "Petstore" holding "List pets" (GET) and an
/// open History dock.
class MethodColours : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        applySkin("win2000");
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->resize(1200, 800);
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        tree = window->findChild<CollectionTree*>("collectionTree");
        store = window->findChild<HistoryStore*>();
        ASSERT_NE(tabs, nullptr);
        ASSERT_NE(tree, nullptr);
        ASSERT_NE(store, nullptr);
        session = window->createCollection(tmp.path() + "/petstore", "Petstore");
        ASSERT_NE(session, nullptr);
        const auto path = session->addRequest({}, "List pets");
        ASSERT_TRUE(path.has_value());
        listPets = *path;
        core::RequestItem item = *core::findRequest(session->collection(), listPets);
        item.request.method = "GET";
        item.request.url = "http://127.0.0.1/list";
        session->updateRequest(listPets, item);
        ASSERT_TRUE(session->flush());
        tree->expandAll();
        tree->setCurrentItem(nullptr);
        tree->clearSelection();
    }

    [[nodiscard]] QTreeWidgetItem* listPetsItem() const { return tree->itemFor(session, listPets); }

    /// The tree viewport's image and the rectangle of the "List pets" row in it.
    std::pair<QImage, QRect> treeRow() {
        QApplication::processEvents();
        QTreeWidgetItem* item = listPetsItem();
        EXPECT_NE(item, nullptr);
        if (item == nullptr) {
            return {};
        }
        return {tree->viewport()->grab().toImage(), tree->visualItemRect(item)};
    }

    void showHistory() {
        auto* action = window->findChild<QAction*>("historyAction");
        ASSERT_NE(action, nullptr);
        action->trigger();
        ASSERT_TRUE(waitFor([&] { return window->findChild<QWidget*>("historyDock")->isVisible(); },
                            [] { return QString(); }));
        store->requestLoad();
        ASSERT_TRUE(waitFor([&] { return store->isLoaded(); }, [] { return QString(); }));
    }

    /// The tab bar's image and the text area of tab `index` (its middle, without the close
    /// button and the frame).
    std::pair<QImage, QRect> tabText(int index) {
        QApplication::processEvents();
        QTabBar* bar = tabs->tabBar();
        QRect rect = bar->tabRect(index);
        if (QWidget* button = bar->tabButton(index, QTabBar::RightSide)) {
            rect.setRight(button->geometry().left() - 2);
        }
        rect = rect.adjusted(3, 3, -2, -2);
        return {bar->grab().toImage(), rect};
    }

    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    SkinReset reset;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionTree* tree = nullptr;
    HistoryStore* store = nullptr;
    CollectionSession* session = nullptr;
    core::ItemPath listPets;
};

} // namespace

TEST(MethodSpan, FindsTheMethodWord) {
    EXPECT_EQ(methodSpan("GET users", "GET"), Span(0, 3));
    EXPECT_EQ(methodSpan(QString::fromUtf8("\u2022 POST login"), "POST"), Span(2, 4));
    EXPECT_EQ(methodSpan("12:00:01  DELETE  204  http://x", "DELETE"), Span(10, 6));
    EXPECT_EQ(methodSpan("DEL item", "DELETE"), Span(0, 3));
    EXPECT_EQ(methodSpan("OPT item", "OPTIONS"), Span(0, 3));
    EXPECT_EQ(methodSpan("DEL Delete pet", "DELETE"), Span(0, 3));
    EXPECT_EQ(methodSpan("OPT Options list", "OPTIONS"), Span(0, 3));
    EXPECT_EQ(methodSpan("12:00:01  DELETE  204  http://x/del", "DELETE"), Span(10, 6));
    EXPECT_EQ(methodSpan("GETTER", "GET"), Span(-1, 0));
    EXPECT_EQ(methodSpan("get x", "GET"), Span(0, 3));
    EXPECT_EQ(methodSpan("GETTER GET", "GET"), Span(7, 3));
    EXPECT_EQ(methodSpan("x", ""), Span(-1, 0));
}

TEST_F(MethodColours, TreeRowPaintsOnlyTheMethod) {
    const auto [image, row] = treeRow();
    ASSERT_TRUE(row.isValid());
    const Ink ink = inkOf(image, row, kWinGet);
    ASSERT_GE(ink.count, kMinPixels);
    // The method's text: from the row's left to the end of "GET" (plus the item margins).
    const int methodEnd = row.left() + tree->fontMetrics().horizontalAdvance("GET") + 8;
    EXPECT_LE(ink.maxX, methodEnd);
    // The name is drawn, in the normal text colour, right of the method.
    const QColor text = tree->palette().color(QPalette::Text);
    const Ink name = inkOf(image, row.adjusted(methodEnd - row.left(), 0, 0, 0), text);
    EXPECT_GE(name.count, kMinPixels);
}

TEST_F(MethodColours, SelectedRowUsesHighlightedText) {
    tree->setCurrentItem(listPetsItem());
    ASSERT_TRUE(listPetsItem()->isSelected());
    const auto [image, row] = treeRow();
    EXPECT_EQ(inkOf(image, row, kWinGet).count, 0);
    // The selected row still shows its text, in HighlightedText.
    const QColor highlighted = tree->palette().color(QPalette::Inactive, QPalette::HighlightedText);
    const QColor active = tree->palette().color(QPalette::Active, QPalette::HighlightedText);
    EXPECT_GE(inkOf(image, row, highlighted).count + inkOf(image, row, active).count, kMinPixels);
}

TEST_F(MethodColours, HistoryRowsAndTabsAreColoured) {
    core::HistoryEntry entry;
    entry.sentAtMs = 1;
    entry.request.method = "POST";
    entry.request.url = "http://127.0.0.1/login";
    store->add(entry);
    showHistory();
    FIND(list, QListWidget, *window, "historyList");
    ASSERT_TRUE(waitFor([&] { return list->count() == 1; }, [&] { return QString(); }));
    list->clearSelection();
    list->setCurrentItem(nullptr);
    QApplication::processEvents();
    const QImage history = list->viewport()->grab().toImage();
    EXPECT_GE(inkOf(history, list->visualItemRect(list->item(0)), kWinPost).count, kMinPixels);

    RequestEditor* editor = tabs->openFromHistory(store->entries()[0]);
    ASSERT_NE(editor, nullptr);
    const int index = tabs->indexOf(editor);
    ASSERT_TRUE(tabs->tabText(index).startsWith("POST "));
    const auto [image, title] = tabText(index);
    EXPECT_GE(inkOf(image, title, kWinPost).count, kMinPixels);
}

TEST_F(MethodColours, FollowSkinSwitch) {
    tabs->openItem(session->directory(), listPets,
                   *core::findRequest(session->collection(), listPets));
    ASSERT_GE(inkOf(treeRow().first, treeRow().second, kWinGet).count, kMinPixels);

    applySkin("modern-dark");
    auto [image, row] = treeRow();
    EXPECT_GE(inkOf(image, row, kDarkGet).count, kMinPixels);
    EXPECT_EQ(inkOf(image, row, kWinGet).count, 0);
    const auto [tabImage, title] = tabText(tabs->currentIndex());
    EXPECT_GE(inkOf(tabImage, title, kDarkGet).count, kMinPixels);

    applySkin("high-contrast");
    std::tie(image, row) = treeRow();
    const auto [hcTabImage, hcTitle] = tabText(tabs->currentIndex());
    for (const QColor& colour : {kWinGet, kDarkGet, QColor("#17702f")}) {
        EXPECT_EQ(inkOf(image, row, colour).count, 0) << colour.name().toStdString();
        EXPECT_EQ(inkOf(hcTabImage, hcTitle, colour).count, 0) << colour.name().toStdString();
    }
    // The text is still drawn, in the normal colour.
    EXPECT_GE(inkOf(image, row, tree->palette().color(QPalette::Text)).count, kMinPixels);
}

TEST_F(MethodColours, TabTitlesStayIntact) {
    for (const QString& skin : {QString("win2000"), QString("modern-light")}) {
        SCOPED_TRACE(skin.toStdString());
        applySkin(skin);
        const QColor get = skin == "win2000" ? kWinGet : QColor("#17702f");

        RequestEditor* editor = tabs->openItem(session->directory(), listPets,
                                               *core::findRequest(session->collection(), listPets));
        const int index = tabs->indexOf(editor);
        tabs->setModified(editor, true);
        EXPECT_EQ(tabs->tabText(index), QString::fromUtf8("\u2022 GET List pets"));
        auto [image, title] = tabText(index);
        const Ink method = inkOf(image, title, get);
        ASSERT_GE(method.count, kMinPixels);
        // The "•" left of the method is drawn in the normal text colour, not the method's.
        const QColor normal = tabs->tabBar()->palette().color(QPalette::WindowText);
        const int middle = title.center().y();
        const Ink bullet =
            inkOf(image, QRect(title.left(), middle - 4, method.minX - title.left(), 9), normal);
        EXPECT_GE(bullet.count, 1);
        EXPECT_LT(bullet.minX, method.minX);

        // A long name: the tab is as wide as a plain tab bar's for the same text.
        core::RequestItem longItem;
        longItem.name = std::string(200, 'n');
        longItem.request.method = "GET";
        RequestEditor* longEditor = tabs->openScratch();
        longEditor->setItem(longItem);
        tabs->setModified(longEditor, false);
        const int longIndex = tabs->indexOf(longEditor);
        const QString longText = tabs->tabText(longIndex);
        ASSERT_EQ(longText, "GET " + QString(200, 'n'));
        QTabBar plain;
        plain.setFont(tabs->tabBar()->font());
        plain.setTabsClosable(true);
        plain.addTab(longText);
        EXPECT_LE(std::abs(hintWidth(tabs->tabBar(), longIndex) - hintWidth(&plain, 0)), 4);
        QApplication::processEvents();
        // Elision is the style's, as for a plain tab bar (Windows and Fusion scroll instead).
        EXPECT_EQ(tabs->tabBar()->elideMode(), QTabBar().elideMode());
        std::tie(image, title) = tabText(longIndex);
        EXPECT_GE(inkOf(image, title, get).count, kMinPixels);

        // Close buttons close, tabs still move.
        EXPECT_TRUE(tabs->tabBar()->isMovable());
        EXPECT_TRUE(tabs->tabsClosable());
        auto* close = qobject_cast<QAbstractButton*>(
            tabs->tabBar()->tabButton(longIndex, QTabBar::RightSide));
        ASSERT_NE(close, nullptr);
        const int before = tabs->count();
        close->click();
        EXPECT_TRUE(waitFor([&] { return tabs->count() == before - 1; },
                            [&] { return QString::number(tabs->count()); }));
        tabs->setModified(editor, false);
        qobject_cast<QAbstractButton*>(
            tabs->tabBar()->tabButton(tabs->indexOf(editor), QTabBar::RightSide))
            ->click();
        EXPECT_TRUE(waitFor([&] { return tabs->count() == before - 2; },
                            [&] { return QString::number(tabs->count()); }));
    }
}

TEST_F(MethodColours, TabBarFollowsASwitchToAStyleSheet) {
    applySkin("modern-light");
    tabs->openItem(session->directory(), listPets,
                   *core::findRequest(session->collection(), listPets));
    QApplication::processEvents();
    applySkin("win2000"); // Windows style with a style sheet
    QTabBar* bar = tabs->tabBar();
    EXPECT_TRUE(bar->style()->inherits("QStyleSheetStyle"));
    // The bar is drawn by the skin's own style (Windows), not by a fallback.
    const auto* proxy = bar->findChild<QProxyStyle*>();
    ASSERT_NE(proxy, nullptr);
    EXPECT_EQ(proxy->baseStyle()->name(), "windows");
    const auto [image, title] = tabText(tabs->currentIndex());
    EXPECT_GE(inkOf(image, title, kWinGet).count, kMinPixels);
    // Drawn like a plain tab bar: same size for the same text.
    QTabBar plain;
    plain.setTabsClosable(true);
    plain.addTab(tabs->tabText(tabs->currentIndex()));
    EXPECT_LE(std::abs(hintWidth(bar, tabs->currentIndex()) - hintWidth(&plain, 0)), 4);
}

TEST_F(MethodColours, TitlesWithAnAmpersandAreColoured) {
    core::RequestItem item;
    item.name = "Tom & Jerry";
    item.request.method = "GET";
    RequestEditor* editor = tabs->openScratch();
    editor->setItem(item);
    tabs->setModified(editor, false);
    const int index = tabs->indexOf(editor);
    ASSERT_EQ(tabs->tabText(index), "GET Tom && Jerry"); // `&&` shows one `&`
    const auto [image, title] = tabText(index);
    EXPECT_GE(inkOf(image, title, kWinGet).count, kMinPixels);
}

TEST_F(MethodColours, DraggedTabsAreColouredAgainAfterwards) {
    tabs->openItem(session->directory(), listPets,
                   *core::findRequest(session->collection(), listPets));
    QApplication::processEvents();
    QTabBar* bar = tabs->tabBar();
    const QPoint start = bar->tabRect(tabs->currentIndex()).center();
    const QPoint end = start - QPoint(QApplication::startDragDistance() + 10, 0);
    QMouseEvent press(QEvent::MouseButtonPress, start, bar->mapToGlobal(start), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &press);
    QMouseEvent move(QEvent::MouseMove, end, bar->mapToGlobal(end), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(bar, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, end, bar->mapToGlobal(end), Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &release);
    EXPECT_TRUE(waitFor(
        [&] {
            const int index = tabs->indexOf(tabs->currentEditor());
            const auto [image, title] = tabText(index);
            return inkOf(image, title, kWinGet).count >= kMinPixels;
        },
        [] { return QString("no method colour after the drag"); }));
}

TEST_F(MethodColours, ItemColourRuleDoesNotDrawTheTextTwice) {
    qApp->setStyleSheet(qApp->styleSheet() + "\nQTreeView::item { color: #ff00ff; }");
    const auto [image, row] = treeRow();
    const Ink method = inkOf(image, row, kWinGet);
    ASSERT_GE(method.count, kMinPixels);
    // The style draws the name in the rule's colour, and nothing but the method in its box.
    const Ink name = inkOf(image, row, QColor("#ff00ff"));
    EXPECT_GE(name.count, kMinPixels);
    EXPECT_GT(name.minX, method.maxX);
}

TEST_F(MethodColours, StylesheetTextColourReachesTheName) {
    const QColor light("#eeeeee");
    qApp->setStyleSheet(qApp->styleSheet() +
                        "\nQTabBar::tab { color: #eeeeee; background: #202020; padding: 4px;"
                        " border: 1px solid #444444; }"
                        "\nQTreeView { background: #202020; }"
                        "\nQTreeView::item { color: #eeeeee; }");
    tabs->openItem(session->directory(), listPets,
                   *core::findRequest(session->collection(), listPets));
    {
        const auto [image, row] = treeRow();
        const Ink method = inkOf(image, row, kWinGet);
        const Ink name = inkOf(image, row, light);
        ASSERT_GE(method.count, kMinPixels);
        EXPECT_GE(name.count, kMinPixels);
        EXPECT_GT(name.minX, method.minX); // the name is right of the method
    }
    {
        const auto [image, title] = tabText(tabs->currentIndex());
        const Ink method = inkOf(image, title, kWinGet);
        const Ink name = inkOf(image, title, light);
        ASSERT_GE(method.count, kMinPixels);
        EXPECT_GE(name.count, kMinPixels);
        EXPECT_GT(name.maxX, method.maxX);
    }
}

TEST_F(MethodColours, AmpersandTitleIsAsWideAsItsText) {
    RequestEditor* editor = tabs->openScratch();
    core::RequestItem item;
    item.request.method = "GET";
    item.name = "Tom & Jerry";
    editor->setItem(item);
    tabs->setModified(editor, false); // refreshes the title
    const int withAmpersand = hintWidth(tabs->tabBar(), tabs->indexOf(editor));
    item.name = "Tom Jerry";
    editor->setItem(item);
    tabs->setModified(editor, true);
    tabs->setModified(editor, false);
    const int without = hintWidth(tabs->tabBar(), tabs->indexOf(editor));
    // The `&` and its space are part of the text, so the tab is that much wider.
    EXPECT_GE(withAmpersand - without, tabs->tabBar()->fontMetrics().horizontalAdvance("& ") - 1);
}

TEST_F(MethodColours, ColoursStayDuringADrag) {
    tabs->openItem(session->directory(), listPets,
                   *core::findRequest(session->collection(), listPets));
    tabs->openScratch();
    tabs->setCurrentIndex(0);
    QApplication::processEvents();
    QTabBar* bar = tabs->tabBar();
    const QPoint start = bar->tabRect(0).center();
    const QPoint end = start + QPoint(QApplication::startDragDistance() + 10, 0);
    QMouseEvent press(QEvent::MouseButtonPress, start, bar->mapToGlobal(start), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &press);
    QMouseEvent move(QEvent::MouseMove, end, bar->mapToGlobal(end), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(bar, &move);
    QApplication::processEvents();
    const QImage image = bar->grab().toImage(); // mid-drag: the button is still down
    // The coloured title is in the moving tab's image, not just in some other tab.
    QRect moving;
    for (QWidget* child : bar->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
        // The moving tab is a bare QWidget (QMovableTabWidget has no meta object of its own).
        if (QByteArray(child->metaObject()->className()) == "QWidget" && child->isVisible()) {
            moving = child->geometry();
        }
    }
    ASSERT_TRUE(moving.isValid());
    EXPECT_GE(inkOf(image, moving, kWinGet).count, kMinPixels);
    QMouseEvent release(QEvent::MouseButtonRelease, end, bar->mapToGlobal(end), Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &release);
}
