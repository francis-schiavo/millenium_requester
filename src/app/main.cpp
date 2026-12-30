/// @file
/// Application entry point.
#include "cli.h"
#include "mr/mcp/run_mcp.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/appearance.h"
#include "mr/ui/main_window.h"
#include "mr/ui/skin.h"

#include <QApplication>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QObject>
#include <QSessionManager>
#include <QSettings>
#include <QStringList>
#include <utility>
#include <vector>

namespace {

/// The arguments after the program name, read before any Qt application object exists.
QStringList rawArguments(int argc, char** argv) {
    QStringList args;
    for (int i = 1; i < argc; ++i) {
        args << QString::fromLocal8Bit(argv[i]);
    }
    return args;
}

} // namespace

/// Handles `--version`, `--smoke-test`, `--mcp` and usage, otherwise applies the saved skin and
/// font and starts the Qt event loop with the main window.
int main(int argc, char* argv[]) {
    const mr::app::CliParse parsed = mr::app::parseCliArgs(rawArguments(argc, argv));
    const mr::app::CliAction action = parsed.action;
    // The version and usage need no GUI: a core application is enough (and no display).
    if (action == mr::app::CliAction::PrintVersion) {
        return mr::app::runPrintVersion();
    }
    if (action == mr::app::CliAction::Usage) {
        return mr::app::runUsage();
    }
    QCoreApplication::setOrganizationName("MilleniumRequester");
    QCoreApplication::setApplicationName("Millenium Requester");
    if (action == mr::app::CliAction::Mcp) {
        // No GUI and no display: stdin/stdout carry MCP for an AI agent.
        const QCoreApplication core(argc, argv);
        return mr::mcp::runMcp(parsed.dir);
    }
    QApplication app(argc, argv);
    QApplication::setWindowIcon(mr::ui::appIcon());
    if (action == mr::app::CliAction::SmokeTest) {
        return mr::app::runSmokeTest(app);
    }
    const mr::ui::AppPaths paths = mr::ui::AppPaths::standard();
    QStringList warnings;
    std::vector<mr::ui::Skin> skins = mr::ui::loadSkins(mr::ui::userSkinsDir(paths), &warnings);
    QSettings settings;
    mr::ui::applyAppearance(app, settings, skins);
    mr::ui::MainWindow window(paths, &settings);
    // Logout and shutdown: save everything, as Qt may not close the window first.
    QObject::connect(&app, &QGuiApplication::commitDataRequest, &window,
                     &mr::ui::MainWindow::commitData, Qt::DirectConnection);
    window.setSkins(std::move(skins), warnings);
    window.show();
    return QApplication::exec();
}
