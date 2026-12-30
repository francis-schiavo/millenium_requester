/// @file
/// Internal: turns the effective settings of a request into what `http::send` needs.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/cookies.h"
#include "mr/core/functions.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"
#include "mr/ui/request_controller.h"

#include <QString>
#include <cstdint>
#include <string>
#include <vector>

namespace mr::ui::detail {

/// The timeout of a request whose options leave it unset, in milliseconds (30 s). Send, Copy as
/// curl and the Options tab's built-in default all use it.
inline constexpr int kDefaultTimeoutMs = 30000;

/// Makes every relative file path of `request` (file body, multipart file parts) absolute against
/// `collectionDir`. Stored paths use '/' and are relative to the collection folder; the result
/// uses the platform's separators. Absolute paths and empty paths stay as they are, and so does
/// everything when `collectionDir` is empty (scratch tabs).
void absolutizePaths(core::Request& request, const QString& collectionDir);

/// Same for the client certificate and key of `options`.
void absolutizePaths(core::Options& options, const QString& collectionDir);

/// The transport options for `options`; fields left unset get the defaults: follow redirects,
/// 30 s timeout (0 = none), verify TLS, no client certificate, proxy from the environment variables
/// (System).
http::SendOptions toSendOptions(const core::Options& options);

/// What a request with no collection above it (a scratch tab) sends with: its own auth (Inherit
/// counts as no auth) and its own options, no collection directory.
SendContext ownSendContext(const core::Request& request);

/// A request ready to send (or to export), with its settings.
struct PreparedRequest {
    /// The request with variables resolved, the auth applied and file paths absolute.
    core::Request request;
    /// The effective options with variables resolved and file paths absolute.
    core::Options options;
    /// Names of the variables that could not be resolved, each once, in order of appearance. The
    /// `{{name}}` text stays in `request` and `options`.
    std::vector<std::string> unresolved;
    /// The part of `unresolved` that are secrets without a value on this machine.
    std::vector<std::string> missingSecrets;
    /// Function placeholders that failed, each text once, in order of appearance (only with a
    /// `FunctionContext`). The `{{call}}` text stays in `request` and `options`.
    std::vector<core::FunctionError> functionErrors;
    /// Name of the first enabled header whose resolved name or value contains CR, LF or NUL (a
    /// header-injection attempt, for example through a variable); empty when there is none.
    std::string badHeader;
    /// True when the bad header's typed name or value (or, for a header the auth makes, the auth)
    /// uses a `{{variable}}`: the line break then most likely comes from a variable's value.
    bool badHeaderUsesVariables = false;
};

/// @p name for a message: CR, LF and NUL are shown as `⏎`, so the message stays on one line.
QString shownHeaderName(const std::string& name);

/// Why Send must not go ahead, or empty when it may: the missing-secret message
/// (`Secret variable "token" has no value on this machine; set its current value in Environment
/// › Manage Environments`, or the plural wording for several; when every missing secret is in
/// `folderSecrets`: `... set its current value in the folder's Properties › Variables`) when
/// `prepared.missingSecrets` is
/// not empty, else `Unresolved variable: a, b`, else `Function {{<text>}}: <reason>` for the first
/// of `prepared.functionErrors` (`<text>` per `core::shownFunctionText`), followed by
/// ` (and <k> more)` when there are more, else `Header "<name>" contains a line break; not
/// sent` when `prepared.badHeader` is not empty (`<name>` per `shownHeaderName`), followed by
/// ` (check the variables it uses)` when `prepared.badHeaderUsesVariables`.
QString refusalMessage(const PreparedRequest& prepared,
                       const std::vector<std::string>& folderSecrets = {});

/// What Send and Copy as curl both do first, in this order: resolve the request, resolve the
/// effective auth and the text options (proxy URL, certificate paths) with `scopes`, apply the
/// auth (an explicit header of the same name wins), make file paths absolute against
/// `collectionDir`. An OAuth 2.0 auth is left alone here (its fields neither resolve nor count as
/// unresolved): the send pipeline's `oauth2Step` handles it. Names in `secretNames` that stay
/// unresolved are reported in `missingSecrets`. Function placeholders are evaluated with
/// `functions` (failures in `functionErrors`); with `nullptr` (Copy as curl) they stay as typed
/// and are reported nowhere.
PreparedRequest prepareRequest(const core::Request& request, const core::VariableScopes& scopes,
                               const core::Auth& effectiveAuth,
                               const core::Options& effectiveOptions, const QString& collectionDir,
                               const std::vector<std::string>& secretNames = {},
                               const core::FunctionContext* functions = nullptr);

/// The tree display names `ParentDir` sees for the request at `requestPath` in `collection`: the
/// folder holding it first, up to the collection name (last). A folder of the path that is gone
/// (an orphaned tab) shows as its slug.
std::vector<std::string> folderNamesOf(const core::Collection& collection,
                                       const core::ItemPath& requestPath);

/// The transport options of an OAuth 2.0 token request made for an item whose effective options
/// are `effective`: their text options resolved with `scopes` and their paths made absolute
/// against `collectionDir`, as `prepareRequest` does (functions with `functions`; a failing one
/// stays as typed), then `toSendOptions`.
http::SendOptions tokenRequestOptions(const core::Options& effective,
                                      const core::VariableScopes& scopes,
                                      const QString& collectionDir,
                                      const core::FunctionContext* functions = nullptr);

/// Adds the jar's `Cookie` header for the request's URL (`cookies` that match it at `now`, seconds
/// since the epoch), as Copy as curl needs it to mirror Send. The header is added even when the
/// request has its own Cookie header: libcurl then sends both, and so does the command.
/// Redirect targets are not known, so their cookies are not included.
void addJarCookies(core::Request& request, const std::vector<core::Cookie>& cookies,
                   std::int64_t now);

} // namespace mr::ui::detail
