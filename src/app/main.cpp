/// @file
/// Application entry point.
#include <QApplication>
#include <QMainWindow>

/// Starts the Qt event loop with an empty main window.
int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QMainWindow window;
    window.setWindowTitle("Millenium Requester");
    window.show();
    return QApplication::exec();
}
