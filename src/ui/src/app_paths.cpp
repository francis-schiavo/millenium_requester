#include "mr/ui/app_paths.h"

#include <QStandardPaths>
#include <QString>

namespace mr::ui {

namespace {

std::filesystem::path toPath(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

} // namespace

AppPaths AppPaths::standard() {
    return {.configDir =
                toPath(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)),
            .dataDir = toPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))};
}

} // namespace mr::ui
