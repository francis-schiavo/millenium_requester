// The keyboard shortcuts chapter lists exactly the shortcuts the app defines.
//
// What this test sees: every QAction (all its keys) and QShortcut under a default MainWindow (with
// its request editor, tree and menus) and a ManualWindow, and the keys actions only show after a
// tab in their text. What it cannot see: windows and dialogs made on demand (runner, environment
// editor, Preferences, import/export, cookies), actions built only when a context menu opens, and
// keys handled in keyPressEvent or event filters. The handled keys the chapter lists are in
// `kHandledKeys`; the test presses each one and checks it works, so removing one from the app
// fails here. A new handled key must be added there by hand.
#include "manual_library.h"
#include "manual_window.h"
#include "mr/scripting/script.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "test_results_view.h"

#include <QAction>
#include <QClipboard>
#include <QGuiApplication>
#include <QKeySequence>
#include <QLineEdit>
#include <QSet>
#include <QShortcut>
#include <QStringList>
#include <QTreeWidget>
#include <QWidget>
#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <qt_wait.h>

namespace {

using mr::ui::MainWindow;
using mr::ui::ManualWindow;
using mr::ui::detail::ManualLibrary;

/// Standard keys the app uses, with the text the chapter gives them (as Linux and Windows show
/// them). They differ by platform (Cmd+[ for Back on macOS), so the app's keys are compared by
/// which standard key they are.
struct StandardKeyText {
    QKeySequence::StandardKey key;
    const char* text;
};
constexpr std::array kStandardKeys = {
    StandardKeyText{.key = QKeySequence::Back, .text = "Alt+Left"},
    StandardKeyText{.key = QKeySequence::Forward, .text = "Alt+Right"},
};

#ifdef Q_OS_MACOS
/// Keys the app binds differently on macOS, with the text the chapter gives them: the request tabs
/// cycle with the Control key (`Qt::META` there), since the system takes Cmd+Tab.
struct MacKeyText {
    QKeyCombination key;
    const char* text;
};
const std::array kMacKeys = {
    MacKeyText{.key = Qt::META | Qt::Key_Tab, .text = "Ctrl+Tab"},
    MacKeyText{.key = Qt::META | Qt::SHIFT | Qt::Key_Tab, .text = "Ctrl+Shift+Tab"},
};
#endif

/// Keys the app handles in a key event handler rather than with an action or a shortcut, so they
/// cannot be collected from the widgets; the test presses each one.
constexpr std::array<const char*, 2> kHandledKeys = {
    "Ctrl+Space", // variable_completer.cpp, isCtrlSpace: completes {{variable}} names
    "Ctrl+C",     // test_results_view.cpp, ConsoleView::keyPressEvent (QKeySequence::Copy)
};

QString portable(const QKeySequence& sequence) {
    return sequence.toString(QKeySequence::PortableText);
}

/// The chapter's texts for a shortcut with `keys`: the standard key's text when `keys` are the
/// bindings of a standard key, else every key in portable text.
QStringList textsOf(const QList<QKeySequence>& keys) {
    for (const auto& standard : kStandardKeys) {
        if (keys == QKeySequence::keyBindings(standard.key)) {
            return {QString::fromLatin1(standard.text)};
        }
    }
    QStringList texts;
    for (const QKeySequence& key : keys) {
#ifdef Q_OS_MACOS
        const auto mac = std::ranges::find_if(
            kMacKeys, [&](const MacKeyText& entry) { return key == QKeySequence(entry.key); });
        if (mac != kMacKeys.end()) {
            texts << QString::fromLatin1(mac->text);
            continue;
        }
#endif
        texts << portable(key);
    }
    return texts;
}

/// Every shortcut of the actions and shortcut objects under `root`: `QAction::shortcuts()`, the
/// keys an action only shows after a tab in its text (`Rename...\tF2`) and `QShortcut::keys()`.
void collect(const QObject& root, QSet<QString>& out) {
    for (const QAction* action : root.findChildren<QAction*>()) {
        for (const QString& text : textsOf(action->shortcuts())) {
            out << text;
        }
        const qsizetype tab = action->text().indexOf(QLatin1Char('\t'));
        if (tab >= 0) {
            out << portable(
                QKeySequence::fromString(action->text().mid(tab + 1), QKeySequence::PortableText));
        }
    }
    for (const QShortcut* shortcut : root.findChildren<QShortcut*>()) {
        for (const QString& text : textsOf(shortcut->keys())) {
            out << text;
        }
    }
}

} // namespace

TEST(ManualShortcuts, TableMatchesApp) {
    // The mapping above is what these platforms really bind.
#ifndef Q_OS_MACOS
    for (const auto& standard : kStandardKeys) {
        EXPECT_EQ(portable(QKeySequence::keyBindings(standard.key).value(0)),
                  QString::fromLatin1(standard.text));
    }
#endif

    QSet<QString> app;
    MainWindow window; // opens with one request tab: its editor's shortcuts count too
    window.show();
    FIND(tabs, mr::ui::RequestTabs, window, "requestTabs");
    ASSERT_NE(tabs->currentEditor(), nullptr);
    collect(window, app);
    ManualWindow manual(ManualLibrary::instance());
    collect(manual, app);
    // The handled keys work: Ctrl+Space inside an unfinished {{ opens the completion list, and
    // Ctrl+C in the console copies its lines.
    window.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
    FIND(url, QLineEdit, *tabs->currentEditor(), "urlEdit");
    url->setFocus();
    url->setText(QStringLiteral("{{"));
    url->setCursorPosition(2);
    QTest::keyClick(url, Qt::Key_Space, Qt::ControlModifier);
    EXPECT_TRUE(waitFor(
        [&] {
            const auto* popup = url->findChild<QTreeWidget*>("variableCompletions");
            return popup != nullptr && popup->isVisible();
        },
        [] { return QStringLiteral("no completion list after Ctrl+Space"); }));
    FIND(console, mr::ui::ConsoleView, *tabs->currentEditor(), "consoleView");
    console->setLines({mr::scripting::ConsoleLine{
        .level = mr::scripting::LogLevel::Log, .text = "console line", .origin = ""}});
    QGuiApplication::clipboard()->setText(QStringLiteral("before"));
    QTest::keyClick(console, Qt::Key_C, Qt::ControlModifier);
    EXPECT_EQ(QGuiApplication::clipboard()->text(), QStringLiteral("console line"));
    for (const char* key : kHandledKeys) {
        app << QString::fromLatin1(key);
    }
    app.remove(QString());

    const auto* page = ManualLibrary::instance().page(QStringLiteral("11-keyboard-shortcuts.md"));
    ASSERT_NE(page, nullptr);
    QSet<QString> chapter;
    for (const QString& raw : page->markdown.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (!line.startsWith(QLatin1Char('|')) || line.startsWith(QStringLiteral("|---")) ||
            line.startsWith(QStringLiteral("| Keys |"))) {
            continue;
        }
        const QStringList cells = line.split(QLatin1Char('|'));
        ASSERT_GE(cells.size(), 4) << raw.toStdString(); // "", keys, what, ""
        const QString cell = cells[1].trimmed();
        ASSERT_TRUE(cell.size() > 2 && cell.startsWith(QLatin1Char('`')) &&
                    cell.endsWith(QLatin1Char('`')) && cell.count(QLatin1Char('`')) == 2)
            << "one `key` per row: " << raw.toStdString();
        const QString keys = cell.mid(1, cell.size() - 2);
        // A typo does not survive the round trip through QKeySequence.
        EXPECT_EQ(portable(QKeySequence::fromString(keys, QKeySequence::PortableText)), keys)
            << raw.toStdString();
        chapter << keys;
    }

    QStringList missing; // in the app, not in the chapter
    for (const QString& key : app) {
        if (!chapter.contains(key)) {
            missing << key;
        }
    }
    QStringList extra; // in the chapter, not in the app
    for (const QString& key : chapter) {
        if (!app.contains(key)) {
            extra << key;
        }
    }
    missing.sort();
    extra.sort();
    EXPECT_TRUE(missing.isEmpty()) << "not in the chapter: " << missing.join(", ").toStdString();
    EXPECT_TRUE(extra.isEmpty()) << "not in the app: " << extra.join(", ").toStdString();
    EXPECT_FALSE(chapter.isEmpty());
}
