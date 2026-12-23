/// @file
/// Application entry point.
#include "mr/ui/app_paths.h"
#include "mr/ui/appearance.h"
#include "mr/ui/main_window.h"
#include "mr/ui/skin.h"

#include <QApplication>
#include <QSettings>
#include <QStringList>
#include <utility>
#include <vector>

/// Applies the saved skin and font and starts the Qt event loop with the main window.
int main(int argc, char* argv[]) {
    QCoreApplication::setOrganizationName("MilleniumRequester");
    QCoreApplication::setApplicationName("Millenium Requester");
    QApplication app(argc, argv);
    const mr::ui::AppPaths paths = mr::ui::AppPaths::standard();
    QStringList warnings;
    std::vector<mr::ui::Skin> skins = mr::ui::loadSkins(mr::ui::userSkinsDir(paths), &warnings);
    QSettings settings;
    mr::ui::applyAppearance(app, settings, skins);
    mr::ui::MainWindow window(paths, &settings);
    window.setSkins(std::move(skins), warnings);
    window.show();
    return QApplication::exec();
}
