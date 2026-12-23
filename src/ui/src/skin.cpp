#include <QApplication>
#include <QColor>
#include <QFile>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QStyleFactory>
#include <algorithm>
#include <mr/ui/app_paths.h>
#include <mr/ui/skin.h>
#include <system_error>

namespace mr::ui {

namespace {

constexpr qint64 kMaxManifestBytes = qint64{64} * 1024;
constexpr qint64 kMaxStyleSheetBytes = qint64{1024} * 1024;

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

bool isPlainFileName(const QString& name) {
    return !name.isEmpty() && name != "." && name != ".." && !name.contains('/') &&
           !name.contains('\\') && !name.contains(':') && !name.contains(QChar(0));
}

void readPalette(const QJsonObject& object, const QString& id, Skin& skin, QStringList* warnings) {
    const QMetaEnum roles = QMetaEnum::fromType<QPalette::ColorRole>();
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QString role = it.key();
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
        skin.palette.setColor(static_cast<QPalette::ColorRole>(value), color);
    }
}

/// Loads the skin in `dir`. `fsDir` is the same folder as a filesystem path, or empty for
/// built-ins (resources: no symlink checks). Returns false when the skin must be skipped.
bool loadOne(const QString& dir, const std::filesystem::path& fsDir, const QString& id,
             bool builtIn, Skin& skin, QStringList* warnings) {
    QByteArray bytes;
    bool tooBig = false;
    if (!readLimited(dir + "/skin.json", kMaxManifestBytes, bytes, tooBig)) {
        return false; // no manifest: not a skin, silently ignored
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

    if (root.value("palette").isObject()) {
        readPalette(root.value("palette").toObject(), id, skin, warnings);
    }
    skin.editorTheme = root.value("editorTheme").toString();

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
            const auto status = std::filesystem::symlink_status(fsDir / sheet.toStdWString(), ec);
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
        if (loadOne(QString(":/skins/") + id, {}, id, true, skin, nullptr)) {
            skins.push_back(std::move(skin));
        }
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

    std::vector<Skin> user;
    for (const std::filesystem::path& folder : folders) {
        QString id = QString::fromStdWString(folder.filename().wstring());
        const QString dir = QString::fromStdWString(folder.wstring());
        if (findSkin(skins, id) != nullptr) {
            id = "user-" + id;
        }
        Skin skin;
        if (loadOne(dir, folder, id, false, skin, warnings)) {
            user.push_back(std::move(skin));
        }
    }
    std::ranges::sort(user, [](const Skin& a, const Skin& b) { return a.id < b.id; });
    for (Skin& skin : user) {
        skins.push_back(std::move(skin));
    }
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
    app.setProperty("mr.editorTheme", skin.editorTheme);
}

std::filesystem::path userSkinsDir(const AppPaths& paths) { return paths.configDir / "skins"; }

} // namespace mr::ui
