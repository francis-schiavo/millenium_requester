// Writes the screenshots of the manual (docs/manual/images/). Not a check: it is disabled and runs
// only on request, so CI never runs it:
//
//   MR_WRITE_SCREENSHOTS=1 ./build/dev/tests/mr_ui_tests --gtest_also_run_disabled_tests
//       --gtest_filter=ManualScreenshots.*   (one command line)
//
// It opens the bundled sample collection (a copy in a temporary folder, so no path of this machine
// shows) in the win2000 skin at 1024×700, sends two samples to the mock server on 127.0.0.1 and
// grabs the main window, a request with its response, the collection tree and the Tests tab.
#include "collection_wiring.h"
#include "mr/core/collection.h"
#include "mr/http/mock_server.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/skin.h"
#include "sample_copy.h"

#include <QAction>
#include <QApplication>
#include <QFileInfo>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <filesystem>
#include <gtest/gtest.h>
#include <qt_wait.h>
#include <string>

namespace {

namespace core = mr::core;
using mr::ui::CollectionWiring;
using mr::ui::RequestEditor;

/// The most bytes one screenshot may take.
constexpr qint64 kMaxImageBytes = 300 * 1024;

std::filesystem::path pathOf(const QString& text) { return {text.toStdU16String()}; }

/// Writes `widget` as `docs/manual/images/<name>` and checks its size.
void writeShot(QWidget* widget, const char* name) {
    const QString path = QStringLiteral(MR_MANUAL_IMAGES "/") + QString::fromLatin1(name);
    const QPixmap pixmap = widget->grab();
    ASSERT_FALSE(pixmap.isNull()) << name;
    ASSERT_TRUE(pixmap.save(path, "PNG", 9)) << path.toStdString();
    EXPECT_LT(QFileInfo(path).size(), kMaxImageBytes) << name;
}

/// Opens the request at `path` of `session` in a tab and sends it; waits for the response.
RequestEditor* sendSample(mr::ui::RequestTabs* tabs, mr::ui::CollectionSession* session,
                          const QString& dir, const core::ItemPath& path) {
    const core::RequestItem* item = core::findRequest(session->collection(), path);
    EXPECT_NE(item, nullptr);
    if (item == nullptr) {
        return nullptr;
    }
    RequestEditor* editor = tabs->openItem(CollectionWiring::key(dir), path, *item);
    auto* send = editor->findChild<QPushButton*>("sendButton");
    EXPECT_NE(send, nullptr);
    if (send == nullptr) {
        return nullptr;
    }
    auto* response = editor->findChild<mr::ui::CodeEditor*>("responseEditor");
    EXPECT_NE(response, nullptr);
    if (response == nullptr) {
        return nullptr;
    }
    QTest::mouseClick(send, Qt::LeftButton);
    EXPECT_TRUE(
        waitFor([&] { return send->text() == "Send" && !response->toPlainText().isEmpty(); },
                [&] { return send->text(); }, 10000));
    return editor;
}

/// Applies the first built-in skin (the default) again when it goes, however the test ends.
struct SkinReset {
    SkinReset() = default;
    ~SkinReset() { mr::ui::applySkin(*qApp, mr::ui::builtInSkins().front()); }
    SkinReset(const SkinReset&) = delete;
    SkinReset& operator=(const SkinReset&) = delete;
    SkinReset(SkinReset&&) = delete;
    SkinReset& operator=(SkinReset&&) = delete;
};

} // namespace

TEST(ManualScreenshots, DISABLED_Generate) {
    if (qEnvironmentVariable("MR_WRITE_SCREENSHOTS") != QStringLiteral("1")) {
        GTEST_SKIP() << "set MR_WRITE_SCREENSHOTS=1 to write the manual's screenshots";
    }
    const auto skins = mr::ui::builtInSkins();
    const mr::ui::Skin* win2000 = mr::ui::findSkin(skins, QStringLiteral("win2000"));
    ASSERT_NE(win2000, nullptr);
    const SkinReset reset;
    mr::ui::applySkin(*qApp, *win2000);

    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                                 .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/settings.ini", QSettings::IniFormat);
    mr::ui::MainWindow window(paths, &settings);
    window.resize(1024, 700);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    FIND(tabs, mr::ui::RequestTabs, window, "requestTabs");
    // The empty scratch tab the window opens with is of no use in a picture.
    const QPointer<RequestEditor> scratch = tabs->currentEditor();

    // File › Open Sample Collection into a folder named like the default.
    const QString dir = tmp.path() + "/samples";
    mr::ui::detail::setSampleFolderChooser([&dir](QWidget*) { return dir; });
    FIND(open, QAction, window, "actionOpenSampleCollection");
    open->trigger();
    ASSERT_TRUE(
        waitFor([&] { return open->isEnabled(); }, [] { return QString("copying"); }, 30000));
    mr::ui::detail::setSampleFolderChooser({});
    auto* tree = window.findChild<mr::ui::CollectionTree*>();
    ASSERT_NE(tree, nullptr);
    mr::ui::CollectionSession* session = tree->currentSession();
    ASSERT_NE(session, nullptr);

    mr::http::MockServer mock;
    const auto started = mock.start(0);
    ASSERT_TRUE(started.ok) << started.error;
    ASSERT_TRUE(session->setCurrentValue(std::string("mock-server"), "base_url",
                                         "http://127.0.0.1:" + std::to_string(mock.port())));

    RequestEditor* script =
        sendSample(tabs, session, dir, {"5-variables-and-scripts", "create-pet"});
    ASSERT_NE(script, nullptr);
    RequestEditor* basic = sendSample(tabs, session, dir, {"1-basics", "get-json"});
    ASSERT_NE(basic, nullptr);
    if (!scratch.isNull() && scratch != script && scratch != basic) {
        tabs->closeEditor(scratch);
    }
    tabs->setCurrentWidget(basic);

    // The tree with the first two folders open and the request selected.
    QTreeWidget* treeView = tree;
    treeView->collapseAll();
    QTreeWidgetItem* root = treeView->topLevelItem(0);
    ASSERT_NE(root, nullptr);
    root->setExpanded(true);
    for (int i = 0; i < root->childCount() && i < 2; ++i) {
        root->child(i)->setExpanded(true);
    }
    QCoreApplication::processEvents();

    writeShot(&window, "main-window.png");
    writeShot(basic, "request-and-response.png");
    writeShot(tree, "collection-tree.png");

    tabs->setCurrentWidget(script);
    FIND(parts, QTabWidget, *script, "requestPartTabs");
    for (int i = 0; i < parts->count(); ++i) {
        if (parts->tabText(i).remove(QLatin1Char('&')) == QStringLiteral("Tests")) {
            parts->setCurrentIndex(i);
        }
    }
    QCoreApplication::processEvents();
    writeShot(script, "scripting-tests-tab.png");
}
