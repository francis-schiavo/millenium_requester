/// @file
/// Where the app keeps its own files (outside any collection).
#pragma once

#include <filesystem>

namespace mr::ui {

/// The app-level directories: globals and settings-like files go to `configDir`, history and
/// cookie jars to `dataDir`. Nothing creates them here; whoever writes a file creates its parent.
/// Tests pass temporary directories.
struct AppPaths {
    /// Platform config directory (`QStandardPaths::AppConfigLocation`).
    std::filesystem::path configDir;
    /// Platform data directory (`QStandardPaths::AppDataLocation`).
    std::filesystem::path dataDir;

    /// The platform's directories for this application.
    static AppPaths standard();
};

} // namespace mr::ui
