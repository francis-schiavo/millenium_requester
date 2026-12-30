#pragma once

#include <cstddef>
#include <filesystem>
#include <mr/core/cookies.h>
#include <mr/core/environment.h>
#include <mr/core/history.h>
#include <string>
#include <string_view>
#include <vector>

namespace mr::storage {

/// Reads `globals.yaml` (`version`, `variables`, `values`). A missing file gives empty globals
/// with no error; a file that cannot be read or parsed gives empty globals and a one-line
/// `error`. A `value` on a secret variable is ignored. A variable or current-value name that is
/// not snake_case (`core::isValidVariableName`) refuses the whole file: empty globals and
/// `error` = "Variable names must be snake_case (lowercase letters, digits and _, starting with
/// a letter; one namespace before a colon is allowed): <name> (<file name>), ...".
core::Globals loadGlobals(const std::filesystem::path& file, std::string& error);

/// Writes `globals` to `file` (parent directories are created) atomically, only when the file's
/// meaning changes. A file that exists but cannot be parsed, or holds a name that is not
/// snake_case, is never overwritten: false and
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

/// The limits of the history file.
struct HistoryLimits {
    /// Entries kept (the newest).
    std::size_t maxEntries = 500;
    /// Bytes of a response body kept per entry.
    std::size_t maxBodyBytes = 1'000'000;
    /// Bytes of the whole file; the newest entries that fit are kept (at least the newest one).
    std::size_t maxFileBytes = 50'000'000;
};

/// The history file under the app's data directory: `<dataDir>/history/history.jsonl`.
std::filesystem::path historyFile(const std::filesystem::path& dataDir);

/// Cuts `entry.response->body` to at most `maxBodyBytes` (backing up to a UTF-8 character
/// boundary) and sets `bodyTruncated` when it was longer.
void limitHistoryBody(core::HistoryEntry& entry, const HistoryLimits& limits);

/// Removes what must not be kept in history from `entry`: typed credentials (the auth password,
/// token, API key value, OAuth 2.0 client secret and client key passphrase, and the value of an
/// `Authorization`, `Proxy-Authorization` or `Cookie` request header) become empty unless they
/// consist only of `{{placeholders}}` (a header may also start with a scheme word:
/// `Bearer {{token}}`); and the response's `Set-Cookie` / `Set-Cookie2` headers are dropped.
/// Response bodies are not touched.
void redactHistoryEntry(core::HistoryEntry& entry);

/// Appends `entry` (redacted by `redactHistoryEntry`, its body cut as `limitHistoryBody` does) as
/// one JSON line to the history file under `dataDir` (directories are created). When the file then
/// holds more than `maxEntries` lines or `maxFileBytes` bytes, it is rewritten atomically with the
/// newest lines that fit in 90% of the exceeded limit (headroom, so a full history is not rewritten
/// on every send); lines that cannot be parsed are kept like any other (only age trims them).
/// `trimmed`, when given, tells whether the file was rewritten. False with `error` when the file
/// cannot be written. Two app instances share the file best-effort: a trim can lose the other's
/// concurrent append.
bool appendHistory(const std::filesystem::path& dataDir, const core::HistoryEntry& entry,
                   const HistoryLimits& limits, std::string& error, bool* trimmed = nullptr);

/// Reads the history, oldest first. A missing file gives no entries and no error. Lines that
/// cannot be read are skipped; `error` then says how many ("2 unreadable history lines were
/// skipped"). A file that cannot be opened gives no entries and an error.
std::vector<core::HistoryEntry> loadHistory(const std::filesystem::path& dataDir,
                                            std::string& error);

/// Empties the history file (atomically). A missing file stays missing. False with `error` when
/// it cannot be written.
bool clearHistory(const std::filesystem::path& dataDir, std::string& error);

} // namespace mr::storage
