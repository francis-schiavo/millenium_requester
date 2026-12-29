#include <QApplication>
#include <QFont>
#include <QIcon>
#include <QSettings>
#include <QSize>
#include <QString>
#include <algorithm>
#include <cstddef>
#include <mr/core/json_format.h>
#include <mr/ui/appearance.h>
#include <mr/ui/skin.h>
#include <vector>

namespace mr::ui {

QIcon appIcon() {
    QIcon icon;
    for (const int n : {16, 24, 32, 48, 64, 128, 256}) {
        icon.addFile(QStringLiteral(":/icons/millenium-requester-%1.png").arg(n), QSize(n, n));
    }
    return icon;
}

namespace {

constexpr const char* kLimitProperty = "mr.highlightLimitBytes";
constexpr int kMinFontSize = 6;
constexpr int kMaxFontSize = 24;
constexpr int kMinLimitMb = 1;
constexpr int kMaxLimitMb = 8; // the display cap, `kMaxDisplayBytes`
constexpr int kDefaultLimitMb = 2;
constexpr std::size_t kBytesPerMb = std::size_t{1024} * 1024;

} // namespace

QString applyAppearance(QApplication& app, QSettings& settings, const std::vector<Skin>& skins) {
    const QString wanted = settings.value(kSkinKey, "win2000").toString();
    const Skin* skin = findSkin(skins, wanted);
    if (skin == nullptr) {
        skin = findSkin(skins, "win2000");
    }
    if (skin == nullptr && !skins.empty()) {
        skin = &skins.front();
    }
    QString used;
    if (skin != nullptr) {
        applySkin(app, *skin);
        used = skin->id;
    }
    // The user's font wins over the skin's.
    const QString family = settings.value(kFontFamilyKey, "").toString();
    const int size = std::clamp(settings.value(kFontSizeKey, 0).toInt(), 0, kMaxFontSize);
    if (!family.isEmpty() || size > 0) {
        QFont font = app.font();
        if (!family.isEmpty()) {
            font.setFamilies({family});
            font.setFamily(family);
        }
        if (size > 0) {
            font.setPointSize(std::max(size, kMinFontSize));
        }
        app.setFont(font);
    }
    applyHighlightLimit(app, settings);
    return used;
}

std::size_t highlightLimitBytes(const QSettings& settings) {
    const int mb = std::clamp(settings.value(kHighlightLimitKey, kDefaultLimitMb).toInt(),
                              kMinLimitMb, kMaxLimitMb);
    return static_cast<std::size_t>(mb) * kBytesPerMb;
}

void applyHighlightLimit(QApplication& app, const QSettings& settings) {
    app.setProperty(kLimitProperty, static_cast<qulonglong>(highlightLimitBytes(settings)));
}

std::size_t currentHighlightLimit() {
    if (qApp != nullptr) {
        const QVariant value = qApp->property(kLimitProperty);
        if (value.isValid()) {
            return static_cast<std::size_t>(value.toULongLong());
        }
    }
    return core::kMaxPrettyPrintBytes;
}

} // namespace mr::ui
