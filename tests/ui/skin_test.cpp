#include "method_colors.h"

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QPalette>
#include <QStyle>
#include <QTemporaryDir>
#include <QVariantHash>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/ui/skin.h>
#include <string>

#ifndef _WIN32
#include <sys/stat.h>
#endif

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

/// Puts the application back on Windows 2000 when a test that applies skins ends.
struct SkinReset {
    SkinReset() = default;
    SkinReset(const SkinReset&) = delete;
    SkinReset& operator=(const SkinReset&) = delete;
    ~SkinReset() { applySkin(*qApp, mr::ui::builtInSkins().front()); }
};

const QList<QPalette::ColorRole> kRoles = {QPalette::Window,
                                           QPalette::WindowText,
                                           QPalette::Base,
                                           QPalette::AlternateBase,
                                           QPalette::ToolTipBase,
                                           QPalette::ToolTipText,
                                           QPalette::PlaceholderText,
                                           QPalette::Text,
                                           QPalette::Button,
                                           QPalette::ButtonText,
                                           QPalette::BrightText,
                                           QPalette::Light,
                                           QPalette::Midlight,
                                           QPalette::Mid,
                                           QPalette::Dark,
                                           QPalette::Shadow,
                                           QPalette::Highlight,
                                           QPalette::HighlightedText,
                                           QPalette::Link,
                                           QPalette::LinkVisited};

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
    const SkinReset reset;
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

TEST(Skin, ManifestSizeBoundaries) {
    SkinsFixture f;
    const std::string json = R"({"name":"x","style":"Fusion"})";
    f.manifest("exact", json + std::string(std::size_t{64} * 1024 - json.size(), ' '));
    f.manifest("over", json + std::string(std::size_t{64} * 1024 - json.size() + 1, ' '));
    f.manifest("css", R"({"name":"x","style":"Fusion","stylesheet":"s.qss"})");
    writeFile(f.skins / "css" / "s.qss", std::string(std::size_t{1024} * 1024, 'a'));
    f.manifest("css2", R"({"name":"x","style":"Fusion","stylesheet":"s.qss"})");
    writeFile(f.skins / "css2" / "s.qss", std::string(std::size_t{1024} * 1024 + 1, 'a'));
    std::vector<Skin> skins;
    const QStringList w = f.warnings(&skins);
    EXPECT_NE(findSkin(skins, "exact"), nullptr);
    EXPECT_EQ(findSkin(skins, "over"), nullptr);
    EXPECT_NE(findSkin(skins, "css"), nullptr);
    EXPECT_EQ(findSkin(skins, "css2"), nullptr);
    EXPECT_EQ(w.size(), 2);
}

TEST(Skin, LoneSurrogateStylesheetNameDoesNotThrow) {
    SkinsFixture f;
    f.manifest("sur", R"({"name":"x","style":"Fusion","stylesheet":"\ud800.qss"})");
    std::vector<Skin> skins;
    QStringList w;
    EXPECT_NO_THROW(w = f.warnings(&skins));
    EXPECT_EQ(findSkin(skins, "sur"), nullptr);
    ASSERT_EQ(w.size(), 1);
    EXPECT_TRUE(w.front().startsWith("Skin \"sur\""));
}

TEST(Skin, UserPrefixCollisionsGetNumericSuffix) {
    SkinsFixture f;
    f.manifest("win2000", R"({"name":"A","style":"Fusion"})");
    f.manifest("user-win2000", R"({"name":"B","style":"Fusion"})");
    std::vector<Skin> skins;
    EXPECT_TRUE(f.warnings(&skins).isEmpty());
    ASSERT_EQ(skins.size(), 6u);
    EXPECT_EQ(findSkin(skins, "user-win2000")->name, "B");
    EXPECT_EQ(findSkin(skins, "user-win2000-2")->name, "A");
}

TEST(Skin, AtMost64UserSkinsAreLoaded) {
    SkinsFixture f;
    for (int i = 0; i < 70; ++i) {
        std::string id = i < 10 ? "s0" : "s"; // appended, see GCC 12 -Wrestrict
        id += std::to_string(i);
        f.manifest(id, R"({"name":"x","style":"Fusion"})");
    }
    std::vector<Skin> skins;
    const QStringList w = f.warnings(&skins);
    EXPECT_EQ(skins.size(), 4u + 64u);
    EXPECT_EQ(w, QStringList{"Only the first 64 skins in the skins folder are used"});
    EXPECT_NE(findSkin(skins, "s63"), nullptr);
    EXPECT_EQ(findSkin(skins, "s64"), nullptr);
}

#ifndef _WIN32
TEST(Skin, NonUtf8FolderNameIsSkippedWithWarning) {
    SkinsFixture f;
    f.manifest("ok", R"({"name":"x","style":"Fusion"})");
    const fs::path odd = f.skins / std::string("caf\xe9");
    std::error_code ec;
    fs::create_directories(odd, ec);
    if (ec) {
        GTEST_SKIP() << "file system refuses non-UTF-8 names";
    }
    writeFile(odd / "skin.json", R"({"name":"x","style":"Fusion"})");
    std::vector<Skin> skins;
    QStringList w;
    EXPECT_NO_THROW(w = f.warnings(&skins));
    EXPECT_NE(findSkin(skins, "ok"), nullptr);
    ASSERT_EQ(w.size(), 1);
    EXPECT_TRUE(w.front().startsWith("Skin folder could not be read: caf"));
    EXPECT_EQ(skins.size(), 5u);
}

TEST(Skin, FifoManifestAndStylesheetAreSkipped) {
    SkinsFixture f;
    fs::create_directories(f.skins / "pipe");
    ASSERT_EQ(mkfifo((f.skins / "pipe" / "skin.json").c_str(), 0600), 0);
    f.manifest("pipecss", R"({"name":"x","style":"Fusion","stylesheet":"s.qss"})");
    ASSERT_EQ(mkfifo((f.skins / "pipecss" / "s.qss").c_str(), 0600), 0);
    std::vector<Skin> skins;
    const QStringList w = f.warnings(&skins);
    EXPECT_TRUE(w.contains("Skin \"pipe\": skin.json is not a regular file"));
    EXPECT_TRUE(w.contains("Skin \"pipecss\": the stylesheet must be a file in the skin's folder"));
    EXPECT_EQ(skins.size(), 4u);
}
#endif

TEST(Skin, ShippedPalettesSetEveryRoleAndDisabledGroup) {
    const QMetaEnum roleEnum = QMetaEnum::fromType<QPalette::ColorRole>();
    for (const char* id : {"win2000", "modern-light", "modern-dark", "high-contrast"}) {
        QFile file(QString(":/skins/%1/skin.json").arg(id));
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        const QJsonObject palette =
            QJsonDocument::fromJson(file.readAll()).object().value("palette").toObject();
        for (const QPalette::ColorRole role : kRoles) {
            EXPECT_TRUE(palette.contains(QLatin1String(roleEnum.valueToKey(role))))
                << id << " " << roleEnum.valueToKey(role);
        }
    }
    for (const Skin& skin : mr::ui::builtInSkins()) {
        EXPECT_NE(skin.palette.color(QPalette::Disabled, QPalette::WindowText),
                  skin.palette.color(QPalette::Active, QPalette::WindowText))
            << skin.id.toStdString();
    }
    const auto builtIns = mr::ui::builtInSkins();
    const Skin& hc = builtIns[3];
    EXPECT_EQ(hc.palette.color(QPalette::Mid), QColor("#808080"));
    EXPECT_EQ(hc.palette.color(QPalette::Dark), QColor("#c0c0c0"));
    EXPECT_EQ(hc.palette.color(QPalette::Light), QColor("#ffffff"));
}

TEST(Skin, NothingCarriesOverFromThePreviousSkin) {
    const SkinReset reset;
    const auto skins = mr::ui::builtInSkins();
    applySkin(*qApp, skins[2]);
    applySkin(*qApp, skins[3]);
    for (const QPalette::ColorRole role : kRoles) {
        EXPECT_EQ(qApp->palette().color(QPalette::Active, role),
                  skins[3].palette.color(QPalette::Active, role))
            << role;
        EXPECT_EQ(qApp->palette().color(QPalette::Disabled, role),
                  skins[3].palette.color(QPalette::Disabled, role))
            << role;
    }
}

namespace {

double luminance(const QColor& c) {
    const auto lin = [](double v) {
        return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}

double contrast(const QColor& a, const QColor& b) {
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QHash<QString, QColor> table(const char* get, const char* post, const char* put, const char* patch,
                             const char* del, const char* other) {
    return {{"GET", QColor(get)},      {"POST", QColor(post)},  {"PUT", QColor(put)},
            {"PATCH", QColor(patch)},  {"DELETE", QColor(del)}, {"HEAD", QColor(other)},
            {"OPTIONS", QColor(other)}};
}

} // namespace

TEST(Skin, BuiltInMethodColours) {
    const auto skins = mr::ui::builtInSkins();
    EXPECT_EQ(findSkin(skins, "win2000")->methodColors,
              table("#0f5c24", "#7f3d00", "#0a4f9c", "#6a2fa8", "#9e0f16", "#474e57"));
    EXPECT_EQ(findSkin(skins, "modern-light")->methodColors,
              table("#17702f", "#9a4a00", "#0a4f9c", "#6a2fa8", "#b0151d", "#4f5761"));
    EXPECT_EQ(findSkin(skins, "modern-dark")->methodColors,
              table("#6cd38a", "#ffad5c", "#7cb8ff", "#c99cff", "#ff7b7b", "#b0b8c0"));
    EXPECT_TRUE(findSkin(skins, "high-contrast")->methodColors.isEmpty());
}

TEST(Skin, MethodColoursAreReadable) {
    for (const Skin& skin : mr::ui::builtInSkins()) {
        for (auto it = skin.methodColors.cbegin(); it != skin.methodColors.cend(); ++it) {
            EXPECT_GE(contrast(it.value(), skin.palette.color(QPalette::Base)), 4.5)
                << skin.id.toStdString() << " " << it.key().toStdString() << " on Base";
            EXPECT_GE(contrast(it.value(), skin.palette.color(QPalette::Window)), 4.5)
                << skin.id.toStdString() << " " << it.key().toStdString() << " on Window";
        }
    }
}

TEST(Skin, UserSkinWithoutMethodsGetsDefaults) {
    SkinsFixture fx;
    fx.manifest("darkish", R"({"name":"D","style":"Fusion","palette":{"Base":"#101010"}})");
    fx.manifest("lightish", R"({"name":"L","style":"Fusion","palette":{"Base":"#fafafa"}})");
    std::vector<Skin> skins;
    EXPECT_TRUE(fx.warnings(&skins).isEmpty());
    EXPECT_EQ(findSkin(skins, "darkish")->methodColors["GET"], QColor("#6cd38a"));
    EXPECT_EQ(findSkin(skins, "lightish")->methodColors["GET"], QColor("#17702f"));
}

TEST(Skin, UserSkinMethods) {
    SkinsFixture fx;
    fx.manifest("m", R"({"name":"M","style":"Fusion","methods":{"get":"#123456","PURGE":"teal"}})");
    std::vector<Skin> skins;
    EXPECT_TRUE(fx.warnings(&skins).isEmpty());
    const Skin* skin = findSkin(skins, "m");
    ASSERT_NE(skin, nullptr);
    EXPECT_EQ(skin->methodColors.size(), 2);
    EXPECT_EQ(skin->methodColors["GET"], QColor("#123456"));
    EXPECT_EQ(skin->methodColors["PURGE"], QColor("teal"));
}

TEST(Skin, BadMethodsAreWarnedAndSkipped) {
    {
        SkinsFixture fx;
        fx.manifest("a", R"({"name":"A","style":"Fusion","methods":[1]})");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        EXPECT_TRUE(w.contains(R"(Skin "a": "methods" must be an object)"))
            << w.join("|").toStdString();
        EXPECT_FALSE(findSkin(skins, "a")->methodColors.isEmpty());
    }
    {
        SkinsFixture fx;
        fx.manifest("b", R"({"name":"B","style":"Fusion","methods":{"G ET":"#000","GET":5}})");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        EXPECT_TRUE(w.contains(R"(Skin "b": "G ET" is not a method name)"));
        EXPECT_TRUE(w.contains(R"(Skin "b": "5" is not a colour for method GET)"));
        EXPECT_TRUE(findSkin(skins, "b")->methodColors.isEmpty());
    }
    {
        SkinsFixture fx;
        std::string json = R"({"name":"C","style":"Fusion","methods":{)";
        for (int i = 0; i < 40; ++i) {
            json += (i != 0 ? "," : "") + std::string("\"M") + std::to_string(i) + "\":\"#000000\"";
        }
        fx.manifest("c", json + "}}");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        EXPECT_TRUE(w.contains(R"(Skin "c": Only the first 32 methods are used)"));
        EXPECT_EQ(findSkin(skins, "c")->methodColors.size(), 32);
    }
    {
        SkinsFixture fx;
        fx.manifest("d", R"({"name":"D","style":"Fusion","methods":{")" + std::string(60000, 'k') +
                             R"(":"#000"}})");
        std::vector<Skin> skins;
        const auto start = std::chrono::steady_clock::now();
        const QStringList w = fx.warnings(&skins);
        EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(1));
        ASSERT_NE(findSkin(skins, "d"), nullptr);
        ASSERT_EQ(w.size(), 1);
        EXPECT_TRUE(w[0].contains("is not a method name"));
        EXPECT_LT(w[0].size(), 120);
    }
    {
        SkinsFixture fx;
        fx.manifest("e", R"({"name":"E","style":"Fusion","methods":{"GET":")" +
                             std::string(60000, 'v') + R"("}})");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        ASSERT_EQ(w.size(), 1);
        EXPECT_LT(w[0].size(), 120);
        EXPECT_TRUE(w[0].contains("is not a colour for method GET"));
    }
    {
        SkinsFixture fx;
        fx.manifest("f",
                    R"({"name":"F","style":"Fusion","methods":{"A\nB":"#000","GET":"x\ny\tz"}})");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        ASSERT_EQ(w.size(), 2);
        for (const QString& line : w) {
            EXPECT_FALSE(line.contains('\n') || line.contains('\t')) << line.toStdString();
        }
    }
    {
        SkinsFixture fx;
        fx.manifest("g",
                    R"({"name":"G","style":"Fusion","methods":{"GET":"#111111","get":"#222222"}})");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        EXPECT_EQ(w, QStringList{R"(Skin "g": "get" repeats method GET; using the first)"});
        EXPECT_EQ(findSkin(skins, "g")->methodColors["GET"], QColor("#111111"));
    }
}

TEST(Skin, ApplySkinPublishesMethodColours) {
    const SkinReset reset;
    const auto skins = mr::ui::builtInSkins();
    const Skin& light = *findSkin(skins, "modern-light");
    applySkin(*qApp, light);
    EXPECT_EQ(mr::ui::detail::methodColor("get"), light.methodColors["GET"]);
    EXPECT_EQ(mr::ui::detail::methodColor("DEL"), light.methodColors["DELETE"]);
    EXPECT_EQ(mr::ui::detail::methodColor("OPT"), light.methodColors["OPTIONS"]);
    EXPECT_FALSE(mr::ui::detail::methodColor("PURGE").isValid());
    applySkin(*qApp, *findSkin(skins, "high-contrast"));
    EXPECT_FALSE(mr::ui::detail::methodColor("GET").isValid());
}

namespace {

QHash<QString, QColor> placeholderTable(const char* global, const char* collection,
                                        const char* environment, const char* local,
                                        const char* function, const char* unresolved) {
    return {{"global", QColor(global)},           {"collection", QColor(collection)},
            {"environment", QColor(environment)}, {"local", QColor(local)},
            {"function", QColor(function)},       {"unresolved", QColor(unresolved)}};
}

} // namespace

TEST(Skin, BuiltInPlaceholderColours) {
    const auto skins = mr::ui::builtInSkins();
    const auto light =
        placeholderTable("#6a2fa8", "#0a4f9c", "#17702f", "#8a4b00", "#a3216f", "#b0151d");
    EXPECT_EQ(findSkin(skins, "win2000")->placeholderColors, light);
    EXPECT_EQ(findSkin(skins, "modern-light")->placeholderColors, light);
    EXPECT_EQ(findSkin(skins, "modern-dark")->placeholderColors,
              placeholderTable("#c99cff", "#7cb8ff", "#6cd38a", "#e6c15c", "#ff8fd0", "#ff7b7b"));
    EXPECT_EQ(findSkin(skins, "high-contrast")->placeholderColors,
              placeholderTable("#ff80ff", "#00ffff", "#00ff00", "#ffff00", "#ffaa33", "#ff5050"));
}

TEST(Skin, PlaceholderColoursAreReadable) {
    for (const Skin& skin : mr::ui::builtInSkins()) {
        EXPECT_EQ(skin.placeholderColors.size(), 6);
        for (auto it = skin.placeholderColors.cbegin(); it != skin.placeholderColors.cend(); ++it) {
            EXPECT_GE(contrast(it.value(), skin.palette.color(QPalette::Base)), 4.5)
                << skin.id.toStdString() << " " << it.key().toStdString() << " on Base";
        }
    }
}

TEST(Skin, UserSkinPlaceholderColours) {
    SkinsFixture fx;
    fx.manifest("one", R"({"name":"O","style":"Fusion","palette":{"Base":"#fafafa"},)"
                       R"("variables":{"function":"#123456"}})");
    fx.manifest("dark", R"({"name":"D","style":"Fusion","palette":{"Base":"#101010"},)"
                        R"("variables":{"function":"#123456"}})");
    std::vector<Skin> skins;
    EXPECT_TRUE(fx.warnings(&skins).isEmpty());
    auto expected =
        placeholderTable("#6a2fa8", "#0a4f9c", "#17702f", "#8a4b00", "#123456", "#b0151d");
    EXPECT_EQ(findSkin(skins, "one")->placeholderColors, expected);
    expected = placeholderTable("#c99cff", "#7cb8ff", "#6cd38a", "#e6c15c", "#123456", "#ff7b7b");
    EXPECT_EQ(findSkin(skins, "dark")->placeholderColors, expected);
}

TEST(Skin, BadPlaceholderColoursAreWarned) {
    {
        SkinsFixture fx;
        fx.manifest("a", R"({"name":"A","style":"Fusion","variables":[1]})");
        std::vector<Skin> skins;
        EXPECT_TRUE(fx.warnings(&skins).contains(R"(Skin "a": "variables" must be an object)"));
        EXPECT_EQ(findSkin(skins, "a")->placeholderColors.size(), 6);
    }
    {
        SkinsFixture fx;
        fx.manifest("b",
                    R"({"name":"B","style":"Fusion","variables":{"locals":"#000","global":5}})");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        EXPECT_TRUE(w.contains(R"(Skin "b": unknown placeholder kind "locals")"));
        EXPECT_TRUE(w.contains(R"(Skin "b": "5" is not a colour for global)"));
        ASSERT_NE(findSkin(skins, "b"), nullptr);
        EXPECT_EQ(findSkin(skins, "b")->placeholderColors["global"], QColor("#6a2fa8"));
    }
    {
        SkinsFixture fx;
        fx.manifest("c", R"({"name":"C","style":"Fusion","variables":{")" +
                             std::string(60000, 'k') + R"(":"#000"}})");
        std::vector<Skin> skins;
        const QStringList w = fx.warnings(&skins);
        ASSERT_EQ(w.size(), 1);
        EXPECT_TRUE(w[0].contains("unknown placeholder kind"));
        EXPECT_LT(w[0].size(), 200);
        EXPECT_NE(findSkin(skins, "c"), nullptr);
    }
}

TEST(Skin, ApplySkinPublishesPlaceholderColours) {
    const SkinReset reset;
    const auto skins = mr::ui::builtInSkins();
    using mr::ui::detail::PlaceholderKind;
    applySkin(*qApp, *findSkin(skins, "modern-dark"));
    EXPECT_EQ(mr::ui::detail::placeholderColor(PlaceholderKind::Function), QColor("#ff8fd0"));
    applySkin(*qApp, *findSkin(skins, "high-contrast"));
    EXPECT_EQ(mr::ui::detail::placeholderColor(PlaceholderKind::Function), QColor("#ffaa33"));
    EXPECT_EQ(mr::ui::detail::placeholderColor(PlaceholderKind::Unresolved), QColor("#ff5050"));
}

TEST(Skin, VariablesEntriesAreCapped) {
    SkinsFixture fx;
    std::string json = R"({"name":"V","style":"Fusion","variables":{)";
    for (int i = 0; i < 2000; ++i) {
        json += (i == 0 ? "\"k" : ",\"k") + std::to_string(i) + "\":\"#000\"";
    }
    json += "}}";
    fx.manifest("v", json);
    std::vector<Skin> skins;
    const QStringList w = fx.warnings(&skins);
    EXPECT_LE(w.size(), 17);
    EXPECT_TRUE(w.contains(R"(Skin "v": Only the first 16 entries of "variables" are used)"));
    ASSERT_NE(findSkin(skins, "v"), nullptr);
    EXPECT_EQ(findSkin(skins, "v")->placeholderColors.size(), 6);
}

TEST(Skin, PlaceholderColourFallsBackToTheLightDefault) {
    const SkinReset reset;
    qApp->setProperty("mr.placeholderColors", QVariantHash{});
    EXPECT_EQ(mr::ui::detail::placeholderColor(mr::ui::detail::PlaceholderKind::Global),
              QColor("#6a2fa8"));
    EXPECT_EQ(mr::ui::detail::placeholderColor(mr::ui::detail::PlaceholderKind::Unresolved),
              QColor("#b0151d"));
}

namespace {

/// A user skin `id` whose stylesheet is `qss`; returns the loaded skin (null when skipped).
const Skin* loadSheetSkin(SkinsFixture& f, const std::string& qss, std::vector<Skin>& skins,
                          QStringList& warnings) {
    f.manifest("sheet", R"({"name":"Sheet","style":"Fusion","stylesheet":"skin.qss"})");
    writeFile(f.skins / "sheet" / "skin.qss", qss);
    warnings = f.warnings(&skins);
    return findSkin(skins, "sheet");
}

} // namespace

TEST(Skin, StylesheetSyntaxErrorWarns) {
    SkinsFixture f;
    std::vector<Skin> skins;
    QStringList w;
    const Skin* skin =
        loadSheetSkin(f, "QLabel color: red; }\nQPushButton { color: blue }", skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_EQ(w, QStringList{"Skin \"sheet\": the stylesheet has a syntax error; Qt dropped the "
                             "broken rules"});
}

TEST(Skin, ValidStylesheetHasNoWarning) {
    SkinsFixture f;
    std::vector<Skin> skins;
    QStringList w;
    ASSERT_NE(
        loadSheetSkin(f, "QLabel { color: red; } /* c */ QPushButton { color: blue }", skins, w),
        nullptr);
    EXPECT_TRUE(w.isEmpty());
}

class SkinUrlOutside : public testing::TestWithParam<const char*> {};

TEST_P(SkinUrlOutside, IsDropped) {
    SkinsFixture f;
    std::vector<Skin> skins;
    QStringList w;
    const std::string qss = std::string("QLabel { color: red; }\nQFrame { background-image: ") +
                            GetParam() + "; }\nQPushButton { color: blue }";
    const Skin* skin = loadSheetSkin(f, qss, skins, w);
    ASSERT_NE(skin, nullptr);
    ASSERT_EQ(w.size(), 1) << w.join("|").toStdString();
    EXPECT_TRUE(w.front().startsWith("Skin \"sheet\": url("));
    EXPECT_TRUE(w.front().endsWith(") points outside the skin folder; the rule was dropped"));
    EXPECT_FALSE(skin->styleSheet.contains("QFrame"));
    EXPECT_TRUE(skin->styleSheet.contains("QLabel { color: red; }"));
    EXPECT_TRUE(skin->styleSheet.contains("QPushButton"));
}

INSTANTIATE_TEST_SUITE_P(Skin, SkinUrlOutside,
                         testing::Values("url(/etc/x.png)", "url(\"../x.png\")", "url('../x.png')",
                                         "url(file:///tmp/x.png)", "url(:/skins/win2000/x.png)",
                                         "URL( sub/../../x.png )", "url(\"a\\2e\\2e/x.png\")",
                                         "url(http://h/x.png)"));

TEST(Skin, UrlInsideFolderIsKept) {
    SkinsFixture f;
    std::vector<Skin> skins;
    QStringList w;
    const Skin* skin = loadSheetSkin(
        f,
        "QFrame { background-image: url(\"img/a.png\"); }\nQLabel { border-image: url(b.png) 3; }",
        skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_TRUE(w.isEmpty()) << w.join("|").toStdString();
    EXPECT_TRUE(skin->styleSheet.contains("QFrame"));
    EXPECT_TRUE(skin->styleSheet.contains("QLabel"));
    // Relative values become absolute paths in the skin's folder, where Qt can find them.
    const QString dir = QDir::fromNativeSeparators(
        QString::fromStdString(fs::weakly_canonical(f.skins / "sheet").generic_string()));
    EXPECT_TRUE(skin->styleSheet.contains("url(\"" + dir + "/img/a.png\")"))
        << skin->styleSheet.toStdString();
    EXPECT_TRUE(skin->styleSheet.contains("url(\"" + dir + "/b.png\")"));
}

#ifndef _WIN32
TEST(Skin, UrlThroughSymlinkOutsideFolderIsDropped) {
    SkinsFixture f;
    std::error_code ec;
    fs::create_directories(f.skins / "sheet", ec);
    fs::create_directory_symlink("/etc", f.skins / "sheet" / "link", ec);
    if (ec) {
        GTEST_SKIP() << "no symlinks";
    }
    std::vector<Skin> skins;
    QStringList w;
    const Skin* skin = loadSheetSkin(f, "QFrame { background-image: url(link/hosts); }", skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_FALSE(skin->styleSheet.contains("QFrame"));
    EXPECT_EQ(w.size(), 1);
}
#endif

TEST(Skin, TooManyRulesIsNotApplied) {
    SkinsFixture f;
    std::string many;
    for (int i = 0; i < 2000; ++i) {
        many += "QLabel { color: red; }\n";
    }
    std::vector<Skin> skins;
    QStringList w;
    const Skin* skin = loadSheetSkin(f, many, skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_TRUE(w.isEmpty());
    EXPECT_FALSE(skin->styleSheet.isEmpty());
    many += "QLabel { color: red; }\n";
    skin = loadSheetSkin(f, many, skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_TRUE(skin->styleSheet.isEmpty());
    EXPECT_EQ(w, QStringList{"Skin \"sheet\": the stylesheet has more than 2,000 rules; it was "
                             "not applied"});
}

TEST(Skin, HugeSelectorListIsNotApplied) {
    SkinsFixture f;
    // One rule whose selector list is 100,000 selectors long: one rule, but Qt matches each.
    std::string huge;
    for (int i = 0; i < 100000; ++i) {
        huge += i == 0 ? "QLabel" : ",QLabel"; // 700 KB: under the 1 MB cap
    }
    huge += " { color: red; }\n";
    std::vector<Skin> skins;
    QStringList w;
    const Skin* skin = loadSheetSkin(f, huge, skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_TRUE(skin->styleSheet.isEmpty());
    EXPECT_EQ(w, QStringList{"Skin \"sheet\": the stylesheet has more than 2,000 selectors; it "
                             "was not applied"});

    // At the cap: 1,000 rules of two selectors each, commas in strings, comments and
    // declarations not counted.
    std::string atCap;
    for (int i = 0; i < 1000; ++i) {
        atCap += "QLabel[text=\"a,b\"] /* x, y */, QPushButton { font-family: \"A\", B; }\n";
    }
    w.clear();
    skin = loadSheetSkin(f, atCap, skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_TRUE(w.isEmpty()) << w.join('|').toStdString();
    EXPECT_FALSE(skin->styleSheet.isEmpty());
    // One more selector is over it.
    atCap += "QFrame { color: red; }\n";
    w.clear();
    skin = loadSheetSkin(f, atCap, skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_TRUE(skin->styleSheet.isEmpty());
    EXPECT_EQ(w, QStringList{"Skin \"sheet\": the stylesheet has more than 2,000 selectors; it "
                             "was not applied"});
}

/// Commas inside `( )` and `[ ]` separate no selectors; a bracket left open (hostile input) does
/// not hide the commas after it, nor does a closer with nothing open.
TEST(Skin, SelectorCountSkipsBracketsAndSurvivesUnbalancedOnes) {
    SkinsFixture f;
    std::vector<Skin> skins;
    QStringList w;
    const auto selectorWarning = [&w] { return w.filter("more than 2,000 selectors").size(); };
    // 1,000 rules of two selectors each: at the cap only if the bracketed commas do not count.
    std::string bracketed;
    for (int i = 0; i < 1000; ++i) {
        bracketed += "QPushButton[flat=x,y], QLabel:not(a, b) { color: red; }\n";
    }
    ASSERT_NE(loadSheetSkin(f, bracketed, skins, w), nullptr);
    EXPECT_EQ(selectorWarning(), 0) << w.join('|').toStdString();

    // 2,000 top-level selectors in one rule pass; 2,001 do not.
    std::string list = "QLabel";
    for (int i = 1; i < 2000; ++i) {
        list += ",QLabel";
    }
    const Skin* skin = loadSheetSkin(f, list + " { color: red; }\n", skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_EQ(selectorWarning(), 0) << w.join('|').toStdString();
    skin = loadSheetSkin(f, list + ",QLabel { color: red; }\n", skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_EQ(selectorWarning(), 1) << w.join('|').toStdString();
    EXPECT_TRUE(skin->styleSheet.isEmpty());

    // An unbalanced `(` before a huge list: the list still counts.
    std::string open = "QLabel:not(a";
    for (int i = 0; i < 100000; ++i) {
        open += ",QLabel";
    }
    skin = loadSheetSkin(f, open + " { color: red; }\n", skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_EQ(selectorWarning(), 1) << w.join('|').toStdString();
    EXPECT_TRUE(skin->styleSheet.isEmpty());

    // Closers with nothing open do not push the depth below zero: the commas after them count.
    skin = loadSheetSkin(f, "))]]" + list + ",QLabel { color: red; }\n", skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_EQ(selectorWarning(), 1) << w.join('|').toStdString();
    // A closed group's commas are forgotten, the ones after it count.
    skin = loadSheetSkin(f, "QLabel:not(a, b)," + list + " { color: red; }\n", skins, w);
    ASSERT_NE(skin, nullptr);
    EXPECT_EQ(selectorWarning(), 1) << w.join('|').toStdString();
}

TEST(Skin, BuiltInManifestWarningsFailTheTest) {
    QStringList w;
    const auto skins = mr::ui::builtInSkins(&w);
    EXPECT_EQ(skins.size(), 4u);
    EXPECT_TRUE(w.isEmpty()) << w.join("|").toStdString();
}

#ifndef _WIN32
TEST(Skin, NonUtf8FolderAfterTheCapIsReported) {
    SkinsFixture f;
    for (int i = 0; i < 70; ++i) {
        std::string id = i < 10 ? "s0" : "s";
        id += std::to_string(i);
        f.manifest(id, R"({"name":"x","style":"Fusion"})");
    }
    std::error_code ec;
    fs::create_directories(f.skins / std::string("z\xe9"), ec);
    if (ec) {
        GTEST_SKIP() << "file system refuses non-UTF-8 names";
    }
    std::vector<Skin> skins;
    const QStringList w = f.warnings(&skins);
    EXPECT_EQ(skins.size(), 4u + 64u);
    ASSERT_EQ(w.size(), 2) << w.join("|").toStdString();
    EXPECT_TRUE(w.contains("Only the first 64 skins in the skins folder are used"));
    EXPECT_TRUE(std::ranges::any_of(
        w, [](const QString& m) { return m.startsWith("Skin folder could not be read: z"); }));
}
#endif
