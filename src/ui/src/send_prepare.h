/// @file
/// Internal: turns the effective settings of a request into what `http::send` needs.
#pragma once

#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"
#include "mr/ui/request_controller.h"

#include <QString>
#include <string>
#include <vector>

namespace mr::ui::detail {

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
};

/// What Send and Copy as curl both do first, in this order: resolve the request, resolve the
/// effective auth and the text options (proxy URL, certificate paths) with `scopes`, apply the
/// auth (an explicit header of the same name wins), make file paths absolute against
/// `collectionDir`.
PreparedRequest prepareRequest(const core::Request& request, const core::VariableScopes& scopes,
                               const core::Auth& effectiveAuth,
                               const core::Options& effectiveOptions, const QString& collectionDir);

} // namespace mr::ui::detail
