/// @file
/// Zip archives: the collection zip of Export.
#pragma once

#include <filesystem>
#include <mr/core/collection.h>
#include <string>

namespace mr::storage {

/// Writes `zipFile`: every directory and regular file under `sourceDir` (symlinks and other
/// kinds are skipped), in name order, as `topFolder/<relative path>` with `/` separators and
/// UTF-8 names (directories end in `/`; a non-ASCII name also gets an Info-ZIP Unicode Path
/// field, which Info-ZIP `unzip` needs), deflated. The zip is built in memory and written with
/// `writeFileAtomically`, so an existing file is replaced whole or kept. False with `error` =
/// `Could not read <sourceDir>: <reason>` (the folder could not be listed), `Could not read
/// <relative path>`, `Could not start the zip`, `Could not add <relative path> to the zip`,
/// `Could not finish the zip`, or the write error.
bool writeZip(const std::filesystem::path& sourceDir, const std::filesystem::path& zipFile,
              const std::string& topFolder, std::string& error);

/// The top folder and file-name stem of a collection zip: `folder.back()` when `folder` is not
/// empty, else `core::slugify(c.name)`, else `collection`.
std::string zipSlug(const core::Collection& c, const core::ItemPath& folder);

/// Writes the collection zip of `c` (or of its folder `folder`, when not empty) to `zipFile`:
/// what `writeNewCollection` writes for a copy of the model, with every typed credential emptied
/// (`redactCollectionCredentials`), under the top folder `zipSlug(c, folder)`. A folder becomes a
/// collection named after the folder that keeps the collection's auth, defaults, variables,
/// environments and scripts and holds only that folder. The files are written into
/// `<system temp>/mr-zip-<random>/`, which is removed afterwards in every case; `c` and its
/// folder on disk are not touched. False with `error` when the folder does not exist (`The
/// folder no longer exists`) or a step fails (its message). Touches no session: safe off the UI
/// thread.
bool exportCollectionZip(const core::Collection& c, const core::ItemPath& folder,
                         const std::filesystem::path& zipFile, std::string& error);

} // namespace mr::storage
