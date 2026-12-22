#pragma once

#include <filesystem>
#include <mr/core/cookies.h>
#include <mr/core/environment.h>
#include <string>
#include <string_view>
#include <vector>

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

/// The file name stem of a cookie jar: the FNV-1a 64-bit hash, as 16 lower-case hex digits, of
/// `collectionDir` (the canonical collection folder; empty for scratch tabs), a line feed and
/// `environmentSlug` (`-` when there is no active environment). The jar is
/// `<dataDir>/cookies/<key>.json`.
std::string cookieJarKey(std::string_view collectionDir, std::string_view environmentSlug);

/// Reads a cookie jar file (`{"version": 1, "collection": ..., "environment": ..., "cookies":
/// [...]}`). A missing file gives no cookies and no error; a file that cannot be read or parsed
/// gives no cookies and a one-line `error`. Cookies that already expired are left out.
std::vector<core::Cookie> loadCookieJar(const std::filesystem::path& file, std::string& error);

/// Writes the cookies of a jar to `file` (parent directories are created) atomically, only when
/// the file's meaning changes. Session cookies (`expires == 0`) and expired ones are not written;
/// a jar with nothing to write does not create a file but empties an existing one. `collection`
/// and `environment` are informational labels stored with the jar. A file that exists but cannot
/// be parsed is never overwritten: false and `error` is set. Also false with `error` when the
/// write fails.
bool saveCookieJar(const std::filesystem::path& file, std::string_view collection,
                   std::string_view environment, const std::vector<core::Cookie>& cookies,
                   std::string& error);

} // namespace mr::storage
