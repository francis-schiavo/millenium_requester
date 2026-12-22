/// @file
/// Internal: turns the effective settings of a request into what `http::send` needs.
#pragma once

#include "mr/core/model.h"
#include "mr/http/client.h"

#include <QString>
#include <string>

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

} // namespace mr::ui::detail
