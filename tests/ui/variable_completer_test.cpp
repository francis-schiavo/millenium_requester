#include "collection_wiring.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "variable_completer.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QLineEdit>
#include <QMap>
#include <QPlainTextEdit>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCursor>
#include <QTreeWidget>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionWiring;
using mr::ui::completionInsertion;
using mr::ui::completionPreview;
using mr::ui::completionStart;
using mr::ui::filterCompletions;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;

core::NamedVariable named(std::string name) {
    return core::NamedVariable{.name = std::move(name),
                               .source = {.value = "v", .scope = "Collection", .secret = false}};
}

std::vector<std::string> names(const std::vector<core::NamedVariable>& list) {
    std::vector<std::string> result;
    result.reserve(list.size());
    for (const auto& v : list) {
        result.push_back(v.name);
    }
    return result;
}

} // namespace

TEST(Completer, Start) {
    EXPECT_EQ(completionStart("x {{ba"), 4);
    EXPECT_EQ(completionStart("{{a}} {{"), 8);
    EXPECT_EQ(completionStart("{{"), 2);
    EXPECT_EQ(completionStart("{{a}}"), std::nullopt);
    EXPECT_EQ(completionStart("{{Ti"), 2); // a function name being typed
    EXPECT_EQ(completionStart("{{Timestamp("), std::nullopt);
    EXPECT_EQ(completionStart("{{a b"), std::nullopt);
    EXPECT_EQ(completionStart("{{categories:"), 2); // a namespaced name being typed
    EXPECT_EQ(completionStart("x {{categories:la"), 4);
    EXPECT_EQ(completionStart("abc"), std::nullopt);
    EXPECT_EQ(completionStart(""), std::nullopt);
}

TEST(Completer, Filter) {
    const std::vector<core::NamedVariable> all{named("api_key"), named("base_url"),
                                               named("url_base")};
    EXPECT_EQ(names(filterCompletions(all, "ba")),
              (std::vector<std::string>{"base_url", "url_base"}));
    EXPECT_EQ(names(filterCompletions(all, "")),
              (std::vector<std::string>{"api_key", "base_url", "url_base"}));
    EXPECT_EQ(names(filterCompletions(all, "zz")), std::vector<std::string>{});
    // Starts-with first, then contains, each alphabetical.
    const std::vector<core::NamedVariable> more{named("my_url"), named("url"), named("a_url"),
                                                named("url_2")};
    EXPECT_EQ(names(filterCompletions(more, "url")),
              (std::vector<std::string>{"url", "url_2", "a_url", "my_url"}));
}

TEST(Completer, FilterFunctions) {
    const auto namesOf = [](const std::vector<core::FunctionInfo>& list) {
        std::vector<std::string> result;
        for (const auto& f : list) {
            result.push_back(f.name);
        }
        return result;
    };
    EXPECT_EQ(namesOf(mr::ui::filterFunctionCompletions("")),
              (std::vector<std::string>{"Uuidv4", "ParentDir", "Timestamp"}));
    EXPECT_EQ(namesOf(mr::ui::filterFunctionCompletions("Ti")),
              std::vector<std::string>{"Timestamp"});
    EXPECT_EQ(namesOf(mr::ui::filterFunctionCompletions("Dir")),
              std::vector<std::string>{"ParentDir"});
    // A lower-case start is a variable name: no functions.
    EXPECT_TRUE(mr::ui::filterFunctionCompletions("ti").empty());
    EXPECT_TRUE(mr::ui::filterFunctionCompletions("Zz").empty());
}

TEST(Completer, Insertion) {
    EXPECT_EQ(completionInsertion("base_url", ""), "base_url}}");
    EXPECT_EQ(completionInsertion("base_url", "/path"), "base_url}}");
    EXPECT_EQ(completionInsertion("base_url", "}}/path"), "base_url");
    EXPECT_EQ(completionInsertion("base_url", "}x"), "base_url}}");
}

TEST(Completer, Preview) {
    const core::VariableSource secret{.value = "", .scope = "Globals", .secret = true};
    EXPECT_EQ(completionPreview(secret, false), "••••••");
    const core::VariableSource plain{.value = "http://x", .scope = "Collection", .secret = false};
    EXPECT_EQ(completionPreview(plain, false), "http://x");
    EXPECT_EQ(completionPreview(plain, true), "••••••");
    const core::VariableSource missing{.value = "", .scope = "", .secret = true};
    EXPECT_EQ(completionPreview(missing, false), "no value on this machine");
    const core::VariableSource longValue{
        .value = std::string(100, 'a'), .scope = "Collection", .secret = false};
    EXPECT_EQ(completionPreview(longValue, false), QString(60, 'a') + "…");
    const core::VariableSource twoLines{
        .value = "first\nsecond", .scope = "Collection", .secret = false};
    EXPECT_EQ(completionPreview(twoLines, false), "first…");
    const core::VariableSource exact{
        .value = std::string(60, 'b'), .scope = "Collection", .secret = false};
    EXPECT_EQ(completionPreview(exact, false), QString(60, 'b'));
}

namespace {

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

core::Variable var(std::string name, std::string value, bool secret = false) {
    return core::Variable{.name = std::move(name), .value = std::move(value), .secret = secret};
}

class CompleterUi : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        window->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window.get()));
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
        session = window->createCollection(tmp.path() + "/pets", "pets");
        ASSERT_NE(session, nullptr);
        const auto path = session->addRequest({}, "One");
        ASSERT_TRUE(path.has_value());
        requestPath = *path;
        const core::RequestItem* item = core::findRequest(session->collection(), *path);
        editor = tabs->openItem(CollectionWiring::key(tmp.path() + "/pets"), *path, *item);
        ASSERT_NE(editor, nullptr);
        urlEdit = editor->findChild<QLineEdit*>("urlEdit");
        ASSERT_NE(urlEdit, nullptr);
        bodyEditor = editor->findChild<QPlainTextEdit*>("bodyEditor");
        ASSERT_NE(bodyEditor, nullptr);
    }

    void addVariables() {
        const auto slug = session->addEnvironment("Local");
        ASSERT_TRUE(slug.has_value());
        ASSERT_TRUE(session->updateEnvironmentVariables(
            *slug, {var("base_url", "http://127.0.0.1:1"), var("bearer", "", true)}));
        ASSERT_TRUE(session->setCurrentValue(*slug, "bearer", std::string("s3cr3t")));
        ASSERT_TRUE(session->updateCollectionVariables({var("base_path", "/v1")}));
        ASSERT_TRUE(session->setActiveEnvironment(*slug));
        ASSERT_TRUE(session->flush());
    }

    [[nodiscard]] QTreeWidget* urlPopup() const {
        return urlEdit->findChild<QTreeWidget*>("variableCompletions");
    }

    [[nodiscard]] QTreeWidget* bodyPopup() const {
        return bodyEditor->findChild<QTreeWidget*>("variableCompletions");
    }

    static bool shown(const QTreeWidget* popup) { return popup != nullptr && popup->isVisible(); }

    static QString rowsOf(const QTreeWidget* popup) {
        if (popup == nullptr) {
            return "no popup";
        }
        QStringList rows;
        for (int i = 0; i < popup->topLevelItemCount(); ++i) {
            rows << popup->topLevelItem(i)->text(0);
        }
        return QString("visible=%1 rows=%2").arg(popup->isVisible()).arg(rows.join(","));
    }

    void focusUrl() {
        urlEdit->setFocus();
        urlEdit->setText(QString());
    }

    /// Every file of the collection except the request files, with its bytes.
    [[nodiscard]] QMap<QString, QByteArray> nonRequestFiles() const {
        QMap<QString, QByteArray> files;
        QDirIterator it(tmp.path() + "/pets", QDir::Files | QDir::Hidden,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = it.next();
            if (file.endsWith(".request.yaml")) {
                continue;
            }
            QFile f(file);
            if (f.open(QIODevice::ReadOnly)) {
                files.insert(file, f.readAll());
            }
        }
        return files;
    }

    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionSession* session = nullptr;
    RequestEditor* editor = nullptr;
    QLineEdit* urlEdit = nullptr;
    QPlainTextEdit* bodyEditor = nullptr;
    core::ItemPath requestPath;
};

} // namespace

TEST_F(CompleterUi, UrlTypingBracesOpensPopup) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    // Three variables, then the three functions.
    ASSERT_EQ(popup->topLevelItemCount(), 6) << rowsOf(popup).toStdString();
    EXPECT_EQ(popup->headerItem()->text(0), "Name");
    EXPECT_EQ(popup->headerItem()->text(1), "Scope");
    EXPECT_EQ(popup->headerItem()->text(2), "Value");
    bool sawBearer = false;
    for (int i = 0; i < popup->topLevelItemCount(); ++i) {
        const QTreeWidgetItem* row = popup->topLevelItem(i);
        if (row->text(0) == "bearer") {
            sawBearer = true;
            EXPECT_EQ(row->text(2), "••••••");
            EXPECT_EQ(row->text(1), "Environment: Local");
        }
        for (int c = 0; c < 3; ++c) {
            EXPECT_FALSE(row->text(c).contains("s3cr3t"));
            EXPECT_FALSE(row->data(c, Qt::AccessibleTextRole).toString().contains("s3cr3t"));
            EXPECT_FALSE(row->toolTip(c).contains("s3cr3t"));
        }
    }
    EXPECT_TRUE(sawBearer);
    // The field keeps the keyboard.
    EXPECT_TRUE(urlEdit->hasFocus());
}

TEST_F(CompleterUi, TypingNarrowsAndEnterInserts) {
    addVariables();
    focusUrl();
    const QMap<QString, QByteArray> before = nonRequestFiles();
    QTest::keyClicks(urlEdit, "{{ba");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 2; },
                        [&] { return rowsOf(popup); }));
    EXPECT_EQ(popup->topLevelItem(0)->text(0), "base_path");
    EXPECT_EQ(popup->topLevelItem(1)->text(0), "base_url");
    QTest::keyClick(urlEdit, Qt::Key_Down);
    QTest::keyClick(urlEdit, Qt::Key_Return);
    EXPECT_EQ(urlEdit->text(), "{{base_url}}");
    EXPECT_FALSE(shown(popup));
    ASSERT_TRUE(session->flush());
    EXPECT_EQ(nonRequestFiles(), before);
}

TEST_F(CompleterUi, NoDuplicateClosingBraces) {
    addVariables();
    focusUrl();
    urlEdit->setText("{{}}");
    urlEdit->setCursorPosition(2);
    EXPECT_FALSE(shown(urlPopup()));
    QTest::keyClick(urlEdit, Qt::Key_Space, Qt::ControlModifier);
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QTest::keyClick(urlEdit, Qt::Key_Down);
    QTest::keyClick(urlEdit, Qt::Key_Return);
    EXPECT_EQ(urlEdit->text(), "{{base_url}}");
    EXPECT_EQ(urlEdit->cursorPosition(), 12);
}

TEST_F(CompleterUi, TabAcceptsAndKeepsFocus) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{base_p");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QTest::keyClick(urlEdit, Qt::Key_Tab);
    EXPECT_EQ(urlEdit->text(), "{{base_path}}");
    EXPECT_TRUE(urlEdit->hasFocus());
}

TEST_F(CompleterUi, EscClosesAndOtherCharacterCloses) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QTest::keyClick(urlEdit, Qt::Key_Escape);
    EXPECT_FALSE(shown(popup));
    EXPECT_EQ(urlEdit->text(), "{{");
    QTest::keyClick(urlEdit, Qt::Key_Space, Qt::ControlModifier);
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QTest::keyClicks(urlEdit, "-");
    EXPECT_FALSE(shown(popup));
    EXPECT_EQ(urlEdit->text(), "{{-");
}

TEST_F(CompleterUi, ProgrammaticTextDoesNotOpenPopup) {
    addVariables();
    focusUrl();
    urlEdit->setText("{{");
    QTest::qWait(50);
    EXPECT_FALSE(shown(urlPopup()));
}

TEST_F(CompleterUi, PasteDoesNotOpenPopup) {
    addVariables();
    focusUrl();
    QApplication::clipboard()->setText("{{");
    QTest::keyClick(urlEdit, Qt::Key_V, Qt::ControlModifier);
    ASSERT_EQ(urlEdit->text(), "{{");
    QTest::qWait(50);
    EXPECT_FALSE(shown(urlPopup()));
    // The same in the body editor.
    bodyEditor->setFocus();
    QTest::keyClick(bodyEditor, Qt::Key_V, Qt::ControlModifier);
    ASSERT_EQ(bodyEditor->toPlainText(), "{{");
    QTest::qWait(50);
    EXPECT_FALSE(shown(bodyPopup()));
}

TEST_F(CompleterUi, AcceptIsOneUndoStep) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{ba");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QTest::keyClick(urlEdit, Qt::Key_Return);
    EXPECT_EQ(urlEdit->text(), "{{base_path}}");
    QTest::keyClick(urlEdit, Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(urlEdit->text(), "{{ba");
    EXPECT_FALSE(shown(popup));

    bodyEditor->setFocus();
    QTest::keyClicks(bodyEditor, "{{ba");
    QTreeWidget* bodyList = bodyPopup();
    ASSERT_TRUE(waitFor([&] { return shown(bodyList); }, [&] { return rowsOf(bodyList); }));
    QTest::keyClick(bodyEditor, Qt::Key_Return);
    EXPECT_EQ(bodyEditor->toPlainText(), "{{base_path}}");
    QTest::keyClick(bodyEditor, Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(bodyEditor->toPlainText(), "{{ba");
}

TEST_F(CompleterUi, BodyEditorCompletes) {
    addVariables();
    FIND(raw, QAbstractButton, *editor, "bodyKindRaw");
    raw->click();
    FIND(partTabs, QTabWidget, *editor, "requestPartTabs");
    partTabs->setCurrentIndex(2);
    bodyEditor->setPlainText("first line\n");
    bodyEditor->moveCursor(QTextCursor::End);
    bodyEditor->setFocus();
    QTest::keyClicks(bodyEditor, "x {{ba");
    QTreeWidget* popup = bodyPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 2; },
                        [&] { return rowsOf(popup); }));
    QTest::keyClick(bodyEditor, Qt::Key_Down);
    QTest::keyClick(bodyEditor, Qt::Key_Up);
    QTest::keyClick(bodyEditor, Qt::Key_Down);
    QTest::keyClick(bodyEditor, Qt::Key_Return);
    EXPECT_EQ(bodyEditor->toPlainText(), "first line\nx {{base_url}}");
    EXPECT_FALSE(shown(popup));
    EXPECT_TRUE(bodyEditor->hasFocus());
}

TEST_F(CompleterUi, ClickAccepts) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 6; },
                        [&] { return rowsOf(popup); }));
    ASSERT_EQ(popup->topLevelItem(1)->text(0), "base_url");
    // The Name cell: a long Value can make the row wider than the popup.
    const QRect rect = popup->visualRect(popup->model()->index(1, 0));
    QTest::mouseClick(popup->viewport(), Qt::LeftButton, {}, rect.center());
    EXPECT_EQ(urlEdit->text(), "{{base_url}}");
    EXPECT_FALSE(shown(popup));
    EXPECT_TRUE(urlEdit->hasFocus());
}

TEST_F(CompleterUi, BodyClickAccepts) {
    addVariables();
    FIND(raw, QAbstractButton, *editor, "bodyKindRaw");
    raw->click();
    FIND(partTabs, QTabWidget, *editor, "requestPartTabs");
    partTabs->setCurrentIndex(2);
    bodyEditor->setFocus();
    QTest::keyClicks(bodyEditor, "{{");
    QTreeWidget* popup = bodyPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 6; },
                        [&] { return rowsOf(popup); }));
    ASSERT_EQ(popup->topLevelItem(1)->text(0), "base_url");
    // The Name cell: a long Value can make the row wider than the popup.
    const QRect rect = popup->visualRect(popup->model()->index(1, 0));
    QTest::mouseClick(popup->viewport(), Qt::LeftButton, {}, rect.center());
    EXPECT_EQ(bodyEditor->toPlainText(), "{{base_url}}");
    EXPECT_FALSE(shown(popup));
    EXPECT_TRUE(bodyEditor->hasFocus());
}

TEST_F(CompleterUi, PopupOpensQuicklyInHugeBody) {
    addVariables();
    FIND(raw, QAbstractButton, *editor, "bodyKindRaw");
    raw->click();
    FIND(partTabs, QTabWidget, *editor, "requestPartTabs");
    partTabs->setCurrentIndex(2);
    QString big;
    big.reserve(3 * 1024 * 1024 + 100);
    const QString line = QString(99, 'x') + "\n";
    while (big.size() < 3 * 1024 * 1024) {
        big += line;
    }
    bodyEditor->setPlainText(big);
    bodyEditor->moveCursor(QTextCursor::End);
    bodyEditor->setFocus();
    QApplication::processEvents();
    QElapsedTimer timer;
    timer.start();
    QTest::keyClicks(bodyEditor, "{{");
    QTreeWidget* popup = bodyPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }, 1000));
    EXPECT_LT(timer.elapsed(), 1000);
}

TEST_F(CompleterUi, PopupClosesWhenItsTabCloses) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    tabs->closeEditor(editor);
    editor = nullptr;
    urlEdit = nullptr;
    QApplication::processEvents();
    QTest::qWait(20);
    for (QWidget* w : QApplication::topLevelWidgets()) {
        EXPECT_FALSE(w->objectName() == "variableCompletions" && w->isVisible());
    }

    // The same when the whole collection closes with a popup open in the body editor.
    const core::RequestItem* item = core::findRequest(session->collection(), requestPath);
    ASSERT_NE(item, nullptr);
    RequestEditor* again =
        tabs->openItem(CollectionWiring::key(tmp.path() + "/pets"), requestPath, *item);
    auto* body = again->findChild<QPlainTextEdit*>("bodyEditor");
    ASSERT_NE(body, nullptr);
    FIND(raw, QAbstractButton, *again, "bodyKindRaw");
    raw->click();
    FIND(partTabs, QTabWidget, *again, "requestPartTabs");
    partTabs->setCurrentIndex(2);
    body->setFocus();
    QTest::keyClicks(body, "{{");
    QTreeWidget* bodyList = body->findChild<QTreeWidget*>("variableCompletions");
    ASSERT_TRUE(waitFor([&] { return shown(bodyList); }, [&] { return rowsOf(bodyList); }));
    window->closeCollection(session);
    session = nullptr;
    QApplication::processEvents();
    QTest::qWait(20);
    for (QWidget* w : QApplication::topLevelWidgets()) {
        EXPECT_FALSE(w->objectName() == "variableCompletions" && w->isVisible());
    }
}

TEST_F(CompleterUi, PopupClosesWhenEnvironmentSwitches) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    // Picking another environment takes the focus from the field: the popup closes, and the
    // next one lists the new scope.
    auto* combo = window->findChild<QComboBox*>("environmentCombo");
    ASSERT_NE(combo, nullptr);
    combo->setFocus();
    combo->setCurrentIndex(combo->findText("No environment"));
    EXPECT_FALSE(shown(popup));
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    // The collection variable, then the three functions.
    ASSERT_EQ(popup->topLevelItemCount(), 4) << rowsOf(popup).toStdString();
    EXPECT_EQ(popup->topLevelItem(0)->text(0), "base_path");
}

TEST_F(CompleterUi, NoVariablesRow) {
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    ASSERT_EQ(popup->topLevelItemCount(), 4) << rowsOf(popup).toStdString();
    const QTreeWidgetItem* row = popup->topLevelItem(0);
    EXPECT_EQ(row->text(0), "No variables defined — add some in Environments");
    EXPECT_FALSE(row->flags().testFlag(Qt::ItemIsEnabled));
    // The functions follow and the first one is current.
    EXPECT_EQ(popup->topLevelItem(1)->text(0), "Uuidv4");
    EXPECT_EQ(popup->currentItem(), popup->topLevelItem(1));
}

TEST_F(CompleterUi, KeypadArrowsMoveAndCtrlKeypadEnterPassesThrough) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{ba");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 2; },
                        [&] { return rowsOf(popup); }));
    ASSERT_EQ(popup->currentItem(), popup->topLevelItem(0));
    QTest::keyClick(urlEdit, Qt::Key_Down, Qt::KeypadModifier);
    EXPECT_EQ(popup->currentItem(), popup->topLevelItem(1));
    QTest::keyClick(urlEdit, Qt::Key_Up, Qt::KeypadModifier);
    EXPECT_EQ(popup->currentItem(), popup->topLevelItem(0));
    QAction* send = nullptr;
    for (QAction* action : window->findChildren<QAction*>()) {
        if (action->text() == "&Send") {
            send = action;
        }
    }
    ASSERT_NE(send, nullptr);
    QSignalSpy sent(send, &QAction::triggered);
    QTest::keyClick(urlEdit, Qt::Key_Enter, Qt::ControlModifier | Qt::KeypadModifier);
    EXPECT_EQ(urlEdit->text(), "{{ba");
    EXPECT_FALSE(shown(popup));
    // Plain keypad Enter accepts.
    QTest::keyClick(urlEdit, Qt::Key_Space, Qt::ControlModifier);
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QTest::keyClick(urlEdit, Qt::Key_Enter, Qt::KeypadModifier);
    EXPECT_EQ(urlEdit->text(), "{{base_path}}");
}

TEST_F(CompleterUi, MissingSecretIsGreyed) {
    const auto slug = session->addEnvironment("Local");
    ASSERT_TRUE(slug.has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables(*slug, {var("token", "", true)}));
    ASSERT_TRUE(session->setActiveEnvironment(*slug));
    focusUrl();
    QTest::keyClicks(urlEdit, "{{to");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    ASSERT_EQ(popup->topLevelItemCount(), 1);
    EXPECT_EQ(popup->topLevelItem(0)->text(0), "token");
    EXPECT_EQ(popup->topLevelItem(0)->text(2), "no value on this machine");
    EXPECT_FALSE(popup->topLevelItem(0)->flags().testFlag(Qt::ItemIsEnabled));
    // Nothing to accept: Enter does nothing to the text, closes the popup and reaches the field
    // (it sends).
    QSignalSpy status(editor, &RequestEditor::statusMessage);
    QTest::keyClick(urlEdit, Qt::Key_Return);
    EXPECT_EQ(urlEdit->text(), "{{to");
    EXPECT_FALSE(shown(popup));
    QStringList messages;
    for (const QList<QVariant>& args : status) {
        messages << args.at(0).toString();
    }
    EXPECT_TRUE(messages.contains("Sending…")) << messages.join(" | ").toStdString();
}

TEST_F(CompleterUi, OffersFunctions) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    ASSERT_EQ(popup->topLevelItemCount(), 6) << rowsOf(popup).toStdString();
    // Variables first, then the functions, marked as such and with their descriptions.
    EXPECT_EQ(popup->topLevelItem(0)->text(0), "base_path");
    const std::vector<core::FunctionInfo>& functions = core::functionList();
    for (int i = 0; i < 3; ++i) {
        const QTreeWidgetItem* row = popup->topLevelItem(3 + i);
        const core::FunctionInfo& f = functions.at(static_cast<std::size_t>(i));
        EXPECT_EQ(row->text(0), QString::fromStdString(f.signature));
        EXPECT_EQ(row->text(1), "Function");
        EXPECT_EQ(row->text(2), QString::fromStdString(f.description));
        EXPECT_TRUE(row->flags().testFlag(Qt::ItemIsEnabled));
    }
    // An upper-case start narrows to the functions.
    QTest::keyClicks(urlEdit, "Ti");
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 1; },
                        [&] { return rowsOf(popup); }));
    EXPECT_EQ(popup->topLevelItem(0)->text(0), "Timestamp(\"format\")");
    QTest::keyClick(urlEdit, Qt::Key_Return);
    EXPECT_EQ(urlEdit->text(), "{{Timestamp(");
    EXPECT_EQ(urlEdit->cursorPosition(), 12);
    EXPECT_FALSE(shown(popup));
    // Typing the argument does not reopen it.
    QTest::keyClicks(urlEdit, "\"iso\")}}");
    EXPECT_EQ(urlEdit->text(), "{{Timestamp(\"iso\")}}");
    EXPECT_FALSE(shown(popup));

    // A function without arguments is closed like a variable.
    QTest::keyClicks(urlEdit, "/{{Uu");
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 1; },
                        [&] { return rowsOf(popup); }));
    QTest::keyClick(urlEdit, Qt::Key_Tab);
    EXPECT_EQ(urlEdit->text(), "{{Timestamp(\"iso\")}}/{{Uuidv4}}");
    EXPECT_EQ(urlEdit->cursorPosition(), urlEdit->text().size());

    // Snake_case typing lists variables only, as before.
    QTest::keyClicks(urlEdit, "/{{ba");
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 2; },
                        [&] { return rowsOf(popup); }));
    EXPECT_EQ(popup->topLevelItem(0)->text(0), "base_path");
    EXPECT_EQ(popup->topLevelItem(1)->text(0), "base_url");
}

TEST_F(CompleterUi, BodyPopupSitsUnderTheCaret) {
    addVariables();
    FIND(raw, QAbstractButton, *editor, "bodyKindRaw");
    raw->click();
    FIND(partTabs, QTabWidget, *editor, "requestPartTabs");
    partTabs->setCurrentIndex(2);
    bodyEditor->setPlainText("line 1\nline 2\n    ");
    bodyEditor->moveCursor(QTextCursor::End);
    bodyEditor->setFocus();
    QTest::keyClicks(bodyEditor, "{{");
    QTreeWidget* popup = bodyPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    // The caret is drawn in the viewport, right of the line numbers.
    const QRect caret = bodyEditor->cursorRect();
    const QPoint caretBelow = bodyEditor->viewport()->mapToGlobal(caret.bottomLeft());
    ASSERT_GT(bodyEditor->viewport()->mapTo(bodyEditor, QPoint(0, 0)).x(), 5)
        << "expected line numbers left of the viewport";
    // A small screen pushes the popup left so it fits; expect the same clamp.
    int expectedLeft = caretBelow.x();
    if (const QScreen* screen = QGuiApplication::screenAt(caretBelow); screen != nullptr) {
        const QRect area = screen->availableGeometry();
        expectedLeft = std::clamp(expectedLeft, area.left(),
                                  std::max(area.left(), area.right() - popup->width()));
    }
    EXPECT_LE(std::abs(popup->geometry().left() - expectedLeft), 3)
        << popup->geometry().left() << " vs " << expectedLeft;
    EXPECT_LE(std::abs(popup->geometry().top() - caretBelow.y()), 3)
        << popup->geometry().top() << " vs " << caretBelow.y();
}

TEST_F(CompleterUi, CtrlReturnSendsInsteadOfAccepting) {
    addVariables();
    focusUrl();
    QTest::keyClicks(urlEdit, "{{ba");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QAction* send = nullptr;
    for (QAction* action : window->findChildren<QAction*>()) {
        if (action->text() == "&Send") {
            send = action;
        }
    }
    ASSERT_NE(send, nullptr);
    QSignalSpy sent(send, &QAction::triggered);
    QTest::keyClick(urlEdit, Qt::Key_Return, Qt::ControlModifier);
    EXPECT_EQ(sent.count(), 1);
    EXPECT_EQ(urlEdit->text(), "{{ba");
    EXPECT_FALSE(shown(popup));
}

TEST_F(CompleterUi, CtrlTabSwitchesTabAndClosesPopup) {
    addVariables();
    ASSERT_GE(tabs->count(), 2); // the scratch tab and the request
    focusUrl();
    QTest::keyClicks(urlEdit, "{{ba");
    QTreeWidget* popup = urlPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    const int before = tabs->currentIndex();
    QTest::keyClick(urlEdit, Qt::Key_Tab, Qt::ControlModifier);
    EXPECT_NE(tabs->currentIndex(), before);
    EXPECT_EQ(urlEdit->text(), "{{ba");
    EXPECT_FALSE(shown(popup));
}

TEST_F(CompleterUi, BodyScrollMovesOrClosesPopup) {
    addVariables();
    FIND(raw, QAbstractButton, *editor, "bodyKindRaw");
    raw->click();
    FIND(partTabs, QTabWidget, *editor, "requestPartTabs");
    partTabs->setCurrentIndex(2);
    QString text;
    for (int i = 0; i < 500; ++i) {
        text += QString("line %1\n").arg(i);
    }
    bodyEditor->setPlainText(text);
    bodyEditor->moveCursor(QTextCursor::End);
    bodyEditor->setFocus();
    QTest::keyClicks(bodyEditor, "{{");
    QTreeWidget* popup = bodyPopup();
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    // A scroll that keeps the caret in view moves the popup with it.
    QScrollBar* bar = bodyEditor->verticalScrollBar();
    const int top = popup->geometry().top();
    bar->setValue(bar->value() - 1);
    ASSERT_TRUE(bodyEditor->viewport()->rect().intersects(bodyEditor->cursorRect()));
    EXPECT_TRUE(shown(popup));
    EXPECT_GT(popup->geometry().top(), top);
    const QPoint caretBelow =
        bodyEditor->viewport()->mapToGlobal(bodyEditor->cursorRect().bottomLeft());
    EXPECT_LE(std::abs(popup->geometry().top() - caretBelow.y()), 3);
    // Scrolling the caret out of view closes the popup.
    bar->setValue(0);
    EXPECT_FALSE(shown(popup));
}
