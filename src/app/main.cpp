/// @file
/// Application entry point.
#include "mr/ui/main_window.h"
#include "mr/ui/skin.h"

#include <QApplication>

/// Applies the Win2000 skin and starts the Qt event loop with the main window.
int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    mr::ui::applyWin2000Skin(app);
    mr::ui::MainWindow window;
    window.show();
    return QApplication::exec();
}
