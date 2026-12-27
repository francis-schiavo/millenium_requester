#include "method_colors.h"

#include <QColor>
#include <QCoreApplication>
#include <QHash>
#include <QLatin1String>
#include <QPalette>
#include <QString>
#include <QVariantHash>

namespace mr::ui::detail {

// The light and dark sets copy the "methods" of the modern-light and modern-dark skin.json files
// (src/ui/skins/); change both together.
QHash<QString, QColor> defaultMethodColors(const QPalette& palette) {
    const bool light = palette.color(QPalette::Base).lightnessF() >= 0.5;
    const auto make = [](const char* get, const char* post, const char* put, const char* patch,
                         const char* del, const char* other) {
        return QHash<QString, QColor>{
            {"GET", QColor(QLatin1String(get))},      {"POST", QColor(QLatin1String(post))},
            {"PUT", QColor(QLatin1String(put))},      {"PATCH", QColor(QLatin1String(patch))},
            {"DELETE", QColor(QLatin1String(del))},   {"HEAD", QColor(QLatin1String(other))},
            {"OPTIONS", QColor(QLatin1String(other))}};
    };
    return light ? make("#17702f", "#9a4a00", "#0a4f9c", "#6a2fa8", "#b0151d", "#4f5761")
                 : make("#6cd38a", "#ffad5c", "#7cb8ff", "#c99cff", "#ff7b7b", "#b0b8c0");
}

QColor methodColor(const QString& method) {
    const QCoreApplication* app = QCoreApplication::instance();
    if (app == nullptr) {
        return {};
    }
    QString key = method.toUpper();
    if (key == QLatin1String("DEL")) {
        key = QStringLiteral("DELETE");
    } else if (key == QLatin1String("OPT")) {
        key = QStringLiteral("OPTIONS");
    }
    const QVariantHash colors = app->property("mr.methodColors").toHash();
    const auto it = colors.constFind(key);
    return it == colors.constEnd() ? QColor() : it->value<QColor>();
}

namespace {

QString placeholderKey(PlaceholderKind kind) {
    switch (kind) {
    case PlaceholderKind::Global:
        return QStringLiteral("global");
    case PlaceholderKind::Collection:
        return QStringLiteral("collection");
    case PlaceholderKind::Environment:
        return QStringLiteral("environment");
    case PlaceholderKind::Local:
        return QStringLiteral("local");
    case PlaceholderKind::Function:
        return QStringLiteral("function");
    case PlaceholderKind::Unresolved:
        break;
    }
    return QStringLiteral("unresolved");
}

} // namespace

// The light and dark sets copy the "variables" of the modern-light and modern-dark skin.json
// files (src/ui/skins/); change both together.
QHash<QString, QColor> defaultPlaceholderColors(const QPalette& palette) {
    const bool light = palette.color(QPalette::Base).lightnessF() >= 0.5;
    const auto make = [](const char* global, const char* collection, const char* environment,
                         const char* local, const char* function, const char* unresolved) {
        return QHash<QString, QColor>{{"global", QColor(QLatin1String(global))},
                                      {"collection", QColor(QLatin1String(collection))},
                                      {"environment", QColor(QLatin1String(environment))},
                                      {"local", QColor(QLatin1String(local))},
                                      {"function", QColor(QLatin1String(function))},
                                      {"unresolved", QColor(QLatin1String(unresolved))}};
    };
    return light ? make("#6a2fa8", "#0a4f9c", "#17702f", "#8a4b00", "#a3216f", "#b0151d")
                 : make("#c99cff", "#7cb8ff", "#6cd38a", "#e6c15c", "#ff8fd0", "#ff7b7b");
}

QColor placeholderColor(PlaceholderKind kind) {
    const QCoreApplication* app = QCoreApplication::instance();
    if (app != nullptr) {
        const QVariantHash colors = app->property("mr.placeholderColors").toHash();
        const auto it = colors.constFind(placeholderKey(kind));
        if (it != colors.constEnd()) {
            return it->value<QColor>();
        }
    }
    static const QHash<QString, QColor> fallback =
        defaultPlaceholderColors(QPalette(QColor("#ffffff")));
    return fallback.value(placeholderKey(kind));
}

} // namespace mr::ui::detail
