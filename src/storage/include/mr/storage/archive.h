/// @file
/// Zip archives: the collection zip of Export.
#pragma once

#include <filesystem>
#include <string>

namespace mr::storage {

/// Writes `zipFile`: every directory and regular file under `sourceDir` (symlinks and other
/// kinds are skipped), in name order, as `topFolder/<relative path>` with `/` separators and
/// UTF-8 names (directories end in `/`), deflated. The zip is built in memory and written with
/// `writeFileAtomically`, so an existing file is replaced whole or kept. False with `error` =
/// `Could not read <relative path>`, `Could not add <relative path> to the zip`, or the write
/// error.
bool writeZip(const std::filesystem::path& sourceDir, const std::filesystem::path& zipFile,
              const std::string& topFolder, std::string& error);

} // namespace mr::storage
