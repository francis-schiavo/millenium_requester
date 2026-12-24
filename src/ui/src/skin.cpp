#include "method_colors.h"

#include <QApplication>
#include <QColor>
#include <QFile>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QStyle>
#include <QStyleFactory>
#include <QVariantHash>
#include <algorithm>
#include <memory>
#include <mr/ui/app_paths.h>
#include <mr/ui/skin.h>
#include <system_error>

namespace mr::ui {

namespace {

constexpr qint64 kMaxManifestBytes = qint64{64} * 1024;
constexpr size_t kMaxUserSkins = 64;
constexpr size_t kBuiltInCount = 4;
constexpr qint64 kMaxStyleSheetBytes = qint64{1024} * 1024;
constexpr int kMaxMethods = 32;
constexpr int kMaxVariableEntries = 16;
constexpr qsizetype kMaxShownKey = 40;

void warn(QStringList* warnings, const QString& id, const QString& text) {
    if (warnings != nullptr) {
        warnings->push_back(QString("Skin \"%1\": %2").arg(id, text));
    }
}

/// Reads at most `limit + 1` bytes; sets `tooBig` when the file is longer than `limit`.
bool readLimited(const QString& path, qint64 limit, QByteArray& out, bool& tooBig) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    out = file.read(limit + 1);
    tooBig = out.size() > limit;
    return true;
}

/// `path` as a QString without throwing; `valid` (optional) tells whether the name was valid UTF-8.
QString pathToQString(const std::filesystem::path& path, bool* valid) {
#ifdef _WIN32
    if (valid != nullptr) {
        *valid = true;
    }
    return QString::fromStdWString(path.native());
#else
    const std::string& bytes = path.native();
    if (valid != nullptr) {
        *valid = QByteArrayView(bytes.data(), static_cast<qsizetype>(bytes.size())).isValidUtf8();
    }
    return QFile::decodeName(QByteArray(bytes.data(), static_cast<qsizetype>(bytes.size())));
#endif
}

/// `name` (a file name from a manifest) as a path without throwing.
std::filesystem::path nameToPath(const QString& name) {
#ifdef _WIN32
    return std::filesystem::path(name.toStdWString());
#else
    const QByteArray bytes = name.toUtf8();
    return {std::string(bytes.constData(), static_cast<size_t>(bytes.size()))};
#endif
}

bool isPlainFileName(const QString& name) {
    return !name.isEmpty() && name != "." && name != ".." && !name.contains('/') &&
           !name.contains('\\') && !name.contains(':') && !name.contains(QChar(0));
}

/// Reads role/colour pairs into the Active+Inactive+Disabled groups, or only Disabled.
void readColors(const QJsonObject& object, const QString& id, bool disabledOnly, Skin& skin,
                QStringList* warnings) {
    const QMetaEnum roles = QMetaEnum::fromType<QPalette::ColorRole>();
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QString role = it.key();
        if (!disabledOnly && role == QLatin1String("disabled")) {
            continue; // handled below
        }
        int value = -1;
        for (int i = 0; i < roles.keyCount(); ++i) {
            if (role == QLatin1String(roles.key(i))) {
                value = roles.value(i);
                break;
            }
        }
        if (value < 0 || value == QPalette::NoRole || value >= QPalette::NColorRoles) {
            warn(warnings, id, QString("unknown palette role \"%1\"").arg(role));
            continue;
        }
        const QString text = it.value().toString();
        const QColor color = QColor::fromString(text);
        if (!it.value().isString() || !color.isValid()) {
            const QString shown =
                it.value().isString()
                    ? text
                    : QString::fromUtf8(
                          QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact));
            warn(warnings, id, QString("\"%1\" is not a colour for %2").arg(shown, role));
            continue;
        }
        const auto colorRole = static_cast<QPalette::ColorRole>(value);
        if (disabledOnly) {
            skin.palette.setColor(QPalette::Disabled, colorRole, color);
        } else {
            skin.palette.setColor(colorRole, color);
        }
    }
}

/// Reads the manifest "palette" object, including its optional "disabled" object.
void readPalette(const QJsonObject& object, const QString& id, Skin& skin, QStringList* warnings) {
    readColors(object, id, false, skin, warnings);
    if (object.value("disabled").isObject()) {
        readColors(object.value("disabled").toObject(), id, true, skin, warnings);
    }
}

/// True for 1-32 characters of A-Z a-z 0-9 - _.
bool isMethodName(const QString& key) {
    if (key.isEmpty() || key.size() > 32) {
        return false;
    }
    return std::ranges::all_of(key, [](QChar c) {
        const char16_t u = c.unicode();
        return (u >= u'A' && u <= u'Z') || (u >= u'a' && u <= u'z') || (u >= u'0' && u <= u'9') ||
               u == u'-' || u == u'_';
    });
}

/// Text from a skin file for a warning: control characters and line separators become spaces and
/// anything over 40 characters is cut and ends in "...".
QString shownText(const QString& text) {
    QString out = text.left(kMaxShownKey + 1);
    for (QChar& c : out) {
        if (c.category() == QChar::Other_Control || c == QChar(0x2028) || c == QChar(0x2029)) {
            c = QChar(' ');
        }
    }
    if (text.size() > kMaxShownKey) {
        out.truncate(kMaxShownKey);
        if (out.back().isHighSurrogate()) {
            out.chop(1);
        }
        out += QStringLiteral("...");
    }
    return out;
}

/// Reads the manifest "methods" object into `skin.methodColors` (replacing the defaults).
void readMethods(const QJsonValue& value, const QString& id, Skin& skin, QStringList* warnings) {
    if (!value.isObject()) {
        warn(warnings, id, R"("methods" must be an object)");
        skin.methodColors = detail::defaultMethodColors(skin.palette);
        return;
    }
    const QJsonObject object = value.toObject();
    int seen = 0;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (++seen > kMaxMethods) {
            warn(warnings, id, "Only the first 32 methods are used");
            break;
        }
        const QString key = it.key();
        if (!isMethodName(key)) {
            warn(warnings, id, QString("\"%1\" is not a method name").arg(shownText(key)));
            continue;
        }
        const QString upper = key.toUpper();
        const QString text = it.value().toString();
        const QColor color = QColor::fromString(text);
        if (!it.value().isString() || !color.isValid()) {
            QString shown = text;
            if (!it.value().isString()) {
                shown = QString::fromUtf8(
                    QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact));
                shown = shown.mid(1, shown.size() - 2); // the array brackets
            }
            warn(warnings, id,
                 QString("\"%1\" is not a colour for method %2").arg(shownText(shown), upper));
            continue;
        }
        if (skin.methodColors.contains(upper)) {
            warn(warnings, id,
                 QString("\"%1\" repeats method %2; using the first").arg(key, upper));
            continue;
        }
        skin.methodColors.insert(upper, color);
    }
}

/// Reads the manifest "variables" object into `skin.placeholderColors`: each valid key overrides
/// the default for the skin's `Base`; the other keys keep it.
void readVariables(const QJsonValue& value, const QString& id, Skin& skin, QStringList* warnings) {
    skin.placeholderColors = detail::defaultPlaceholderColors(skin.palette);
    if (!value.isObject()) {
        warn(warnings, id, R"("variables" must be an object)");
        return;
    }
    const QJsonObject object = value.toObject();
    int seen = 0;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (++seen > kMaxVariableEntries) {
            warn(warnings, id, R"(Only the first 16 entries of "variables" are used)");
            break;
        }
        const QString key = it.key();
        if (!skin.placeholderColors.contains(key)) {
            warn(warnings, id, QString("unknown placeholder kind \"%1\"").arg(shownText(key)));
            continue;
        }
        const QString text = it.value().toString();
        const QColor color = QColor::fromString(text);
        if (!it.value().isString() || !color.isValid()) {
            QString shown = text;
            if (!it.value().isString()) {
                shown = QString::fromUtf8(
                    QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact));
                shown = shown.mid(1, shown.size() - 2); // the array brackets
            }
            warn(warnings, id, QString("\"%1\" is not a colour for %2").arg(shownText(shown), key));
            continue;
        }
        skin.placeholderColors.insert(key, color);
    }
}

/// Loads the skin in `dir`. `fsDir` is the same folder as a filesystem path, or empty for
/// built-ins (resources: no symlink checks). Returns false when the skin must be skipped.
bool loadOne(const QString& dir, const std::filesystem::path& fsDir, const QString& id,
             bool builtIn, Skin& skin, QStringList* warnings) {
    QByteArray bytes;
    bool tooBig = false;
    if (!builtIn) {
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(fsDir / "skin.json", ec);
        if (ec || status.type() == std::filesystem::file_type::not_found) {
            return false; // no manifest: not a skin, silently ignored
        }
        if (status.type() != std::filesystem::file_type::regular) {
            warn(warnings, id, "skin.json is not a regular file");
            return false;
        }
    }
    if (!readLimited(dir + "/skin.json", kMaxManifestBytes, bytes, tooBig)) {
        if (!builtIn) {
            warn(warnings, id, "skin.json could not be read");
        }
        return false;
    }
    if (tooBig) {
        warn(warnings, id, "skin.json is larger than 64 KB");
        return false;
    }
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        warn(warnings, id, "skin.json is not valid JSON");
        return false;
    }
    const QJsonObject root = doc.object();
    const QString name = root.value("name").toString();
    const QString style = root.value("style").toString();
    if (name.isEmpty() || style.isEmpty()) {
        warn(warnings, id, R"(skin.json needs "name" and "style")");
        return false;
    }

    skin = Skin{};
    skin.id = id;
    skin.name = name;
    skin.builtIn = builtIn;
    skin.baseStyle = "Fusion";
    bool styleFound = false;
    for (const QString& key : QStyleFactory::keys()) {
        if (key.compare(style, Qt::CaseInsensitive) == 0) {
            skin.baseStyle = key;
            styleFound = true;
            break;
        }
    }
    if (!styleFound) {
        warn(warnings, id, QString("unknown style \"%1\"; using Fusion").arg(style));
    }

    // Start from the style's own palette so nothing carries over from the previous skin.
    if (const std::unique_ptr<QStyle> base(QStyleFactory::create(skin.baseStyle)); base) {
        skin.palette = base->standardPalette();
    }
    if (root.value("palette").isObject()) {
        readPalette(root.value("palette").toObject(), id, skin, warnings);
    }
    skin.editorTheme = root.value("editorTheme").toString();
    if (root.contains("methods")) {
        readMethods(root.value("methods"), id, skin, warnings);
    } else {
        skin.methodColors = detail::defaultMethodColors(skin.palette);
    }
    if (root.contains("variables")) {
        readVariables(root.value("variables"), id, skin, warnings);
    } else {
        skin.placeholderColors = detail::defaultPlaceholderColors(skin.palette);
    }

    if (root.value("font").isObject()) {
        const QJsonObject font = root.value("font").toObject();
        for (const auto& family : font.value("families").toArray()) {
            if (family.isString() && !family.toString().isEmpty()) {
                skin.fontFamilies.push_back(family.toString());
            }
        }
        const int size = font.value("pointSize").toInt(0);
        skin.fontPointSize = (size >= 4 && size <= 72) ? size : 0;
    }

    const QString sheet = root.value("stylesheet").toString();
    if (!sheet.isEmpty()) {
        static const QString kBadPath = "the stylesheet must be a file in the skin's folder";
        if (!isPlainFileName(sheet)) {
            warn(warnings, id, kBadPath);
            return false;
        }
        if (!builtIn) {
            std::error_code ec;
            const auto status = std::filesystem::symlink_status(fsDir / nameToPath(sheet), ec);
            if (ec || status.type() != std::filesystem::file_type::regular) {
                warn(warnings, id, kBadPath);
                return false;
            }
        }
        QByteArray css;
        if (!readLimited(dir + "/" + sheet, kMaxStyleSheetBytes, css, tooBig)) {
            warn(warnings, id, kBadPath);
            return false;
        }
        if (tooBig) {
            warn(warnings, id, "the stylesheet is larger than 1 MB");
            return false;
        }
        skin.styleSheet = QString::fromUtf8(css);
    }
    return true;
}

} // namespace

std::vector<Skin> builtInSkins() {
    std::vector<Skin> skins;
    for (const char* id : {"win2000", "modern-light", "modern-dark", "high-contrast"}) {
        Skin skin;
        if (!loadOne(QString(":/skins/") + id, {}, id, true, skin, nullptr)) {
            // A broken built-in is a programming error; keep the list complete anyway.
            Q_ASSERT_X(false, "builtInSkins", id);
            skin = Skin{};
            skin.id = id;
            skin.name = id;
            skin.baseStyle = "Fusion";
            skin.builtIn = true;
        }
        skins.push_back(std::move(skin));
    }
    return skins;
}

std::vector<Skin> loadSkins(const std::filesystem::path& userSkinsDir, QStringList* warnings) {
    std::vector<Skin> skins = builtInSkins();
    std::error_code ec;
    std::filesystem::directory_iterator it(userSkinsDir, ec);
    if (ec) {
        return skins;
    }
    std::vector<std::filesystem::path> folders;
    for (const std::filesystem::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) {
            break;
        }
        std::error_code statusError;
        if (it->is_directory(statusError)) {
            folders.push_back(it->path());
        }
    }
    std::ranges::sort(folders);

    size_t loaded = 0;
    for (const std::filesystem::path& folder : folders) {
        bool nameValid = true;
        QString id = pathToQString(folder.filename(), &nameValid);
        if (!nameValid) {
            if (warnings != nullptr) {
                warnings->push_back("Skin folder could not be read: " + id);
            }
            continue;
        }
        if (loaded >= kMaxUserSkins) {
            if (warnings != nullptr) {
                warnings->push_back("Only the first 64 skins in the skins folder are used");
            }
            break;
        }
        const QString dir = pathToQString(folder, nullptr);
        // Built-in ids are reserved: a taken id becomes "user-<id>", then "user-<id>-2", ...
        const auto taken = [&skins](const QString& candidate) {
            return findSkin(skins, candidate) != nullptr;
        };
        if (taken(id)) {
            const QString baseId = id;
            id = "user-" + baseId;
            for (int n = 2; taken(id); ++n) {
                id = "user-" + baseId + "-" + QString::number(n);
            }
        }
        try {
            Skin skin;
            if (loadOne(dir, folder, id, false, skin, warnings)) {
                skins.push_back(std::move(skin));
                ++loaded;
            }
        } catch (const std::exception&) {
            if (warnings != nullptr) {
                warnings->push_back("Skin folder could not be read: " + id);
            }
        }
    }
    std::ranges::stable_sort(skins.begin() + static_cast<std::ptrdiff_t>(kBuiltInCount),
                             skins.end(), [](const Skin& a, const Skin& b) { return a.id < b.id; });
    return skins;
}

const Skin* findSkin(const std::vector<Skin>& skins, const QString& id) {
    const auto it = std::ranges::find_if(skins, [&id](const Skin& skin) { return skin.id == id; });
    return it == skins.end() ? nullptr : &*it;
}

void applySkin(QApplication& app, const Skin& skin) {
    // The system font, remembered the first time so a skin without a font can restore it.
    if (!app.property("mr.systemFont").isValid()) {
        app.setProperty("mr.systemFont", app.font());
    }
    // Before the palette changes, so editors re-picking their theme on it see the new name.
    app.setProperty("mr.editorTheme", skin.editorTheme);
    QVariantHash methods;
    for (auto it = skin.methodColors.cbegin(); it != skin.methodColors.cend(); ++it) {
        methods.insert(it.key(), it.value());
    }
    app.setProperty("mr.methodColors", methods);
    QVariantHash placeholders;
    for (auto it = skin.placeholderColors.cbegin(); it != skin.placeholderColors.cend(); ++it) {
        placeholders.insert(it.key(), it.value());
    }
    app.setProperty("mr.placeholderColors", placeholders);
    app.setProperty("mr.skinId", skin.id);
    QStyle* style = QStyleFactory::create(skin.baseStyle);
    if (style == nullptr) {
        style = QStyleFactory::create("Fusion");
    }
    if (style != nullptr) {
        app.setStyle(style);
    }
    app.setPalette(skin.palette);

    auto font = app.property("mr.systemFont").value<QFont>();
    if (!skin.fontFamilies.isEmpty()) {
        font.setFamilies(skin.fontFamilies);
    }
    if (skin.fontPointSize > 0) {
        font.setPointSize(skin.fontPointSize);
    }
    app.setFont(font);

    app.setStyleSheet(skin.styleSheet);
}

std::filesystem::path userSkinsDir(const AppPaths& paths) { return paths.configDir / "skins"; }

} // namespace mr::ui
