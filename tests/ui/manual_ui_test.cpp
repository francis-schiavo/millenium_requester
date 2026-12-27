// The manual window: Help menu, F1 context help (also over a modal dialog), links, history,
// images and search.
#include "manual_library.h"
#include "manual_window.h"
#include "mr/core/collection.h"
#include "mr/storage/store.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/cookie_jars.h"
#include "mr/ui/cookies_dialog.h"
#include "mr/ui/environment_editor.h"
#include "mr/ui/export_dialog.h"
#include "mr/ui/history_dock.h"
#include "mr/ui/history_store.h"
#include "mr/ui/import_wizard.h"
#include "mr/ui/main_window.h"
#include "mr/ui/preferences_dialog.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/runner_window.h"
#include "oauth2_login.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QScrollBar>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QWindow>
#include <algorithm>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <qt_wait.h>
#include <string>
#include <vector>

namespace {

namespace core = mr::core;
using mr::ui::CodeEditor;
using mr::ui::MainWindow;
using mr::ui::ManualWindow;
using mr::ui::detail::ManualBrowser;
using mr::ui::detail::ManualLibrary;

const QString kFixture = QStringLiteral(MR_MANUAL_FIXTURE);
const QString kLinkedText = QStringLiteral("This link cannot be opened from the manual");
const QString kMissingText = QStringLiteral("This page is not in the in-app manual");

std::filesystem::path pathOf(const QString& text) { return {text.toStdU16String()}; }

/// Records the URLs the app asks the system browser to open; none is really opened.
struct FakeOpener {
    std::vector<QUrl> opened;
    FakeOpener() {
        mr::ui::setUrlOpener([this](const QUrl& url) {
            opened.push_back(url);
            return true;
        });
    }
    ~FakeOpener() { mr::ui::setUrlOpener({}); }
    FakeOpener(const FakeOpener&) = delete;
    FakeOpener& operator=(const FakeOpener&) = delete;
    FakeOpener(FakeOpener&&) = delete;
    FakeOpener& operator=(FakeOpener&&) = delete;
};

/// Clicks the first link to `href` on the shown page with the mouse.
::testing::AssertionResult clickLink(QTextBrowser* page, const QString& href) {
    for (QTextBlock block = page->document()->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (fragment.isValid() && fragment.charFormat().anchorHref() == href) {
                QTextCursor cursor(page->document());
                cursor.setPosition(fragment.position() + 1);
                page->setTextCursor(cursor);
                page->ensureCursorVisible();
                const QPoint at = page->cursorRect(cursor).center();
                QTest::mouseClick(page->viewport(), Qt::LeftButton, {}, at);
                return ::testing::AssertionSuccess();
            }
        }
    }
    return ::testing::AssertionFailure() << "no link " << href.toStdString();
}

/// The heading block the text cursor of `page` is in, or an empty string.
QString cursorBlockText(const QTextBrowser* page) { return page->textCursor().block().text(); }

/// Clicks row `row` of `list` with the mouse.
void clickRow(QListWidget* list, int row) {
    const QRect rect = list->visualItemRect(list->item(row));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, rect.center());
}

QString describe(const ManualWindow* window) {
    if (window == nullptr) {
        return QStringLiteral("no manual window");
    }
    return window->currentPage() + QLatin1Char('#') + window->currentAnchor() +
           (window->isVisible() ? QStringLiteral(" (shown)") : QStringLiteral(" (hidden)"));
}

/// Sets the screen area the manual is placed in beside a modal dialog, for the life of the object.
struct ScreenArea {
    explicit ScreenArea(const QRect& area) { mr::ui::detail::setScreenAreaForTesting(area); }
    ~ScreenArea() { mr::ui::detail::setScreenAreaForTesting(std::nullopt); }
    ScreenArea(const ScreenArea&) = delete;
    ScreenArea& operator=(const ScreenArea&) = delete;
    ScreenArea(ScreenArea&&) = delete;
    ScreenArea& operator=(ScreenArea&&) = delete;
};

/// Counts the show events of the object it watches.
class ShowCounter : public QObject {
  public:
    using QObject::QObject;
    int shows = 0; ///< Show events seen.

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            ++shows;
        }
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

TEST(ManualUi, MenuOpensIndexAndReference) {
    MainWindow window;
    window.show();
    FIND(manual, QAction, window, "actionUserManual");
    FIND(reference, QAction, window, "actionScriptingReference");
    EXPECT_EQ(manual->text().remove(QLatin1Char('&')), QStringLiteral("User Manual"));
    EXPECT_EQ(manual->shortcut(), QKeySequence(Qt::Key_F1));
    EXPECT_EQ(reference->text().remove(QLatin1Char('&')), QStringLiteral("Scripting Reference"));
    manual->trigger();
    ManualWindow* first = ManualWindow::current();
    ASSERT_NE(first, nullptr);
    EXPECT_TRUE(waitFor([&] { return first->isVisible(); }, [&] { return describe(first); }));
    EXPECT_EQ(first->objectName(), QStringLiteral("manualWindow"));
    EXPECT_EQ(first->windowTitle(), QStringLiteral("Millenium Requester Manual"));
    EXPECT_EQ(first->currentPage(), QStringLiteral("index.md"));
    reference->trigger();
    EXPECT_EQ(ManualWindow::current(), first);
    EXPECT_EQ(first->currentPage(), QStringLiteral("reference/scripting-api.md"));
    FIND(page, QTextBrowser, *first, "manualPage");
    EXPECT_TRUE(page->toPlainText().contains(QStringLiteral("Scripting API")));
    EXPECT_FALSE(page->openLinks());
    // The Help menu lists the manual entries before About.
    FIND(about, QAction, window, "aboutAction");
    ASSERT_FALSE(manual->associatedObjects().isEmpty());
    auto* menu = qobject_cast<QMenu*>(manual->associatedObjects().first());
    ASSERT_NE(menu, nullptr);
    const auto actions = menu->actions();
    EXPECT_LT(actions.indexOf(manual), actions.indexOf(reference));
    EXPECT_LT(actions.indexOf(reference), actions.indexOf(about));
}

TEST(ManualUi, F1OpensContextTopic) {
    MainWindow window;
    window.show();
    FIND(tabs, mr::ui::RequestTabs, window, "requestTabs");
    auto* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    FIND(parts, QTabWidget, *editor, "requestPartTabs");
    FIND(tests, CodeEditor, *editor, "testScriptEditor");
    parts->setCurrentWidget(tests->parentWidget()); // the tab page holding Insert example
    tests->setFocus();
    QTest::keyClick(tests, Qt::Key_F1);
    ASSERT_TRUE(waitFor(
        [&] {
            return ManualWindow::current() != nullptr &&
                   ManualWindow::current()->currentPage() == "06-scripting-tutorial.md";
        },
        [&] { return describe(ManualWindow::current()); }));
    EXPECT_TRUE(ManualWindow::current()->isVisible());
    // Typing in the editor did not change: F1 is not text.
    EXPECT_TRUE(tests->toPlainText().isEmpty());

    FIND(auth, QWidget, *editor, "authTab");
    parts->setCurrentWidget(auth);
    FIND(kind, QComboBox, *auth, "authKind");
    kind->setCurrentIndex(kind->findText(QStringLiteral("Basic")));
    FIND(username, QLineEdit, *auth, "authUsername");
    ASSERT_TRUE(username->isVisible());
    username->setFocus();
    QTest::keyClick(username, Qt::Key_F1);
    EXPECT_TRUE(waitFor([&] { return ManualWindow::current()->currentPage() == "05-auth.md"; },
                        [&] { return describe(ManualWindow::current()); }));

    FIND(url, QLineEdit, *editor, "urlEdit");
    url->setFocus();
    QTest::keyClick(url, Qt::Key_F1);
    EXPECT_TRUE(waitFor([&] { return ManualWindow::current()->currentPage() == "index.md"; },
                        [&] { return describe(ManualWindow::current()); }));
}

TEST(ManualUi, UsableOverModalDialog) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                                 .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/settings.ini", QSettings::IniFormat);
    MainWindow window(paths, &settings);
    window.show();
    const QString dir = tmp.path() + "/pets";
    core::Collection collection;
    collection.name = "Pets API";
    ASSERT_TRUE(core::addFolder(collection, {}, "Pets").has_value());
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), collection.name).ok);
    ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), collection).ok);
    mr::ui::CollectionSession* session = window.openCollection(dir);
    ASSERT_NE(session, nullptr);

    mr::ui::PropertiesDialog dialog(session, {"pets"}, &window);
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.show();
    ASSERT_EQ(QApplication::activeModalWidget(), &dialog);
    FIND(pre, CodeEditor, dialog, "propertiesPreScript");
    auto* tabs = dialog.findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    tabs->setCurrentWidget(pre->parentWidget());
    pre->setFocus();
    // Through the window system, as a real key press: a blocked window would drop it.
    QTest::keyClick(dialog.windowHandle(), Qt::Key_F1);
    ASSERT_TRUE(waitFor(
        [&] {
            return ManualWindow::current() != nullptr && ManualWindow::current()->isVisible() &&
                   ManualWindow::current()->currentPage() == "06-scripting-tutorial.md";
        },
        [&] { return describe(ManualWindow::current()); }));
    ManualWindow* manual = ManualWindow::current();
    FIND(search, QLineEdit, *manual, "manualSearch");
    FIND(results, QListWidget, *manual, "manualResults");
    FIND(page, QTextBrowser, *manual, "manualPage");
    search->setFocus();
    // A phrase of the scripting reference, so one of the hits is on that page.
    for (const char c : std::string("host function")) {
        QTest::keyClick(manual->windowHandle(), c);
    }
    EXPECT_EQ(search->text(), QStringLiteral("host function"));
    const auto hasReferenceRow = [&] {
        for (int i = 0; i < results->count(); ++i) {
            if (results->item(i)->data(Qt::UserRole).toString() == "reference/scripting-api.md") {
                return true;
            }
        }
        return false;
    };
    ASSERT_TRUE(waitFor(hasReferenceRow, [&] { return QString::number(results->count()); }));
    // Open a hit on the long scripting reference with the mouse, then scroll it with the keyboard.
    int row = -1;
    for (int i = 0; i < results->count(); ++i) {
        if (results->item(i)->data(Qt::UserRole).toString() == "reference/scripting-api.md") {
            row = i;
            break;
        }
    }
    ASSERT_GE(row, 0);
    results->scrollToItem(results->item(row));
    const QRect rect = results->visualItemRect(results->item(row));
    QTest::mouseClick(manual->windowHandle(), Qt::LeftButton, {},
                      results->viewport()->mapTo(manual, rect.center()));
    ASSERT_TRUE(waitFor([&] { return manual->currentPage() == "reference/scripting-api.md"; },
                        [&] { return describe(manual); }));
    page->verticalScrollBar()->setValue(0);
    page->setFocus();
    QTest::keyClick(manual->windowHandle(), Qt::Key_PageDown);
    EXPECT_GT(page->verticalScrollBar()->value(), 0);
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_EQ(QApplication::activeModalWidget(), &dialog);
    // The manual outlives the dialog: it moves back under the main window, still shown.
    dialog.reject();
    EXPECT_EQ(ManualWindow::current(), manual);
    EXPECT_EQ(manual->parentWidget(), &window);
    EXPECT_TRUE(manual->isVisible());
    EXPECT_EQ(manual->currentPage(), QStringLiteral("reference/scripting-api.md"));
}

TEST(ManualUi, LinksFollowRules) {
    const FakeOpener opener;
    const ManualLibrary library(kFixture);
    ManualWindow window(library);
    window.show();
    FIND(page, QTextBrowser, window, "manualPage");
    FIND(status, QLabel, window, "manualStatus");
    window.showPage(QStringLiteral("d-links.md"));
    ASSERT_TRUE(clickLink(page, QStringLiteral("b-beta.md")));
    EXPECT_EQ(window.currentPage(), QStringLiteral("b-beta.md"));
    EXPECT_TRUE(status->text().isEmpty());

    window.showPage(QStringLiteral("d-links.md"));
    ASSERT_TRUE(clickLink(page, QStringLiteral("https://example.com/page")));
    ASSERT_EQ(opener.opened.size(), 1U);
    EXPECT_EQ(opener.opened[0], QUrl(QStringLiteral("https://example.com/page")));
    EXPECT_EQ(window.currentPage(), QStringLiteral("d-links.md"));

    ASSERT_TRUE(clickLink(page, QStringLiteral("file:///etc/hosts")));
    EXPECT_EQ(status->text(), kLinkedText);
    EXPECT_EQ(opener.opened.size(), 1U);
    EXPECT_EQ(window.currentPage(), QStringLiteral("d-links.md"));

    ASSERT_TRUE(clickLink(page, QStringLiteral("z-missing.md")));
    EXPECT_EQ(status->text(), kMissingText);
    EXPECT_EQ(window.currentPage(), QStringLiteral("d-links.md"));
    EXPECT_EQ(opener.opened.size(), 1U);

    // A page link clears the message.
    ASSERT_TRUE(clickLink(page, QStringLiteral("#far-end")));
    EXPECT_EQ(window.currentAnchor(), QStringLiteral("far-end"));
    EXPECT_TRUE(status->text().isEmpty());
}

TEST(ManualUi, HistoryRules) {
    const FakeOpener opener;
    const ManualLibrary library(kFixture);
    ManualWindow window(library);
    window.show();
    FIND(page, QTextBrowser, window, "manualPage");
    FIND(back, QToolButton, window, "manualBack");
    FIND(forward, QToolButton, window, "manualForward");
    FIND(search, QLineEdit, window, "manualSearch");
    FIND(results, QListWidget, window, "manualResults");
    window.showPage(QStringLiteral("index.md"));
    EXPECT_FALSE(back->isEnabled());
    EXPECT_FALSE(forward->isEnabled());

    ASSERT_TRUE(clickLink(page, QStringLiteral("a-alpha.md")));
    EXPECT_EQ(window.currentPage(), QStringLiteral("a-alpha.md"));
    EXPECT_TRUE(back->isEnabled());

    search->setFocus();
    QTest::keyClicks(search, QStringLiteral("quokka"));
    ASSERT_TRUE(waitFor(
        [&] {
            return results->count() == 1 && results->item(0)->data(Qt::UserRole) == "d-links.md";
        },
        [&] { return QString::number(results->count()); }));
    clickRow(results, 0);
    EXPECT_EQ(window.currentPage(), QStringLiteral("d-links.md"));
    EXPECT_EQ(window.currentAnchor(), QStringLiteral("target-zone"));
    EXPECT_EQ(page->textCursor().selectedText(), QStringLiteral("quokka"));

    ASSERT_TRUE(clickLink(page, QStringLiteral("#far-end")));
    EXPECT_EQ(window.currentAnchor(), QStringLiteral("far-end"));
    EXPECT_EQ(cursorBlockText(page), QStringLiteral("Far end"));
    EXPECT_GT(page->verticalScrollBar()->value(), 0);

    // An external link adds no history entry.
    ASSERT_TRUE(clickLink(page, QStringLiteral("https://example.com/page")));
    EXPECT_EQ(opener.opened.size(), 1U);
    EXPECT_EQ(window.currentAnchor(), QStringLiteral("far-end"));

    QTest::mouseClick(back, Qt::LeftButton);
    EXPECT_EQ(window.currentPage(), QStringLiteral("d-links.md"));
    EXPECT_EQ(window.currentAnchor(), QStringLiteral("target-zone"));
    EXPECT_EQ(cursorBlockText(page), QStringLiteral("Target zone"));
    QTest::mouseClick(back, Qt::LeftButton);
    EXPECT_EQ(window.currentPage(), QStringLiteral("a-alpha.md"));
    QTest::mouseClick(back, Qt::LeftButton);
    EXPECT_EQ(window.currentPage(), QStringLiteral("index.md"));
    EXPECT_FALSE(back->isEnabled());
    EXPECT_TRUE(forward->isEnabled());
    QTest::mouseClick(forward, Qt::LeftButton);
    EXPECT_EQ(window.currentPage(), QStringLiteral("a-alpha.md"));
    EXPECT_TRUE(forward->isEnabled());

    // Navigating from the middle drops the forward entries.
    window.showPage(QStringLiteral("b-beta.md"));
    EXPECT_FALSE(forward->isEnabled());
    QTest::mouseClick(back, Qt::LeftButton);
    EXPECT_EQ(window.currentPage(), QStringLiteral("a-alpha.md"));
}

TEST(ManualUi, NoRemoteImages) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    ASSERT_TRUE(QDir(tmp.path()).mkpath("manual/images"));
    QImage image(4, 4, QImage::Format_RGB32);
    image.fill(Qt::red);
    ASSERT_TRUE(image.save(tmp.path() + "/b.png"));
    ASSERT_TRUE(image.save(tmp.path() + "/manual/b.png"));
    ASSERT_TRUE(image.save(tmp.path() + "/manual/images/dot.png"));
    const QUrl local = QUrl::fromLocalFile(tmp.path() + "/b.png");
    const QUrl localPath(local.toLocalFile()); // How Qt Markdown passes a file URL on.
    const QUrl remote(QStringLiteral("https://example.com/a.png"));
    const QUrl bundled(QStringLiteral("images/dot.png"));
    QFile index(tmp.path() + "/manual/index.md");
    ASSERT_TRUE(index.open(QIODevice::WriteOnly));
    index.write("# Images\n\n![remote picture](https://example.com/a.png) ![local picture](" +
                local.toEncoded() + ") ![](b.png) ![bundled](images/dot.png)\n");
    index.close();

    const ManualLibrary library(tmp.path() + "/manual");
    ManualWindow window(library);
    window.show();
    window.showPage(QStringLiteral("index.md"));
    auto* page = window.findChild<ManualBrowser*>("manualPage");
    ASSERT_NE(page, nullptr);
    const auto asked = [&](const QUrl& url) {
        return std::ranges::find(page->resourceRequests(), url) != page->resourceRequests().end();
    };
    const auto seen = [&] {
        QStringList urls;
        for (const auto& url : page->resourceRequests()) {
            urls << url.toString();
        }
        return urls.join(QLatin1Char(' '));
    };
    ASSERT_TRUE(waitFor(
        [&] { return asked(bundled) && asked(remote) && (asked(local) || asked(localPath)); },
        seen));
    // Foreign images are refused by the loader and shown as their alt text; nothing reads the
    // local file (Qt's own image handler would).
    EXPECT_TRUE(page->toPlainText().contains(QStringLiteral("remote picture")))
        << seen().toStdString();
    EXPECT_TRUE(page->toPlainText().contains(QStringLiteral("local picture")));
    QStringList images;
    for (QTextBlock block = page->document()->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            if (it.fragment().charFormat().isImageFormat()) {
                images << it.fragment().charFormat().toImageFormat().name();
            }
        }
    }
    EXPECT_EQ(images, QStringList{bundled.toString()});
    EXPECT_FALSE(page->document()->resource(QTextDocument::ImageResource, localPath).isValid());
    EXPECT_FALSE(page->document()
                     ->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("b.png")))
                     .isValid());
    // Asked directly, the loader refuses them too.
    EXPECT_FALSE(page->loadResource(QTextDocument::ImageResource, remote).isValid());
    EXPECT_FALSE(page->loadResource(QTextDocument::ImageResource, local).isValid());
    EXPECT_FALSE(page->loadResource(QTextDocument::ImageResource, localPath).isValid());
    EXPECT_FALSE(page->document()->resource(QTextDocument::ImageResource, local).isValid());
    EXPECT_FALSE(page->document()->resource(QTextDocument::ImageResource, remote).isValid());
    EXPECT_TRUE(page->document()->resource(QTextDocument::ImageResource, bundled).isValid());
    // Nothing but images is ever loaded.
    EXPECT_FALSE(
        page->loadResource(QTextDocument::MarkdownResource, QUrl(QStringLiteral("index.md")))
            .isValid());
}

TEST(ManualUi, SearchUi) {
    const ManualLibrary library(kFixture);
    ManualWindow window(library);
    window.show();
    FIND(search, QLineEdit, window, "manualSearch");
    FIND(results, QListWidget, window, "manualResults");
    EXPECT_EQ(search->placeholderText(), QStringLiteral("Search the manual"));
    search->setFocus();
    QTest::keyClicks(search, QStringLiteral("snippet"));
    EXPECT_EQ(results->count(), 0); // Not before the typing pause.
    ASSERT_TRUE(waitFor([&] { return results->count() == 3; },
                        [&] { return QString::number(results->count()); }, 1000));
    EXPECT_EQ(results->item(0)->data(Qt::UserRole).toString(), QStringLiteral("a-alpha.md"));

    search->clear();
    EXPECT_EQ(results->count(), 0);
    QTest::keyClicks(search, QStringLiteral("   "));
    EXPECT_EQ(results->count(), 0);

    search->clear();
    QTest::keyClicks(search, QStringLiteral("zzqqxx"));
    ASSERT_TRUE(waitFor([&] { return results->count() == 1; },
                        [&] { return QString::number(results->count()); }, 1000));
    EXPECT_EQ(results->item(0)->text(), QStringLiteral("No results"));
    // Choosing "No results" does nothing.
    window.showPage(QStringLiteral("b-beta.md"));
    clickRow(results, 0);
    EXPECT_EQ(window.currentPage(), QStringLiteral("b-beta.md"));

    // Regex-looking queries are plain text and do not crash.
    search->clear();
    QTest::keyClicks(search, QStringLiteral("[a-"));
    ASSERT_TRUE(waitFor([&] { return results->count() == 1; },
                        [&] { return QString::number(results->count()); }, 1000));
    EXPECT_EQ(results->item(0)->text(), QStringLiteral("No results"));
}

TEST(ManualUi, ContentsListPagesAndSections) {
    const ManualLibrary library(kFixture);
    ManualWindow window(library);
    window.show();
    FIND(contents, QTreeWidget, window, "manualContents");
    ASSERT_EQ(contents->topLevelItemCount(), static_cast<int>(library.pages().size()));
    QTreeWidgetItem* alpha = contents->topLevelItem(1);
    EXPECT_EQ(alpha->text(0), QStringLiteral("Alpha"));
    ASSERT_EQ(alpha->childCount(), 3);
    EXPECT_EQ(alpha->child(1)->text(0), QStringLiteral("Setup"));
    contents->expandAll();
    const QRect rect = contents->visualItemRect(alpha->child(1));
    QTest::mouseClick(contents->viewport(), Qt::LeftButton, {}, rect.center());
    EXPECT_EQ(window.currentPage(), QStringLiteral("a-alpha.md"));
    EXPECT_EQ(window.currentAnchor(), QStringLiteral("setup-1"));
}

TEST(ManualUi, F1InsideTheManualOnlyRaisesIt) {
    MainWindow window;
    window.show();
    FIND(manual, QAction, window, "actionUserManual");
    FIND(reference, QAction, window, "actionScriptingReference");
    manual->trigger();
    reference->trigger();
    ManualWindow* shown = ManualWindow::current();
    ASSERT_NE(shown, nullptr);
    FIND(search, QLineEdit, *shown, "manualSearch");
    FIND(page, QTextBrowser, *shown, "manualPage");
    FIND(forward, QToolButton, *shown, "manualForward");
    for (QWidget* target : {static_cast<QWidget*>(search), static_cast<QWidget*>(page)}) {
        target->setFocus();
        QTest::keyClick(target, Qt::Key_F1);
        EXPECT_EQ(shown->currentPage(), QStringLiteral("reference/scripting-api.md"));
        EXPECT_TRUE(shown->isVisible());
    }
    // No history entry was added: one Back reaches the index, with Forward to the reference.
    FIND(back, QToolButton, *shown, "manualBack");
    QTest::mouseClick(back, Qt::LeftButton);
    EXPECT_EQ(shown->currentPage(), QStringLiteral("index.md"));
    EXPECT_FALSE(back->isEnabled());
    EXPECT_TRUE(forward->isEnabled());
}

TEST(ManualUi, BackForwardKeys) {
    const ManualLibrary library(kFixture);
    ManualWindow window(library);
    window.show();
    window.activateWindow();
    FIND(page, QTextBrowser, window, "manualPage");
    FIND(search, QLineEdit, window, "manualSearch");
    window.showPage(QStringLiteral("index.md"));
    window.showPage(QStringLiteral("a-alpha.md"));
    window.showPage(QStringLiteral("b-beta.md"));
    const QKeySequence backKey = QKeySequence::keyBindings(QKeySequence::Back).value(0);
    const QKeySequence forwardKey = QKeySequence::keyBindings(QKeySequence::Forward).value(0);
    ASSERT_FALSE(backKey.isEmpty());
    ASSERT_FALSE(forwardKey.isEmpty());
    page->setFocus();
    QTest::keySequence(window.windowHandle(), backKey);
    EXPECT_EQ(window.currentPage(), QStringLiteral("a-alpha.md"));
    search->setFocus();
    QTest::keySequence(window.windowHandle(), backKey);
    EXPECT_EQ(window.currentPage(), QStringLiteral("index.md"));
    QTest::keySequence(window.windowHandle(), forwardKey);
    EXPECT_EQ(window.currentPage(), QStringLiteral("a-alpha.md"));
}

TEST(ManualUi, ModalWithoutParentDoesNotTakeTheManualAlong) {
    MainWindow window;
    window.show();
    FIND(manual, QAction, window, "actionUserManual");
    manual->trigger();
    QPointer<ManualWindow> shown = ManualWindow::current();
    ASSERT_NE(shown, nullptr);
    {
        // A modal widget that is not a QDialog and has no parent.
        auto modal = std::make_unique<QLineEdit>();
        modal->setWindowModality(Qt::ApplicationModal);
        QLineEdit* field = modal.get();
        modal->show();
        ASSERT_EQ(QApplication::activeModalWidget(), modal.get());
        field->setFocus();
        QTest::keyClick(field, Qt::Key_F1);
        ASSERT_EQ(ManualWindow::current(), shown.data());
        EXPECT_EQ(shown->parentWidget(), modal.get());
        modal->hide();
        ASSERT_FALSE(shown.isNull());
        // Back under the window that owned it before the modal widget.
        EXPECT_EQ(shown->parentWidget(), &window);
        EXPECT_TRUE(shown->isVisible());
    }
    ASSERT_FALSE(shown.isNull());
    EXPECT_EQ(shown->currentPage(), QStringLiteral("index.md"));
    delete shown.data();
}

TEST(ManualUi, F1InPopupMenuIsOwnedByTheMainWindow) {
    MainWindow window;
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    FIND(tabs, mr::ui::RequestTabs, window, "requestTabs");
    QPointer<mr::ui::RequestEditor> editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    FIND(parts, QTabWidget, *editor, "requestPartTabs");
    FIND(tests, CodeEditor, *editor, "testScriptEditor");
    parts->setCurrentWidget(tests->parentWidget());
    auto* button = tests->parentWidget()->findChild<QToolButton*>(QStringLiteral("insertExample"));
    ASSERT_NE(button, nullptr);
    QPointer<QMenu> menu = button->menu();
    ASSERT_NE(menu, nullptr);
    menu->popup(button->mapToGlobal(QPoint(0, button->height())));
    ASSERT_TRUE(waitFor([&] { return menu->isVisible(); }, [] { return QString("menu hidden"); }));
    QTest::keyClick(menu, Qt::Key_F1);
    ASSERT_TRUE(waitFor([&] { return ManualWindow::current() != nullptr; },
                        [] { return QString("no manual"); }));
    QPointer<ManualWindow> manual = ManualWindow::current();
    EXPECT_EQ(manual->currentPage(), QStringLiteral("06-scripting-tutorial.md"));
    EXPECT_EQ(manual->parentWidget(), &window);
    // Close the menu, then the request tab (which deletes the menu with the editor).
    menu->hide();
    tabs->closeEditor(editor);
    ASSERT_TRUE(waitFor([&] { return editor.isNull() && menu.isNull(); },
                        [] { return QString("the editor or its menu is still there"); }));
    ASSERT_FALSE(manual.isNull());
    EXPECT_TRUE(manual->isVisible());
    EXPECT_EQ(manual->currentPage(), QStringLiteral("06-scripting-tutorial.md"));
}

TEST(ManualUi, FailedBrowserOpenIsReported) {
    std::vector<QUrl> asked;
    mr::ui::setUrlOpener([&asked](const QUrl& url) {
        asked.push_back(url);
        return false;
    });
    const ManualLibrary library(kFixture);
    ManualWindow window(library);
    window.show();
    FIND(page, QTextBrowser, window, "manualPage");
    FIND(status, QLabel, window, "manualStatus");
    window.showPage(QStringLiteral("d-links.md"));
    ASSERT_TRUE(clickLink(page, QStringLiteral("https://example.com/page")));
    mr::ui::setUrlOpener({});
    EXPECT_EQ(asked.size(), 1U);
    EXPECT_EQ(status->text(), QStringLiteral("Could not open the browser"));
    EXPECT_EQ(window.currentPage(), QStringLiteral("d-links.md"));
    // A page link clears the message.
    ASSERT_TRUE(clickLink(page, QStringLiteral("b-beta.md")));
    EXPECT_TRUE(status->text().isEmpty());
}

TEST(ManualUi, OpenBeforeModalDialogStaysUsable) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                                 .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/settings.ini", QSettings::IniFormat);
    MainWindow window(paths, &settings);
    window.show();
    const QString dir = tmp.path() + "/pets";
    core::Collection collection;
    collection.name = "Pets API";
    ASSERT_TRUE(core::addFolder(collection, {}, "Pets").has_value());
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), collection.name).ok);
    ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), collection).ok);
    mr::ui::CollectionSession* session = window.openCollection(dir);
    ASSERT_NE(session, nullptr);

    // The manual is open first, on the long scripting reference.
    FIND(reference, QAction, window, "actionScriptingReference");
    reference->trigger();
    QPointer<ManualWindow> manual = ManualWindow::current();
    ASSERT_NE(manual, nullptr);
    ASSERT_TRUE(waitFor([&] { return manual->isVisible(); }, [&] { return describe(manual); }));
    const QWidget* ownerBefore = manual->parentWidget();
    // A screen with room beside the dialog for the manual.
    const ScreenArea area(QRect(0, 0, 2400, 1400));

    auto dialog =
        std::make_unique<mr::ui::PropertiesDialog>(session, mr::core::ItemPath{"pets"}, &window);
    dialog->setWindowModality(Qt::ApplicationModal);
    dialog->show();
    ASSERT_EQ(QApplication::activeModalWidget(), dialog.get());
    ASSERT_FALSE(manual.isNull());
    EXPECT_TRUE(manual->isVisible());

    // No F1: keys reach the manual through the window system, as real presses.
    FIND(search, QLineEdit, *manual, "manualSearch");
    FIND(results, QListWidget, *manual, "manualResults");
    FIND(page, QTextBrowser, *manual, "manualPage");
    page->verticalScrollBar()->setValue(0);
    page->setFocus();
    QTest::keyClick(manual->windowHandle(), Qt::Key_PageDown);
    EXPECT_GT(page->verticalScrollBar()->value(), 0);
    search->setFocus();
    for (const char c : std::string("host function")) {
        QTest::keyClick(manual->windowHandle(), c);
    }
    EXPECT_EQ(search->text(), QStringLiteral("host function"));
    EXPECT_TRUE(waitFor([&] { return results->isVisible() && results->count() > 0; },
                        [&] { return QString::number(results->count()); }));
    EXPECT_EQ(manual->currentPage(), QStringLiteral("reference/scripting-api.md"));

    // When the dialog closes the manual goes back where it was, still shown.
    dialog->reject();
    ASSERT_FALSE(manual.isNull());
    EXPECT_EQ(manual->parentWidget(), ownerBefore);
    EXPECT_TRUE(manual->isVisible());
    dialog.reset();
    ASSERT_FALSE(manual.isNull());
    EXPECT_TRUE(manual->isVisible());
}

TEST(ManualUi, RefusedImageShowsAltTextWithoutQt68) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    ASSERT_TRUE(QDir(tmp.path()).mkpath("manual/images"));
    QFile index(tmp.path() + "/manual/index.md");
    ASSERT_TRUE(index.open(QIODevice::WriteOnly));
    index.write(
        "# Images\n\n"
        "![remote picture](https://example.com/a.png) and ![](https://example.com/b.png)\n\n"
        "`![not an image](c.png)` then ![the \\[escaped\\] one](images/none.png)\n\n"
        "[![linked picture](https://example.com/d.png)](https://example.com/)\n");
    index.close();

    // As on Qt 6.5 to 6.7: the text format carries no alt text.
    mr::ui::detail::setImageAltFromFormat(false);
    const ManualLibrary library(tmp.path() + "/manual");
    ManualWindow window(library);
    window.show();
    window.showPage(QStringLiteral("index.md"));
    mr::ui::detail::setImageAltFromFormat(true);
    FIND(page, QTextBrowser, window, "manualPage");
    const QString text = page->toPlainText();
    // Qt does not render an image without alt text at all.
    EXPECT_TRUE(text.contains(QStringLiteral("remote picture and \n"))) << text.toStdString();
    EXPECT_FALSE(text.contains(QStringLiteral("[image]"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("then the [escaped] one"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("linked picture"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("![not an image](c.png)"))) << text.toStdString();

    // With the alt text Qt 6.8 keeps, an alt text in pieces reads the same.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    ManualWindow current(library);
    current.show();
    current.showPage(QStringLiteral("index.md"));
    FIND(currentPage, QTextBrowser, current, "manualPage");
    EXPECT_EQ(currentPage->toPlainText(), text);
#endif
}

TEST(ManualUi, F1OpensChapterFrom) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                                 .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/settings.ini", QSettings::IniFormat);
    MainWindow window(paths, &settings);
    window.show();
    const QString dir = tmp.path() + "/pets";
    core::Collection collection;
    collection.name = "Pets API";
    ASSERT_TRUE(core::addFolder(collection, {}, "Pets").has_value());
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), collection.name).ok);
    ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), collection).ok);
    mr::ui::CollectionSession* session = window.openCollection(dir);
    ASSERT_NE(session, nullptr);
    mr::ui::CookieJars jars(pathOf(tmp.path() + "/cookies"));
    mr::ui::HistoryStore history(pathOf(tmp.path() + "/history"));

    /// A widget that F1 is pressed in, and the chapter it must open.
    struct Case {
        const char* name;
        std::function<QWidget*()> make; ///< A new top-level widget (or dock) under `window`.
        QString chapter;
    };
    const std::vector<Case> cases = {
        {"environment editor", [&] { return new mr::ui::EnvironmentEditor(session, &window); },
         "04-variables-and-environments.md"},
        {"import wizard", [&] { return new mr::ui::ImportWizard(session, &window); },
         "08-openapi.md"},
        {"export dialog", [&] { return new mr::ui::ExportDialog(session, {}, &window); },
         "08-openapi.md"},
        {"runner",
         [&] {
             return new mr::ui::RunnerWindow(
                 session, {},
                 [](const core::ItemPath&, const core::RequestItem&,
                    const std::optional<std::string>&) { return mr::ui::SendContext{}; },
                 &window);
         },
         "07-run-folder.md"},
        {"cookies",
         [&] { return new mr::ui::CookiesDialog(&jars, {}, {}, "No collection", &window); },
         "09-history-and-cookies.md"},
        {"history", [&] { return new mr::ui::HistoryDock(&history, &window); },
         "09-history-and-cookies.md"},
        {"preferences", [&] { return new mr::ui::PreferencesDialog(&settings, &window); },
         "10-skins-and-preferences.md"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        // Start each case on the start page, so a chapter left by the case before cannot pass.
        if (ManualWindow* manual = ManualWindow::current()) {
            manual->showPage(QStringLiteral("index.md"));
            ASSERT_EQ(manual->currentPage(), QStringLiteral("index.md"));
        }
        QPointer<QWidget> widget = c.make();
        if (widget.isNull()) {
            ADD_FAILURE() << "could not make the widget";
            continue;
        }
        widget->show();
        // The first child that takes the focus, as a user would press F1 in it.
        QWidget* target = widget;
        for (QWidget* child : widget->findChildren<QWidget*>()) {
            if (child->isVisible() && child->focusPolicy() != Qt::NoFocus) {
                target = child;
                break;
            }
        }
        target->setFocus();
        QTest::keyClick(target, Qt::Key_F1);
        EXPECT_TRUE(waitFor(
            [&] {
                return ManualWindow::current() != nullptr &&
                       ManualWindow::current()->currentPage() == c.chapter;
            },
            [&] { return describe(ManualWindow::current()); }));
        delete widget.data();
    }
}

namespace {

/// A main window with the collection "Pets API" (one folder, `pets`) open from `tmp`.
struct PetsWindow {
    explicit PetsWindow(const QTemporaryDir& tmp)
        : paths{.configDir = pathOf(tmp.path() + "/config"),
                .dataDir = pathOf(tmp.path() + "/data")},
          settings(tmp.path() + "/settings.ini", QSettings::IniFormat), window(paths, &settings) {
        window.show();
        const QString dir = tmp.path() + "/pets";
        core::Collection collection;
        collection.name = "Pets API";
        if (core::addFolder(collection, {}, "Pets").has_value() &&
            mr::storage::createCollection(pathOf(dir), collection.name).ok &&
            mr::storage::saveCollection(pathOf(dir), collection).ok) {
            session = window.openCollection(dir);
        }
    }
    mr::ui::AppPaths paths;
    QSettings settings;
    MainWindow window;
    mr::ui::CollectionSession* session = nullptr;
};

} // namespace

TEST(ManualUi, FollowedModalStaysUncovered) {
    const ScreenArea area(QRect(0, 0, 2800, 1400));
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PetsWindow pets(tmp);
    ASSERT_NE(pets.session, nullptr);
    FIND(reference, QAction, pets.window, "actionScriptingReference");
    reference->trigger();
    QPointer<ManualWindow> manual = ManualWindow::current();
    ASSERT_NE(manual, nullptr);
    ASSERT_TRUE(waitFor([&] { return manual->isVisible(); }, [&] { return describe(manual); }));
    const QWidget* ownerBefore = manual->parentWidget();
    manual->setGeometry(500, 300, 960, 680);
    const QRect before = manual->geometry();

    auto dialog = std::make_unique<mr::ui::PropertiesDialog>(
        pets.session, mr::core::ItemPath{"pets"}, &pets.window);
    dialog->setWindowModality(Qt::ApplicationModal);
    dialog->setGeometry(700, 400, 500, 400); // under the middle of the manual
    ShowCounter counter;
    manual->installEventFilter(&counter);
    dialog->show();
    ASSERT_FALSE(manual.isNull());
    EXPECT_EQ(manual->parentWidget(), dialog.get());
    EXPECT_TRUE(manual->isVisible());
    EXPECT_EQ(counter.shows, 1); // moved once, no flicker
    EXPECT_FALSE(manual->frameGeometry().intersects(dialog->frameGeometry()))
        << manual->frameGeometry().x() << "," << manual->frameGeometry().width();
    // Beside the dialog on the side with more room (right: over 1,200 px against 700), full size.
    EXPECT_EQ(manual->frameGeometry().left(), dialog->frameGeometry().right() + 1);
    EXPECT_EQ(manual->width(), 960);
    EXPECT_TRUE(QRect(0, 0, 2800, 1400).contains(manual->frameGeometry()));
    // Still usable without F1.
    FIND(search, QLineEdit, *manual, "manualSearch");
    search->setFocus();
    for (const char c : std::string("host")) {
        QTest::keyClick(manual->windowHandle(), c);
    }
    EXPECT_EQ(search->text(), QStringLiteral("host"));
    manual->removeEventFilter(&counter);
    // Back where it was when the dialog goes.
    dialog->reject();
    EXPECT_EQ(manual->parentWidget(), ownerBefore);
    EXPECT_EQ(manual->geometry(), before);
}

TEST(ManualUi, FollowedModalNarrowsOrStaysBehind) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PetsWindow pets(tmp);
    ASSERT_NE(pets.session, nullptr);
    FIND(reference, QAction, pets.window, "actionScriptingReference");
    reference->trigger();
    QPointer<ManualWindow> manual = ManualWindow::current();
    ASSERT_NE(manual, nullptr);
    ASSERT_TRUE(waitFor([&] { return manual->isVisible(); }, [&] { return describe(manual); }));
    const QWidget* ownerBefore = manual->parentWidget();
    {
        // 450 px left of the dialog: too narrow for the whole manual, wide enough for 360.
        const ScreenArea area(QRect(0, 0, 1400, 900));
        manual->setGeometry(100, 100, 960, 680);
        auto dialog = std::make_unique<mr::ui::PropertiesDialog>(
            pets.session, mr::core::ItemPath{"pets"}, &pets.window);
        dialog->setWindowModality(Qt::ApplicationModal);
        dialog->setGeometry(450, 100, 900, 600);
        dialog->show();
        EXPECT_EQ(manual->parentWidget(), dialog.get());
        EXPECT_FALSE(manual->frameGeometry().intersects(dialog->frameGeometry()));
        // Narrowed to the room left of the dialog (less its frame, when it is not mapped yet).
        EXPECT_GE(manual->frameGeometry().width(), mr::ui::detail::kMinAsideWidth);
        EXPECT_LE(manual->frameGeometry().width(), 450);
        dialog->reject();
    }
    {
        // No room on any side: the manual stays where it was (blocked) and leaves the dialog on
        // top.
        const ScreenArea area(QRect(0, 0, 1000, 700));
        manual->setGeometry(20, 20, 960, 680);
        auto dialog = std::make_unique<mr::ui::PropertiesDialog>(
            pets.session, mr::core::ItemPath{"pets"}, &pets.window);
        dialog->setWindowModality(Qt::ApplicationModal);
        dialog->setGeometry(100, 100, 800, 500);
        dialog->show();
        EXPECT_EQ(manual->parentWidget(), ownerBefore);
        EXPECT_TRUE(manual->isVisible());
        dialog->reject();
    }
}

TEST(ManualUi, PlaceAsideRules) {
    using mr::ui::detail::placeAside;
    const QRect screen(0, 0, 2000, 1000);
    // No overlap: unchanged.
    EXPECT_EQ(placeAside(QRect(0, 0, 400, 300), QRect(500, 500, 200, 200), screen),
              QRect(0, 0, 400, 300));
    // Right has more room.
    EXPECT_EQ(placeAside(QRect(300, 100, 900, 600), QRect(400, 200, 400, 300), screen),
              QRect(800, 100, 900, 600));
    // Left has more room.
    EXPECT_EQ(placeAside(QRect(1000, 100, 900, 600), QRect(1200, 200, 400, 300), screen),
              QRect(300, 100, 900, 600));
    // Neither side fits the width: narrowed to the larger room.
    EXPECT_EQ(placeAside(QRect(0, 0, 900, 600), QRect(500, 0, 1000, 500), screen),
              QRect(0, 0, 500, 600));
    // Sides narrower than 360 px: the band below the dialog.
    EXPECT_EQ(placeAside(QRect(0, 0, 900, 600), QRect(300, 0, 1400, 500), screen),
              QRect(0, 500, 900, 500));
    // No room anywhere.
    EXPECT_EQ(placeAside(QRect(0, 0, 900, 600), QRect(300, 200, 1400, 700), screen), std::nullopt);
}

TEST(ManualUi, InnerModalWithRoomDoesNotLeaveTheManualOverTheOuter) {
    MainWindow window;
    window.show();
    FIND(reference, QAction, window, "actionScriptingReference");
    reference->trigger();
    QPointer<ManualWindow> manual = ManualWindow::current();
    ASSERT_NE(manual, nullptr);
    ASSERT_TRUE(waitFor([&] { return manual->isVisible(); }, [&] { return describe(manual); }));
    const QWidget* ownerBefore = manual->parentWidget();
    const ScreenArea area(QRect(0, 0, 1000, 700));
    manual->setGeometry(20, 20, 960, 680);
    const QRect before = manual->geometry();

    // Outer dialog A: no room beside, above or below it, so the manual stays behind it.
    QDialog outer(&window);
    outer.setWindowModality(Qt::ApplicationModal);
    outer.setGeometry(100, 100, 800, 500);
    outer.show();
    ASSERT_EQ(manual->parentWidget(), ownerBefore);
    // Inner dialog B, small: the manual follows it, beside it.
    QDialog inner(&outer);
    inner.setWindowModality(Qt::ApplicationModal);
    inner.setGeometry(650, 250, 300, 200);
    inner.show();
    ASSERT_EQ(manual->parentWidget(), &inner);
    EXPECT_FALSE(manual->frameGeometry().intersects(inner.frameGeometry()));

    // B closes: A still has no room, so the manual goes home (behind A, blocked) rather than
    // becoming A's owned window, which would sit above A and cover it.
    inner.reject();
    ASSERT_FALSE(manual.isNull());
    EXPECT_EQ(manual->parentWidget(), ownerBefore);
    EXPECT_NE(manual->parentWidget(), &outer);
    EXPECT_EQ(manual->geometry(), before);
    EXPECT_TRUE(manual->isVisible());
    outer.reject();
    EXPECT_EQ(manual->parentWidget(), ownerBefore);
}

TEST(ManualUi, MaximizedManualIsMaximizedAgainAfterTheModal) {
    MainWindow window;
    window.show();
    FIND(reference, QAction, window, "actionScriptingReference");
    reference->trigger();
    QPointer<ManualWindow> manual = ManualWindow::current();
    ASSERT_NE(manual, nullptr);
    ASSERT_TRUE(waitFor([&] { return manual->isVisible(); }, [&] { return describe(manual); }));
    const ScreenArea area(QRect(0, 0, 2800, 1400));
    manual->showMaximized();
    ASSERT_TRUE(waitFor([&] { return manual->isMaximized(); }, [&] { return describe(manual); }));
    QDialog dialog(&window);
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setGeometry(manual->frameGeometry().center().x() - 150,
                       manual->frameGeometry().center().y() - 100, 300, 200);
    dialog.show();
    ASSERT_EQ(manual->parentWidget(), &dialog);
    EXPECT_FALSE(manual->isMaximized());
    EXPECT_FALSE(manual->frameGeometry().intersects(dialog.frameGeometry()));
    dialog.reject();
    EXPECT_TRUE(waitFor([&] { return manual->isMaximized(); }, [&] { return describe(manual); }));
}

namespace {

/// Records, in order, the show events of the manual and the z-order changes (raise) and
/// geometry changes of the windows it watches.
class OrderRecorder : public QObject {
  public:
    using QObject::QObject;
    QStringList seen; ///< `<objectName>:<Show|Raise|Move|Resize>`, in order.

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        const char* what = nullptr;
        switch (event->type()) {
        case QEvent::Show:
            what = "Show";
            break;
        case QEvent::ZOrderChange:
            what = "Raise";
            break;
        case QEvent::Move:
            what = "Move";
            break;
        default:
            break;
        }
        if (what != nullptr) {
            seen << watched->objectName() + QLatin1Char(':') + QLatin1String(what);
        }
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

TEST(ManualUi, GoingHomeUnderAnOpenDialogRaisesTheDialog) {
    MainWindow window;
    window.show();
    FIND(reference, QAction, window, "actionScriptingReference");
    reference->trigger();
    QPointer<ManualWindow> manual = ManualWindow::current();
    ASSERT_NE(manual, nullptr);
    ASSERT_TRUE(waitFor([&] { return manual->isVisible(); }, [&] { return describe(manual); }));
    const ScreenArea area(QRect(0, 0, 1000, 700));
    manual->setGeometry(20, 20, 960, 680);
    const QRect before = manual->geometry();

    QDialog outer(&window);
    outer.setObjectName("outer");
    outer.setWindowModality(Qt::ApplicationModal);
    outer.setGeometry(100, 100, 800, 500);
    outer.show(); // no room: the manual stays home, behind it
    QDialog inner(&outer);
    inner.setWindowModality(Qt::ApplicationModal);
    inner.setGeometry(650, 250, 300, 200);
    inner.show(); // room: the manual follows it, beside it
    ASSERT_EQ(manual->parentWidget(), &inner);

    OrderRecorder order;
    manual->installEventFilter(&order);
    outer.installEventFilter(&order);
    inner.reject();
    manual->removeEventFilter(&order);
    outer.removeEventFilter(&order);
    const QString all = order.seen.join(QLatin1Char(' '));
    // The manual went home (re-shown as the main window's window, which the system puts on top)
    // and the dialog still open was raised after that, so the manual does not cover it.
    const auto lastShow = order.seen.lastIndexOf(QStringLiteral("manualWindow:Show"));
    ASSERT_GE(lastShow, 0) << all.toStdString();
    EXPECT_GT(order.seen.lastIndexOf(QStringLiteral("outer:Raise")), lastShow) << all.toStdString();
    // Shown at its home place at once: no move after the show.
    EXPECT_EQ(order.seen.indexOf(QStringLiteral("manualWindow:Move"), lastShow), -1)
        << all.toStdString();
    EXPECT_EQ(manual->geometry(), before);
    EXPECT_EQ(QApplication::activeModalWidget(), &outer);
    outer.reject();
}
