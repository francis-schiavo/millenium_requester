#pragma once

#include <filesystem>
#include <mr/core/oauth2.h>
#include <mr/storage/store.h>
#include <string>
#include <string_view>
#include <vector>

namespace mr::storage {

/// The OAuth 2.0 token store at the collection root. Local only: kept out of git by the
/// `*.local.yaml` line of the collection's `.gitignore`; never read by `loadCollection` and never
/// reserving a name (`namesInUse` does not treat it as a request or environment).
inline constexpr std::string_view kTokensFile = "tokens.local.yaml";

/// Result of reading the token store.
struct TokensLoad {
    /// The entries in file order; empty when `error` is set.
    std::vector<core::OAuth2Token> tokens;
    /// Set when the file exists but cannot be read or parsed (a malformed `expiresAt` included):
    /// `"tokens.local.yaml: <reason>"`.
    std::string error;
};

/// Reads `<dir>/tokens.local.yaml`. A missing file gives no tokens and no error. Never writes.
TokensLoad loadTokens(const std::filesystem::path& dir);

/// Saves `token` in `<dir>/tokens.local.yaml`: re-reads the file, replaces the entry with the same
/// owner and environment (or appends one) and keeps every other entry as read. Writes atomically
/// and only when the file's meaning changes. Before it creates the file it makes sure git will not
/// see it, as `saveLocal` does (a missing `.gitignore` is created with `*.local.yaml`; an existing
/// one that does not cover the file sets `warning`). A file that cannot be read or parsed is never
/// touched: the result fails with the `loadTokens` error and lists the file in `skipped`.
SaveResult saveToken(const std::filesystem::path& dir, const core::OAuth2Token& token);

/// Removes the entry for `owner` and `environment` from `<dir>/tokens.local.yaml`, keeping the
/// others, with the same re-read, write and refusal rules as `saveToken`. Removing the last entry
/// writes `tokens: []`; the file is never deleted, and a missing file stays missing.
SaveResult removeToken(const std::filesystem::path& dir, std::string_view owner,
                       std::string_view environment);

} // namespace mr::storage
