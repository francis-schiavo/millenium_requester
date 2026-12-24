#include "method_colors.h"

#include <QCoreApplication>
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

} // namespace mr::ui::detail
