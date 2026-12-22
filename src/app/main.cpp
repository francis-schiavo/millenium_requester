/// @file
/// Application entry point.
#include "mr/ui/main_window.h"
#include "mr/ui/skin.h"

#include <QApplication>
#include <QSettings>

/// Applies the Win2000 skin and starts the Qt event loop with the main window.
int main(int argc, char* argv[]) {
    QCoreApplication::setOrganizationName("MilleniumRequester");
    QCoreApplication::setApplicationName("Millenium Requester");
    QApplication app(argc, argv);
    mr::ui::applyWin2000Skin(app);
    QSettings settings;
    mr::ui::MainWindow window(&settings);
    window.show();
    return QApplication::exec();
}
