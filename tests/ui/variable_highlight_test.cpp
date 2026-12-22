#include "collection_wiring.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "variable_highlight.h"

#include <QComboBox>
#include <QHelpEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCursor>
#include <QToolTip>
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

namespace {

/// The cursor rectangle of `edit` (`QLineEdit::cursorRect` is protected).
QRect cursorRectOf(QLineEdit* edit) {
    return edit->inputMethodQuery(Qt::ImCursorRectangle).toRect();
}

/// Sends a tooltip request at viewport point `pos` of `target` and returns the tooltip text
/// shown (empty when none).
QString hoverTip(QWidget* target, const QPoint& pos) {
    // `hideText` fades out after a delay, so mark the tip stale and see whether it is replaced.
    const QPoint global = target->mapToGlobal(pos);
    QToolTip::showText(global, "stale");
    QHelpEvent event(QEvent::ToolTip, pos, global);
    QCoreApplication::sendEvent(target, &event);
    const QString text = QToolTip::isVisible() ? QToolTip::text() : QString();
    return text == "stale" ? QString() : text;
}

} // namespace

TEST_F(VariableHighlight, SecretWithoutValueTooltip) {
    const auto slug = session->addEnvironment("Dev");
    ASSERT_TRUE(slug.has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables(*slug, {var("token", "", true)}));
    ASSERT_TRUE(session->setActiveEnvironment(*slug));
    urlEdit->setText("{{token}} {{other}}");
    ASSERT_EQ(urlHighlighter->spans().size(), 2U);
    EXPECT_FALSE(urlHighlighter->spans()[0].resolved);
    EXPECT_FALSE(urlHighlighter->spans()[1].resolved);
    urlEdit->setCursorPosition(2);
    const QPoint inToken(cursorRectOf(urlEdit).center());
    EXPECT_TRUE(hoverTip(urlEdit, inToken).contains("token: secret, no value on this machine"));
    urlEdit->setCursorPosition(12);
    EXPECT_TRUE(hoverTip(urlEdit, cursorRectOf(urlEdit).center()).contains("other: not defined"));
    // With a current value the secret resolves and is masked.
    ASSERT_TRUE(session->setCurrentValue(*slug, "token", std::string("hunter2")));
    EXPECT_TRUE(urlHighlighter->spans()[0].resolved);
    const QString tip = hoverTip(urlEdit, inToken);
    EXPECT_TRUE(tip.contains("secret")) << tip.toStdString();
    EXPECT_FALSE(tip.contains("hunter2"));
}

TEST_F(VariableHighlight, TooltipHitsTheCharacterUnderThePointer) {
    ASSERT_TRUE(session->updateCollectionVariables({var("v", "1")}));
    const QString text = "ab{{v}}cd"; // placeholder = characters 2..6
    urlEdit->setText(text);
    // Left edge of every character from the font metrics; the origin comes from where the
    // nearest boundary first leaves 0 (the middle of the first character).
    const QFontMetrics metrics = urlEdit->fontMetrics();
    const int y = urlEdit->height() / 2;
    int firstSwitch = 0;
    while (urlEdit->cursorPositionAt(QPoint(firstSwitch, y)) == 0) {
        ++firstSwitch;
    }
    const int origin = firstSwitch - metrics.horizontalAdvance(text.at(0)) / 2;
    for (int i = 0; i < text.size(); ++i) {
        const bool inside = i >= 2 && i < 7;
        const int left = origin + metrics.horizontalAdvance(text.left(i));
        const int right = origin + metrics.horizontalAdvance(text.left(i + 1));
        // Just inside either edge of character i.
        for (const int x : {left + 2, right - 3}) {
            EXPECT_EQ(!hoverTip(urlEdit, QPoint(x, y)).isEmpty(), inside)
                << "char " << i << " x " << x;
        }
    }
    // The body editor follows the same rule.
    bodyEditor->setPlainText(text);
    QTextCursor cursor(bodyEditor->document());
    cursor.setPosition(6);
    const int lastBrace = bodyEditor->cursorRect(cursor).x();
    cursor.setPosition(7);
    const int afterBrace = bodyEditor->cursorRect(cursor).x();
    const int by = bodyEditor->cursorRect(cursor).center().y();
    EXPECT_FALSE(hoverTip(bodyEditor->viewport(), QPoint(lastBrace + 1, by)).isEmpty());
    EXPECT_FALSE(hoverTip(bodyEditor->viewport(), QPoint(afterBrace - 2, by)).isEmpty());
    cursor.setPosition(2);
    const int firstBrace = bodyEditor->cursorRect(cursor).x();
    EXPECT_TRUE(hoverTip(bodyEditor->viewport(), QPoint(firstBrace - 2, by)).isEmpty());
}

TEST_F(VariableHighlight, TooltipIsPlainTextAndShortened) {
    ASSERT_TRUE(
        session->updateCollectionVariables({var("m", "<b>x</b>"), var("long", "line one\nline two"),
                                            var("huge", std::string(500, 'z'))}));
    const mr::ui::VariableLookup lookup = [this](std::string_view name) {
        return core::describeVariable(name, session->collection(), nullptr, session->localState(),
                                      {});
    };
    EXPECT_EQ(mr::ui::variableTooltip("{{long}}", 0, lookup),
              QString::fromUtf8("long = line one\u2026 (Collection)"));
    const QString huge = mr::ui::variableTooltip("{{huge}}", 0, lookup);
    EXPECT_EQ(huge, "huge = " + QString(200, QLatin1Char('z')) + QString::fromUtf8("\u2026") +
                        " (Collection)");
    urlEdit->setText("{{m}}");
    urlEdit->setCursorPosition(2);
    const QString shown = hoverTip(urlEdit, cursorRectOf(urlEdit).center());
    EXPECT_TRUE(shown.contains("&lt;b&gt;x&lt;/b&gt;")) << shown.toStdString();
    EXPECT_FALSE(shown.contains("<b>"));
}

TEST_F(VariableHighlight, TooltipCutsAtCharactersAndBareCarriageReturns) {
    std::string emoji;
    for (int i = 0; i < 250; ++i) {
        emoji += "\xF0\x9F\x98\x80"; // U+1F600, a surrogate pair in UTF-16
    }
    ASSERT_TRUE(session->updateCollectionVariables(
        {var("e", emoji), var("cr", "first\rsecond"), var("crlf", "a\r\nb")}));
    const mr::ui::VariableLookup lookup = [this](std::string_view name) {
        return core::describeVariable(name, session->collection(), nullptr, session->localState(),
                                      {});
    };
    QString expected;
    for (int i = 0; i < 200; ++i) {
        expected += QString::fromUcs4(U"\U0001F600");
    }
    EXPECT_EQ(mr::ui::variableTooltip("{{e}}", 0, lookup),
              "e = " + expected + QString::fromUtf8("\u2026") + " (Collection)");
    EXPECT_EQ(mr::ui::variableTooltip("{{cr}}", 0, lookup),
              QString::fromUtf8("cr = first\u2026 (Collection)"));
    EXPECT_EQ(mr::ui::variableTooltip("{{crlf}}", 0, lookup),
              QString::fromUtf8("crlf = a\u2026 (Collection)"));
}

TEST_F(VariableHighlight, SecretWithoutValueFallsBackToLowerScopeInTooltip) {
    ASSERT_TRUE(session->updateCollectionVariables({var("token", "from-collection")}));
    const auto slug = session->addEnvironment("Dev");
    ASSERT_TRUE(slug.has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables(*slug, {var("token", "", true)}));
    ASSERT_TRUE(session->setActiveEnvironment(*slug));
    urlEdit->setText("{{token}}");
    ASSERT_EQ(urlHighlighter->spans().size(), 1U);
    EXPECT_TRUE(urlHighlighter->spans()[0].resolved);
    urlEdit->setCursorPosition(2);
    const QString tip = hoverTip(urlEdit, cursorRectOf(urlEdit).center());
    EXPECT_TRUE(tip.contains("token = from-collection (Collection)")) << tip.toStdString();
    EXPECT_FALSE(tip.contains("no value"));
}
