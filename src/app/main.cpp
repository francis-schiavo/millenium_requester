/// @file
/// Application entry point.
#include "mr/ui/main_window.h"
#include "mr/ui/skin.h"

#include <QApplication>
#include <QSettings>
#include <vector>

/// Applies the Windows 2000 skin and starts the Qt event loop with the main window.
int main(int argc, char* argv[]) {
    QCoreApplication::setOrganizationName("MilleniumRequester");
    QCoreApplication::setApplicationName("Millenium Requester");
    QApplication app(argc, argv);
    const std::vector<mr::ui::Skin> skins = mr::ui::builtInSkins();
    const mr::ui::Skin* skin = mr::ui::findSkin(skins, "win2000");
    mr::ui::applySkin(app, skin != nullptr ? *skin : skins.front());
    QSettings settings;
    mr::ui::MainWindow window(&settings);
    window.show();
    return QApplication::exec();
}
