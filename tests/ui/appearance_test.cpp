#include "mr/ui/code_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/preferences_dialog.h"
#include "mr/ui/response_view.h"

#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFont>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>
#include <mr/ui/app_paths.h>
#include <mr/ui/appearance.h>
#include <mr/ui/skin.h>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::CodeEditor;
using mr::ui::MainWindow;
using mr::ui::ResponseView;

/// Puts the application back on Windows 2000, its font and the default limit when a test ends.
struct AppearanceReset {
    /// Applies Windows 2000 first: Qt does not tell widgets created before the very first
    /// `setPalette` about it, and the real application applies its skin before any widget exists.
    AppearanceReset() { mr::ui::applySkin(*qApp, mr::ui::builtInSkins().front()); }
    AppearanceReset(const AppearanceReset&) = delete;
    AppearanceReset& operator=(const AppearanceReset&) = delete;
    ~AppearanceReset() {
        mr::ui::applySkin(*qApp, mr::ui::builtInSkins().front());
        qApp->setProperty("mr.highlightLimitBytes", QVariant()); // back to the default
    }
};

/// A temp directory with app paths and an INI settings file inside it.
struct Fixture {
    QTemporaryDir temp;
    mr::ui::AppPaths paths = [this] {
        mr::ui::AppPaths p;
        p.configDir = std::filesystem::path(temp.path().toStdString()) / "config";
        p.dataDir = std::filesystem::path(temp.path().toStdString()) / "data";
        return p;
    }();
    QSettings settings{temp.path() + "/settings.ini", QSettings::IniFormat};
};

bool isDark(const QColor& color) { return color.lightness() < 128; }

bool themeIsDark(CodeEditor& editor) {
    auto* highlighter = editor.findChild<KSyntaxHighlighting::SyntaxHighlighter*>();
    if (highlighter == nullptr || !highlighter->theme().isValid()) {
        return false;
    }
    return isDark(QColor::fromRgba(
        highlighter->theme().editorColor(KSyntaxHighlighting::Theme::BackgroundColor)));
}

bool themeIsLight(CodeEditor& editor) {
    auto* highlighter = editor.findChild<KSyntaxHighlighting::SyntaxHighlighter*>();
    if (highlighter == nullptr || !highlighter->theme().isValid()) {
        return false;
    }
    return !isDark(QColor::fromRgba(
        highlighter->theme().editorColor(KSyntaxHighlighting::Theme::BackgroundColor)));
}

std::string bigJson(std::size_t minBytes) {
    std::string json = "[";
    for (std::size_t i = 0; json.size() < minBytes; ++i) {
        json += (i == 0 ? "" : ",") + std::string("{\"id\":") + std::to_string(i) +
                R"(,"name":"item"})";
    }
    return json + "]";
}

core::Response jsonResponse(const std::string& body) {
    core::Response response;
    response.status = 200;
    response.reason = "OK";
    response.headers.push_back({"Content-Type", "application/json", true});
    response.body = body;
    return response;
}

} // namespace

TEST(Appearance, ViewMenuListsSkinsAndSwitchesLive) {
    AppearanceReset reset;
    Fixture fx;
    MainWindow window(fx.paths, &fx.settings);
    window.show();
    const auto skins = mr::ui::builtInSkins();
    int checked = 0;
    for (const auto& skin : skins) {
        auto* action = window.findChild<QAction*>("skinAction_" + skin.id);
        ASSERT_NE(action, nullptr) << skin.id.toStdString();
        EXPECT_TRUE(action->isCheckable());
        checked += action->isChecked() ? 1 : 0;
    }
    EXPECT_EQ(checked, 1);
    FIND(light, QAction, window, "skinAction_win2000");
    EXPECT_TRUE(light->isChecked());

    FIND(dark, QAction, window, "skinAction_modern-dark");
    dark->trigger();
    EXPECT_TRUE(isDark(QApplication::palette().color(QPalette::Base)));
    EXPECT_TRUE(dark->isChecked());
    EXPECT_FALSE(light->isChecked());
    EXPECT_EQ(fx.settings.value(mr::ui::kSkinKey).toString(), "modern-dark");
    EXPECT_TRUE(window.isVisible());
    FIND(editor, CodeEditor, window, "responseEditor"); // tabs kept
}

TEST(Appearance, MissingSavedSkinFallsBackToWin2000) {
    AppearanceReset reset;
    Fixture fx;
    fx.settings.setValue(mr::ui::kSkinKey, "gone");
    const auto skins = mr::ui::builtInSkins();
    EXPECT_EQ(mr::ui::applyAppearance(*qApp, fx.settings, skins), "win2000");
    fx.settings.setValue(mr::ui::kSkinKey, "modern-dark");
    EXPECT_EQ(mr::ui::applyAppearance(*qApp, fx.settings, skins), "modern-dark");
}

TEST(Appearance, EditorsFollowSkinTheme) {
    AppearanceReset reset;
    Fixture fx;
    const auto skins = mr::ui::builtInSkins();
    CodeEditor editor;
    editor.setLanguage("JSON");
    editor.setContent("{\"a\": 1}");
    editor.show();
    EXPECT_TRUE(themeIsLight(editor));
    fx.settings.setValue(mr::ui::kSkinKey, "modern-dark");
    mr::ui::applyAppearance(*qApp, fx.settings, skins);
    EXPECT_TRUE(themeIsDark(editor));
    fx.settings.setValue(mr::ui::kSkinKey, "win2000");
    mr::ui::applyAppearance(*qApp, fx.settings, skins);
    EXPECT_TRUE(themeIsLight(editor));
}

TEST(Appearance, FontPreferenceOverridesSkinFont) {
    AppearanceReset reset;
    Fixture fx;
    const auto skins = mr::ui::builtInSkins();
    fx.settings.setValue(mr::ui::kFontFamilyKey, "DejaVu Sans Mono");
    fx.settings.setValue(mr::ui::kFontSizeKey, 13);
    mr::ui::applyAppearance(*qApp, fx.settings, skins);
    EXPECT_EQ(QApplication::font().family(), "DejaVu Sans Mono");
    EXPECT_EQ(QApplication::font().pointSize(), 13);

    fx.settings.setValue(mr::ui::kSkinKey, "modern-dark");
    mr::ui::applyAppearance(*qApp, fx.settings, skins);
    EXPECT_EQ(QApplication::font().family(), "DejaVu Sans Mono");
    EXPECT_EQ(QApplication::font().pointSize(), 13);

    fx.settings.setValue(mr::ui::kFontSizeKey, 99);
    mr::ui::applyAppearance(*qApp, fx.settings, skins);
    EXPECT_EQ(QApplication::font().pointSize(), 24);

    fx.settings.setValue(mr::ui::kFontSizeKey, 0);
    fx.settings.setValue(mr::ui::kFontFamilyKey, "");
    mr::ui::applyAppearance(*qApp, fx.settings, skins);
    const int skinSize = skins[2].fontPointSize;
    if (skinSize > 0) {
        EXPECT_EQ(QApplication::font().pointSize(), skinSize);
    }
    EXPECT_NE(QApplication::font().pointSize(), 24);
}

TEST(Appearance, HighlightLimitIsConfigurable) {
    AppearanceReset reset;
    Fixture fx;
    EXPECT_EQ(mr::ui::highlightLimitBytes(fx.settings), std::size_t{2} * 1024 * 1024);
    fx.settings.setValue(mr::ui::kHighlightLimitKey, 500);
    EXPECT_EQ(mr::ui::highlightLimitBytes(fx.settings), std::size_t{50} * 1024 * 1024);
    fx.settings.remove(mr::ui::kHighlightLimitKey);

    {
        mr::ui::PreferencesDialog dialog(&fx.settings);
        FIND(spin, QSpinBox, dialog, "highlightLimitMb");
        EXPECT_EQ(spin->minimum(), 1);
        EXPECT_EQ(spin->maximum(), 50);
        EXPECT_EQ(spin->value(), 2);
        EXPECT_EQ(spin->suffix(), " MB");
        spin->setValue(1);
        dialog.accept();
    }
    EXPECT_EQ(fx.settings.value(mr::ui::kHighlightLimitKey).toInt(), 1);
    {
        ResponseView view;
        FIND(editor, CodeEditor, view, "responseEditor");
        FIND(note, QLabel, view, "noteLabel");
        view.show();
        view.showResponse(jsonResponse(bigJson(std::size_t{3} * 1024 * 1024 / 2)));
        EXPECT_FALSE(editor->isHighlighting());
        EXPECT_TRUE(note->text().contains("Large body"));
        FIND(force, QPushButton, view, "forceHighlightButton");
        EXPECT_TRUE(force->isVisible());
    }

    fx.settings.setValue(mr::ui::kHighlightLimitKey, 4);
    mr::ui::applyHighlightLimit(*qApp, fx.settings);
    {
        ResponseView view;
        FIND(editor, CodeEditor, view, "responseEditor");
        view.show();
        view.showResponse(jsonResponse(bigJson(std::size_t{3} * 1024 * 1024 / 2)));
        ASSERT_TRUE(waitFor([&] { return editor->isHighlighting(); },
                            [&] { return editor->toPlainText().left(40); }, 20000));
    }
}
