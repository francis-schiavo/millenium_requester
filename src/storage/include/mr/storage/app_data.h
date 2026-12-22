#pragma once

#include <filesystem>
#include <mr/core/environment.h>
#include <string>

namespace mr::storage {

/// Reads `globals.yaml` (`version`, `variables`, `values`). A missing file gives empty globals
/// with no error; a file that cannot be read or parsed gives empty globals and a one-line
/// `error`. A `value` on a secret variable is ignored.
core::Globals loadGlobals(const std::filesystem::path& file, std::string& error);

/// Writes `globals` to `file` (parent directories are created) atomically, only when the file's
/// meaning changes. A file that exists but cannot be parsed is never overwritten: false and
/// `error` is set. Also false with `error` when the write fails.
bool saveGlobals(const std::filesystem::path& file, const core::Globals& globals,
                 std::string& error);

} // namespace mr::storage
