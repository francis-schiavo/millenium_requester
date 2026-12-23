#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFont>
#include <QPalette>
#include <QStyle>
#include <QTemporaryDir>
#include <array>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/ui/skin.h>
#include <string>

using mr::ui::applySkin;
using mr::ui::findSkin;
using mr::ui::loadSkins;
using mr::ui::Skin;

namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

/// A temp directory holding a `skins/` folder.
struct SkinsFixture {
    QTemporaryDir temp;
    fs::path skins = fs::path(temp.path().toStdString()) / "skins";

    /// Writes `skins/<id>/skin.json`.
    void manifest(const std::string& id, const std::string& json) const {
        writeFile(skins / id / "skin.json", json);
    }
    /// Loads and returns the warnings.
    QStringList warnings(std::vector<Skin>* out = nullptr) const {
        QStringList w;
        auto loaded = loadSkins(skins, &w);
        if (out != nullptr) {
            *out = std::move(loaded);
        }
        return w;
    }
};

} // namespace

TEST(Skin, BuiltInSkinsLoad) {
    const auto skins = mr::ui::builtInSkins();
    ASSERT_EQ(skins.size(), 4u);
    const std::array<const char*, 4> ids = {"win2000", "modern-light", "modern-dark",
                                            "high-contrast"};
    const std::array<const char*, 4> names = {"Windows 2000", "Modern Light", "Modern Dark",
                                              "High Contrast"};
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(skins[i].id, ids[i]);
        EXPECT_EQ(skins[i].name, names[i]);
        EXPECT_TRUE(skins[i].builtIn);
    }
    EXPECT_EQ(skins[0].baseStyle, "Windows");
    EXPECT_EQ(skins[0].palette.color(QPalette::Window), QColor("#d4d0c8"));
    EXPECT_EQ(skins[0].palette.color(QPalette::Highlight), QColor("#0a246a"));
    EXPECT_FALSE(skins[0].styleSheet.isEmpty());
    EXPECT_EQ(skins[0].fontPointSize, 9);
    EXPECT_EQ(skins[1].baseStyle, "Fusion");
    EXPECT_EQ(skins[2].baseStyle, "Fusion");
    EXPECT_LT(skins[2].palette.color(QPalette::Window).lightness(), 100);
    EXPECT_EQ(skins[3].palette.color(QPalette::Window), QColor("#000000"));
    EXPECT_EQ(skins[3].palette.color(QPalette::WindowText), QColor("#ffffff"));
}

TEST(Skin, UserSkinLoadsFromFolder) {
    SkinsFixture f;
    f.manifest("ocean", R"({"name":"Ocean","style":"Fusion","stylesheet":"skin.qss",
        "palette":{"Window":"#001122"},"font":{"families":["Serif"],"pointSize":11}})");
    writeFile(f.skins / "ocean" / "skin.qss", "QLabel { color: red; }");
    std::vector<Skin> skins;
    EXPECT_TRUE(f.warnings(&skins).isEmpty());
    ASSERT_EQ(skins.size(), 5u);
    const Skin* ocean = findSkin(skins, "ocean");
    ASSERT_NE(ocean, nullptr);
    EXPECT_EQ(&skins.back(), ocean);
    EXPECT_EQ(ocean->name, "Ocean");
    EXPECT_EQ(ocean->styleSheet, "QLabel { color: red; }");
    EXPECT_FALSE(ocean->builtIn);
    EXPECT_EQ(ocean->palette.color(QPalette::Window), QColor("#001122"));
    EXPECT_EQ(ocean->fontFamilies, QStringList{"Serif"});
    EXPECT_EQ(ocean->fontPointSize, 11);
    EXPECT_EQ(findSkin(skins, "nope"), nullptr);
}

TEST(Skin, BadUserSkinsAreSkippedWithWarnings) {
    SkinsFixture f;
    f.manifest("badjson", "{ nope");
    f.manifest("huge",
               std::string(std::size_t{70} * 1024, ' ') + R"({"name":"x","style":"Fusion"})");
    f.manifest("noname", R"({"style":"Fusion"})");
    f.manifest("nostyle", R"({"name":"x"})");
    int pathIndex = 0;
    for (const char* sheet : {"../x.qss", "a/b.qss", "C:\\\\x.qss"}) {
        const std::string id = "path" + std::to_string(pathIndex++);
        f.manifest(id,
                   std::string(R"({"name":"x","style":"Fusion","stylesheet":")") + sheet + "\"}");
    }
    f.manifest("link", R"({"name":"x","style":"Fusion","stylesheet":"link.qss"})");
    writeFile(f.skins / "link" / "real.qss", "a");
    std::error_code ec;
    fs::create_symlink(f.skins / "link" / "real.qss", f.skins / "link" / "link.qss", ec);
    const bool haveSymlink = !ec;
    f.manifest("bigcss", R"({"name":"x","style":"Fusion","stylesheet":"s.qss"})");
    writeFile(f.skins / "bigcss" / "s.qss", std::string(1024 * 1024 + 1, 'a'));
    f.manifest("oddstyle", R"({"name":"Odd","style":"Nonexistent"})");
    f.manifest(
        "badcolors",
        R"({"name":"Colours","style":"Fusion","palette":{"Bogus":"#ffffff","Window":"red?","Text":"#123456"}})");
    fs::create_directories(f.skins / "emptyfolder");
    writeFile(f.skins / "plain.txt", "hello");

    std::vector<Skin> skins;
    const QStringList w = f.warnings(&skins);

    EXPECT_TRUE(w.contains("Skin \"badjson\": skin.json is not valid JSON"));
    EXPECT_TRUE(w.contains("Skin \"huge\": skin.json is larger than 64 KB"));
    EXPECT_TRUE(w.contains("Skin \"noname\": skin.json needs \"name\" and \"style\""));
    EXPECT_TRUE(w.contains("Skin \"nostyle\": skin.json needs \"name\" and \"style\""));
    const QString bad = "the stylesheet must be a file in the skin's folder";
    int pathWarnings = 0;
    for (const QString& line : w) {
        if (line.startsWith("Skin \"path") && line.endsWith(bad)) {
            ++pathWarnings;
        }
    }
    EXPECT_EQ(pathWarnings, 3);
    if (haveSymlink) {
        EXPECT_TRUE(w.contains("Skin \"link\": " + bad));
    }
    EXPECT_TRUE(w.contains("Skin \"bigcss\": the stylesheet is larger than 1 MB"));
    EXPECT_TRUE(w.contains("Skin \"oddstyle\": unknown style \"Nonexistent\"; using Fusion"));
    EXPECT_TRUE(w.contains("Skin \"badcolors\": unknown palette role \"Bogus\""));
    EXPECT_TRUE(w.contains("Skin \"badcolors\": \"red?\" is not a colour for Window"));
    EXPECT_EQ(w.size(), 11 + (haveSymlink ? 1 : 0)) << w.join("\n").toStdString();

    EXPECT_EQ(findSkin(skins, "badjson"), nullptr);
    EXPECT_EQ(findSkin(skins, "bigcss"), nullptr);
    EXPECT_EQ(findSkin(skins, "emptyfolder"), nullptr);
    const Skin* odd = findSkin(skins, "oddstyle");
    ASSERT_NE(odd, nullptr);
    EXPECT_EQ(odd->baseStyle, "Fusion");
    const Skin* colours = findSkin(skins, "badcolors");
    ASSERT_NE(colours, nullptr);
    EXPECT_EQ(colours->palette.color(QPalette::Text), QColor("#123456"));
    EXPECT_NE(colours->palette.color(QPalette::Window), QColor("red"));
}

TEST(Skin, MissingSkinsDirectoryGivesOnlyBuiltIns) {
    QTemporaryDir temp;
    QStringList w;
    const auto skins = loadSkins(fs::path(temp.path().toStdString()) / "skins", &w);
    EXPECT_TRUE(w.isEmpty());
    EXPECT_EQ(skins.size(), 4u);
}

TEST(Skin, SameIdAsBuiltInIsRenamed) {
    SkinsFixture f;
    f.manifest("win2000", R"({"name":"Mine","style":"Fusion"})");
    std::vector<Skin> skins;
    EXPECT_TRUE(f.warnings(&skins).isEmpty());
    ASSERT_NE(findSkin(skins, "user-win2000"), nullptr);
    EXPECT_EQ(findSkin(skins, "user-win2000")->name, "Mine");
    EXPECT_EQ(findSkin(skins, "win2000")->name, "Windows 2000");
}

TEST(Skin, ApplySkinSetsStyleAndPalette) {
    const auto skins = mr::ui::builtInSkins();
    applySkin(*qApp, skins[2]);
    EXPECT_EQ(qApp->style()->name().compare("fusion", Qt::CaseInsensitive), 0);
    EXPECT_EQ(qApp->palette().color(QPalette::Window), skins[2].palette.color(QPalette::Window));
    EXPECT_TRUE(qApp->styleSheet().isEmpty());
    EXPECT_EQ(qApp->property("mr.editorTheme").toString(), skins[2].editorTheme);

    applySkin(*qApp, skins[0]);
    EXPECT_EQ(qApp->palette().color(QPalette::Button), QColor("#d4d0c8"));
    EXPECT_EQ(qApp->styleSheet(), skins[0].styleSheet);
    EXPECT_EQ(qApp->font().pointSize(), 9);
}
