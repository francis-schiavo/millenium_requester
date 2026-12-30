/// @file
/// Command-line handling of the application: `--version`, `--smoke-test`, `--mcp` and usage.
///
/// On Windows the executable is a GUI program without a console, so output of these options is
/// attached to the parent console on a best-effort basis; scripts should check the exit code
/// (0 ok, 1 failure, 2 usage error), not the text. The output is attached to the parent console
/// only when stdout/stderr are not redirected already. A GUI executable is not waited on by cmd
/// or PowerShell, so from PowerShell run it as
/// `Start-Process -Wait -PassThru -RedirectStandardOutput out.txt exe --smoke-test` (or
/// `& exe ... | Out-String` and read `$LASTEXITCODE`).
#pragma once

#include <QApplication>
#include <QString>
#include <QStringList>

namespace mr::app {

/// What the process was asked to do.
enum class CliAction { Run, PrintVersion, SmokeTest, Usage, Mcp };

/// The parsed command line: the action and, for `Mcp`, the collection directory.
struct CliParse {
    CliAction action = CliAction::Run;
    QString dir;
};

/// Process exit code of a failed `--smoke-test`.
inline constexpr int kExitFailure = 1;
/// Process exit code of unknown options.
inline constexpr int kExitUsage = 2;

/// Maps the arguments after the program name to an action: none is Run, `--version` is
/// PrintVersion, `--smoke-test` is SmokeTest, `--mcp <collection-dir>` is Mcp (with `dir`),
/// anything else is Usage.
CliParse parseCliArgs(const QStringList& args);

/// The action of `parseCliArgs(args)`.
CliAction parseCli(const QStringList& args);

/// The text `--version` prints: `Millenium Requester <PROJECT_VERSION>`.
QString versionText();

/// The text printed for unknown options.
QString usageText();

/// Attaches stdout and stderr to the parent console (Windows only; a no-op elsewhere) so the
/// output of `--version`, `--smoke-test` and usage is visible from a terminal.
void attachConsole();

/// Prints the version to stdout and returns the exit code 0.
int runPrintVersion();

/// Prints the usage to stderr and returns `kExitUsage`.
int runUsage();

/// Builds the main window on a temporary `QSettings` file and temporary `AppPaths` (the user's
/// settings, collections and data are never touched), shows it, waits until it is exposed, checks
/// that a code editor finds the JSON syntax definition (KSyntaxHighlighting's data), prints
/// `smoke-test ok <ms> ms` and returns 0. On failure prints the reason to stderr and returns
/// `kExitFailure`.
int runSmokeTest(QApplication& app);

} // namespace mr::app
