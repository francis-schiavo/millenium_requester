#include "method_colors.h"

#include <QApplication>
#include <QByteArray>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1String>
#include <QMetaEnum>
#include <QPalette>
#include <QRegularExpression>
#include <QString>
#include <QStyle>
#include <QStyleFactory>
#include <QVariantHash>
#include <QWidget>
#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <mr/ui/app_paths.h>
#include <mr/ui/skin.h>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

constexpr qint64 kMaxManifestBytes = qint64{64} * 1024;
constexpr size_t kMaxUserSkins = 64;
constexpr size_t kBuiltInCount = 4;
constexpr qint64 kMaxStyleSheetBytes = qint64{1024} * 1024;
constexpr int kMaxStyleSheetRules = 2000;
// The cap is written out in its warning ("more than 2,000 rules"), in docs/skins.md and in the
// tests; change all of them together.
static_assert(kMaxStyleSheetRules == 2000, "change the message, docs/skins.md and the test too");
// Selectors cost Qt as rules do: one rule with a huge selector list is capped too. Written out in
// its warning ("more than 2,000 selectors"), in docs/skins.md and in the tests.
constexpr int kMaxStyleSheetSelectors = 2000;
static_assert(kMaxStyleSheetSelectors == 2000,
              "change the message, docs/skins.md and the test too");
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

/// One piece of a stylesheet: a top-level rule (selector and block) or loose text.
struct SheetPart {
    QString text;
    bool isRule = false;
};

/// Index just past a comment starting at `i` (which must hold `/*`), or the end of `css`.
qsizetype skipComment(const QString& css, qsizetype i) {
    const qsizetype close = css.indexOf(QLatin1String("*/"), i + 2);
    return close < 0 ? css.size() : close + 2;
}

/// Index just past a quoted string starting at `i` (which holds the quote), or the end of `css`.
qsizetype skipString(const QString& css, qsizetype i) {
    const QChar quote = css.at(i);
    for (++i; i < css.size(); ++i) {
        if (css.at(i) == QChar('\\')) {
            ++i;
        } else if (css.at(i) == quote || css.at(i) == QChar('\n')) {
            return i + 1;
        }
    }
    return css.size();
}

/// Splits `css` at its top-level `{ ... }` blocks (comments and strings are skipped when looking
/// for braces).
std::vector<SheetPart> splitRules(const QString& css) {
    std::vector<SheetPart> parts;
    qsizetype start = 0;
    int depth = 0;
    bool block = false;
    for (qsizetype i = 0; i < css.size();) {
        const QChar c = css.at(i);
        if (c == QChar('/') && i + 1 < css.size() && css.at(i + 1) == QChar('*')) {
            i = skipComment(css, i);
        } else if (c == QChar('"') || c == QChar('\'')) {
            i = skipString(css, i);
        } else {
            if (c == QChar('{')) {
                ++depth;
                block = true;
            } else if (c == QChar('}') && depth > 0) {
                --depth;
                if (depth == 0) {
                    parts.push_back({css.mid(start, i + 1 - start), true});
                    start = i + 1;
                    block = false;
                }
            }
            ++i;
        }
    }
    if (start < css.size()) {
        parts.push_back({css.mid(start), block});
    }
    return parts;
}

/// The selectors of the rule @p rule (one part of `splitRules`): one, plus each comma before its
/// `{` outside comments, strings, `( )` and `[ ]` (`:not(a, b)` and `[a=x,y]` are one selector
/// each). One pass. Hostile brackets cannot hide commas: a closer with nothing open is ignored
/// (the depth never goes below 0), and the commas inside a group still open at the `{` (an
/// unbalanced `(`) are counted after all.
qsizetype selectorCount(const QString& rule) {
    qsizetype count = 1;
    qsizetype depth = 0;
    qsizetype inGroup = 0; // commas inside the open `( )`/`[ ]` groups
    for (qsizetype i = 0; i < rule.size();) {
        const QChar c = rule.at(i);
        if (c == QChar('/') && i + 1 < rule.size() && rule.at(i + 1) == QChar('*')) {
            i = skipComment(rule, i);
            continue;
        }
        if (c == QChar('"') || c == QChar('\'')) {
            i = skipString(rule, i);
            continue;
        }
        if (c == QChar('{')) {
            break;
        }
        if (c == QChar('(') || c == QChar('[')) {
            ++depth;
        } else if ((c == QChar(')') || c == QChar(']')) && depth > 0) {
            if (--depth == 0) {
                inGroup = 0;
            }
        } else if (c == QChar(',') && depth == 0) {
            ++count;
        } else if (c == QChar(',')) {
            ++inGroup;
        }
        ++i;
    }
    return count + inGroup;
}

/// The skin folder's real path, with a trailing slash.
QString realFolder(const std::filesystem::path& fsDir) {
    std::error_code ec;
    const auto real = std::filesystem::weakly_canonical(fsDir, ec);
    const QString text = QDir::fromNativeSeparators(pathToQString(ec ? fsDir : real, nullptr));
    return text.endsWith(QChar('/')) ? text : text + QChar('/');
}

/// The absolute path of the file a `url()` value names inside the skin folder `folder` (a real
/// path with a trailing slash), or an empty string when the value points anywhere else.
QString urlInsideFolder(const QString& value, const QString& folder) {
    static const QRegularExpression scheme(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*:"));
    if (value.isEmpty() || value.contains(QChar(0)) || value.contains(QChar('\\')) ||
        value.startsWith(QChar('/')) || value.startsWith(QChar(':')) ||
        value.startsWith(QChar('~')) || scheme.match(value).hasMatch()) {
        return {};
    }
    std::error_code ec;
    const auto real = std::filesystem::weakly_canonical(nameToPath(folder + value), ec);
    if (ec) {
        return {};
    }
    const QString path = QDir::fromNativeSeparators(pathToQString(real, nullptr));
    return path.startsWith(folder) && path.size() > folder.size() ? path : QString();
}

/// Checks the `url()` values of one rule. Returns the rule with each value rewritten to the
/// absolute path of its file, or nullopt (and warns) when a value points outside `folder`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): rule text, folder and skin id
std::optional<QString> checkUrls(const QString& rule, const QString& folder, const QString& id,
                                 QStringList* warnings) {
    QString out;
    qsizetype copied = 0;
    for (qsizetype i = 0; i < rule.size();) {
        const QChar c = rule.at(i);
        if (c == QChar('/') && i + 1 < rule.size() && rule.at(i + 1) == QChar('*')) {
            i = skipComment(rule, i);
            continue;
        }
        if (c == QChar('"') || c == QChar('\'')) {
            i = skipString(rule, i);
            continue;
        }
        const bool isUrl =
            i + 4 <= rule.size() &&
            rule.mid(i, 4).compare(QLatin1String("url("), Qt::CaseInsensitive) == 0 &&
            (i == 0 || !(rule.at(i - 1).isLetterOrNumber() || rule.at(i - 1) == QChar('-') ||
                         rule.at(i - 1) == QChar('_')));
        if (!isUrl) {
            ++i;
            continue;
        }
        qsizetype pos = i + 4;
        while (pos < rule.size() && rule.at(pos).isSpace()) {
            ++pos;
        }
        QString value;
        qsizetype end = 0;
        if (pos < rule.size() && (rule.at(pos) == QChar('"') || rule.at(pos) == QChar('\''))) {
            const qsizetype stringEnd = skipString(rule, pos);
            value = rule.mid(pos + 1, stringEnd - pos - 2);
            end = rule.indexOf(QChar(')'), stringEnd);
            end = end < 0 ? rule.size() : end + 1;
        } else {
            const qsizetype close = rule.indexOf(QChar(')'), pos);
            end = close < 0 ? rule.size() : close + 1;
            value = rule.mid(pos, (close < 0 ? rule.size() : close) - pos).trimmed();
        }
        const QString path = urlInsideFolder(value, folder);
        if (path.isEmpty()) {
            warn(warnings, id,
                 QString("url(%1) points outside the skin folder; the rule was dropped")
                     .arg(shownText(value)));
            return std::nullopt;
        }
        QString escaped = path;
        escaped.replace(QChar('\\'), QStringLiteral("\\\\"))
            .replace(QChar('"'), QStringLiteral("\\\""));
        out += rule.mid(copied, i - copied) + QStringLiteral("url(\"") + escaped +
               QStringLiteral("\")");
        copied = end;
        i = end;
    }
    return out + rule.mid(copied);
}

/// Message handler state for `styleSheetParses`.
QtMessageHandler gPreviousHandler = nullptr;
bool gParseFailed = false;

void parseWatcher(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (message.contains(QLatin1String("Could not parse stylesheet"))) {
        gParseFailed = true;
        return;
    }
    if (gPreviousHandler != nullptr) {
        gPreviousHandler(type, context, message);
    }
}

/// True when Qt parses `css` without a "Could not parse stylesheet" message. Applies it to a
/// hidden widget. Without a QApplication nothing can be checked and the answer is true.
bool styleSheetParses(const QString& css) {
    if (qApp == nullptr) {
        return true;
    }
    gParseFailed = false;
    gPreviousHandler = qInstallMessageHandler(parseWatcher);
    {
        QWidget probe;
        probe.setStyleSheet(css);
        probe.ensurePolished();
    }
    qInstallMessageHandler(gPreviousHandler);
    gPreviousHandler = nullptr;
    return !gParseFailed;
}

/// Checks a stylesheet read from a skin. A user skin's rules with a `url()` outside `fsDir` are
/// dropped with a warning, and more than 2,000 rules or 2,000 selectors mean no stylesheet at all.
/// Built-ins keep their `:/` URLs. Warns when Qt cannot parse the result (when `warnings` is set).
QString checkedStyleSheet(const QString& css, const std::filesystem::path& fsDir, const QString& id,
                          bool builtIn, QStringList* warnings) {
    QString result = css;
    if (!builtIn) {
        const std::vector<SheetPart> parts = splitRules(css);
        const auto rules =
            std::ranges::count_if(parts, [](const SheetPart& p) { return p.isRule; });
        if (rules > kMaxStyleSheetRules) {
            warn(warnings, id, "the stylesheet has more than 2,000 rules; it was not applied");
            return {};
        }
        qsizetype selectors = 0;
        for (const SheetPart& part : parts) {
            if (part.isRule) {
                selectors += selectorCount(part.text);
            }
        }
        if (selectors > kMaxStyleSheetSelectors) {
            warn(warnings, id, "the stylesheet has more than 2,000 selectors; it was not applied");
            return {};
        }
        const QString folder = realFolder(fsDir);
        result.clear();
        for (const SheetPart& part : parts) {
            if (const auto checked = checkUrls(part.text, folder, id, warnings); checked) {
                result += *checked;
            }
        }
    }
    if ((warnings != nullptr) && !styleSheetParses(result)) {
        warn(warnings, id, "the stylesheet has a syntax error; Qt dropped the broken rules");
    }
    return result;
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
        skin.styleSheet = checkedStyleSheet(QString::fromUtf8(css), fsDir, id, builtIn, warnings);
    }
    return true;
}

} // namespace

std::vector<Skin> builtInSkins(QStringList* warnings) {
    std::vector<Skin> skins;
    for (const char* id : {"win2000", "modern-light", "modern-dark", "high-contrast"}) {
        Skin skin;
        if (!loadOne(QString(":/skins/") + id, {}, id, true, skin, warnings)) {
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
    std::vector<Skin> skins = builtInSkins(nullptr);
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
    bool capReported = false;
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
            // Past the cap folders are only listed to report names that cannot be read.
            if (!capReported && warnings != nullptr) {
                warnings->push_back("Only the first 64 skins in the skins folder are used");
            }
            capReported = true;
            continue;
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
        // The style's own name: under a style sheet `QApplication::style()` has none.
        app.setProperty("mr.baseStyleName", style->name());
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
