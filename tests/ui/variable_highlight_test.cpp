#include "collection_wiring.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "variable_highlight.h"

#include <QComboBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::BodyVariableHighlighter;
using mr::ui::CollectionSession;
using mr::ui::CollectionWiring;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::UrlVariableHighlighter;
using mr::ui::VariableSpan;

core::Variable var(std::string name, std::string value, bool secret = false) {
    return core::Variable{.name = std::move(name), .value = std::move(value), .secret = secret};
}

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

bool hasColour(const QTextCharFormat& format, const char* colour) {
    return format.foreground().color() == QColor(colour);
}

class VariableHighlight : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
        session = window->createCollection(tmp.path() + "/pets", "pets");
        ASSERT_NE(session, nullptr);
        const auto path = session->addRequest({}, "One");
        ASSERT_TRUE(path.has_value());
        const core::RequestItem* item = core::findRequest(session->collection(), *path);
        editor = tabs->openItem(CollectionWiring::key(tmp.path() + "/pets"), *path, *item);
        urlEdit = editor->findChild<QLineEdit*>("urlEdit");
        ASSERT_NE(urlEdit, nullptr);
        urlHighlighter = editor->findChild<UrlVariableHighlighter*>("urlVariables");
        ASSERT_NE(urlHighlighter, nullptr);
        bodyEditor = editor->findChild<QPlainTextEdit*>("bodyEditor");
        ASSERT_NE(bodyEditor, nullptr);
    }

    void chooseInCombo(const QString& text) {
        auto* combo = window->findChild<QComboBox*>("environmentCombo");
        ASSERT_NE(combo, nullptr);
        const int index = combo->findText(text);
        ASSERT_GE(index, 0) << text.toStdString();
        combo->setCurrentIndex(index);
    }

    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionSession* session = nullptr;
    RequestEditor* editor = nullptr;
    QLineEdit* urlEdit = nullptr;
    UrlVariableHighlighter* urlHighlighter = nullptr;
    QPlainTextEdit* bodyEditor = nullptr;
};

} // namespace

TEST_F(VariableHighlight, UrlPlaceholdersAreColouredByResolution) {
    ASSERT_TRUE(session->updateCollectionVariables({var("base", "https://x")}));
    urlEdit->setText("{{base}}/{{missing}}");
    const std::vector<VariableSpan> expected{{.start = 0, .length = 8, .resolved = true},
                                             {.start = 9, .length = 11, .resolved = false}};
    EXPECT_EQ(urlHighlighter->spans(), expected);
    // The formats reach the painted line edit: navy and red pixels are both there.
    urlEdit->setFocusPolicy(Qt::NoFocus);
    const QImage image = urlEdit->grab().toImage();
    bool navy = false;
    bool red = false;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            navy = navy || (c.blue() > 100 && c.red() < 40 && c.green() < 40);
            red = red || (c.red() > 150 && c.green() < 40 && c.blue() < 40);
        }
    }
    EXPECT_TRUE(navy);
    EXPECT_TRUE(red);
}

TEST_F(VariableHighlight, BodyPlaceholdersAreColoured) {
    ASSERT_TRUE(session->updateCollectionVariables({var("base", "https://x")}));
    bodyEditor->setPlainText("{\"a\": \"{{base}}\", \"b\": \"{{missing}}\"}");
    ASSERT_TRUE(waitFor([&] { return bodyEditor->extraSelections().size() == 2; },
                        [&] { return QString::number(bodyEditor->extraSelections().size()); }));
    const auto selections = bodyEditor->extraSelections();
    EXPECT_EQ(selections[0].cursor.selectedText(), "{{base}}");
    EXPECT_TRUE(hasColour(selections[0].format, "#000080"));
    EXPECT_EQ(selections[1].cursor.selectedText(), "{{missing}}");
    EXPECT_TRUE(hasColour(selections[1].format, "#c00000"));
    EXPECT_TRUE(selections[1].format.fontUnderline());
}

TEST_F(VariableHighlight, HighlightFollowsEnvironmentSwitch) {
    const auto slug = session->addEnvironment("Dev");
    ASSERT_TRUE(slug.has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables(*slug, {var("host", "dev.example")}));
    urlEdit->setText("{{host}}");
    bodyEditor->setPlainText("{{host}}");
    editor->refreshVariables();
    QSignalSpy edited(editor, &RequestEditor::edited);
    ASSERT_FALSE(session->activeEnvironment().has_value());
    EXPECT_FALSE(urlHighlighter->spans().at(0).resolved);
    ASSERT_EQ(bodyEditor->extraSelections().size(), 1);
    EXPECT_TRUE(hasColour(bodyEditor->extraSelections().at(0).format, "#c00000"));

    chooseInCombo("Dev");
    EXPECT_TRUE(urlHighlighter->spans().at(0).resolved);
    ASSERT_EQ(bodyEditor->extraSelections().size(), 1);
    EXPECT_TRUE(hasColour(bodyEditor->extraSelections().at(0).format, "#000080"));
    chooseInCombo("No environment");
    EXPECT_FALSE(urlHighlighter->spans().at(0).resolved);
    EXPECT_EQ(edited.count(), 0);
}

TEST_F(VariableHighlight, TooltipShowsScopeAndMasksSecrets) {
    const mr::ui::VariableLookup lookup =
        [](std::string_view name) -> std::optional<core::VariableSource> {
        if (name == "base") {
            return core::VariableSource{
                .value = "https://dev.example", .scope = "Environment: Dev", .secret = false};
        }
        if (name == "token") {
            return core::VariableSource{
                .value = "hunter2", .scope = "Environment: Dev", .secret = true};
        }
        return std::nullopt;
    };
    const QString text = QString::fromUtf8("\xC3\xA9 {{base}} {{token}} {{missing}}");
    EXPECT_EQ(mr::ui::variableTooltip(text, 4, lookup),
              "base = https://dev.example (Environment: Dev)");
    EXPECT_EQ(mr::ui::variableTooltip(text, 12, lookup),
              QString::fromUtf8(
                  "token = \u2022\u2022\u2022\u2022\u2022\u2022 (Environment: Dev, secret)"));
    EXPECT_EQ(mr::ui::variableTooltip(text, 22, lookup), "missing: not defined");
    EXPECT_TRUE(mr::ui::variableTooltip(text, 0, lookup).isEmpty());
    EXPECT_FALSE(mr::ui::variableTooltip(text, 12, lookup).contains("hunter2"));
}

TEST_F(VariableHighlight, LargeBodyIsNotScanned) {
    ASSERT_TRUE(session->updateCollectionVariables({var("base", "x")}));
    bodyEditor->setPlainText("{{base}}");
    ASSERT_TRUE(waitFor([&] { return bodyEditor->extraSelections().size() == 1; },
                        [] { return QString("no selection"); }));
    QString big = QString(3 * 1024 * 1024, QLatin1Char('a'));
    big += "{{base}}";
    bodyEditor->setPlainText(big);
    editor->refreshVariables();
    EXPECT_TRUE(bodyEditor->extraSelections().isEmpty());
    QTest::qWait(300); // the debounce timer fires; still nothing
    EXPECT_TRUE(bodyEditor->extraSelections().isEmpty());
}
