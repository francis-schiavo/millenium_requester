#include "cli.h"

#include "mr/ui/app_paths.h"
#include "mr/ui/appearance.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/skin.h"

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QIcon>
#include <QSettings>
#include <QTemporaryDir>
#include <QWindow>
#include <cstdio>
#include <filesystem>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef MR_APP_VERSION
#error "MR_APP_VERSION must be defined by the build (PROJECT_VERSION)"
#endif

namespace mr::app {

CliParse parseCliArgs(const QStringList& args) {
    if (args.isEmpty()) {
        return {.action = CliAction::Run, .dir = {}};
    }
    if (args.size() == 1 && args.first() == "--version") {
        return {.action = CliAction::PrintVersion, .dir = {}};
    }
    if (args.size() == 1 && args.first() == "--smoke-test") {
        return {.action = CliAction::SmokeTest, .dir = {}};
    }
    if (args.size() == 2 && args.first() == "--mcp" && !args.at(1).isEmpty()) {
        return {.action = CliAction::Mcp, .dir = args.at(1)};
    }
    return {.action = CliAction::Usage, .dir = {}};
}

CliAction parseCli(const QStringList& args) { return parseCliArgs(args).action; }

QString versionText() { return QStringLiteral("Millenium Requester " MR_APP_VERSION); }

QString usageText() {
    return QStringLiteral(
        "Usage: millenium_requester [--version | --smoke-test | --mcp <collection-dir>]\n"
        "  --version                print the version and exit\n"
        "  --smoke-test             start the window with temporary settings and exit\n"
        "  --mcp <collection-dir>   serve the collection to an AI agent over stdio (MCP)\n");
}

void attachConsole() {
#ifdef _WIN32
    // A redirected or captured stream keeps its handle; only a missing one goes to the console.
    const auto missing = [](DWORD id) {
        const HANDLE handle = GetStdHandle(id);
        return handle == nullptr || handle == INVALID_HANDLE_VALUE ||
               GetFileType(handle) == FILE_TYPE_UNKNOWN;
    };
    const bool noOut = missing(STD_OUTPUT_HANDLE);
    const bool noErr = missing(STD_ERROR_HANDLE);
    if ((noOut || noErr) && AttachConsole(ATTACH_PARENT_PROCESS) != 0) {
        std::FILE* stream = nullptr;
        if (noOut) {
            (void)freopen_s(&stream, "CONOUT$", "w", stdout);
        }
        if (noErr) {
            (void)freopen_s(&stream, "CONOUT$", "w", stderr);
        }
    }
#endif
}

namespace {

void print(std::FILE* stream, const QString& text) {
    const QByteArray bytes = text.toLocal8Bit();
    std::fwrite(bytes.constData(), 1, static_cast<std::size_t>(bytes.size()), stream);
    std::fflush(stream);
}

} // namespace

int runPrintVersion() {
    attachConsole();
    print(stdout, versionText() + '\n');
    return 0;
}

int runUsage() {
    attachConsole();
    print(stderr, usageText());
    return kExitUsage;
}

int runSmokeTest(QApplication& app) {
    attachConsole();
    QElapsedTimer clock;
    clock.start();
    QTemporaryDir temp;
    if (!temp.isValid()) {
        print(stderr, "smoke-test failed: cannot create a temporary directory\n");
        return kExitFailure;
    }
    const std::filesystem::path root = temp.path().toStdString();
    ui::AppPaths paths{.configDir = root / "config", .dataDir = root / "data"};
    std::filesystem::create_directories(paths.configDir);
    std::filesystem::create_directories(paths.dataDir);
    QSettings settings(temp.filePath("settings.ini"), QSettings::IniFormat);
    QStringList warnings;
    std::vector<ui::Skin> skins = ui::loadSkins(ui::userSkinsDir(paths), &warnings);
    ui::applyAppearance(app, settings, skins);
    QApplication::setWindowIcon(ui::appIcon());
    if (QApplication::windowIcon().availableSizes().isEmpty()) {
        print(stderr, "smoke-test failed: the app icon is missing\n");
        return kExitFailure;
    }
    ui::MainWindow window(paths, &settings);
    window.setSkins(std::move(skins), warnings);
    window.show();
    constexpr qint64 kExposeTimeoutMs = 10000;
    while (window.windowHandle() == nullptr || !window.windowHandle()->isExposed()) {
        if (clock.elapsed() > kExposeTimeoutMs) {
            break;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    if (window.windowHandle() == nullptr || !window.windowHandle()->isExposed()) {
        print(stderr, "smoke-test failed: the main window was not exposed\n");
        return kExitFailure;
    }
    // The syntax definitions and themes are compiled into KSyntaxHighlighting as resources; a
    // package that lost them would show every body and script without colours.
    ui::CodeEditor editor;
    editor.setLanguage("JSON");
    editor.setContent(QStringLiteral("{\"ok\": true}"));
    if (!editor.isHighlighting()) {
        print(stderr, "smoke-test failed: the JSON syntax definition is missing\n");
        return kExitFailure;
    }
    QCoreApplication::processEvents();
    const qint64 elapsedMs = clock.elapsed();
    print(stdout, QStringLiteral("smoke-test ok %1 ms\n").arg(elapsedMs));
    return 0;
}

} // namespace mr::app
