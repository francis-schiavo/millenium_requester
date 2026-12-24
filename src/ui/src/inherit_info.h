/// @file
/// Internal: what a request, folder or collection inherits from the items above it, and from
/// where, for the Auth and Options tabs and the Properties dialog.
#pragma once

#include "mr/core/collection.h"

#include <QString>
#include <string>

namespace mr::ui {

/// Where each group of options comes from: the name of the folder or collection that sets it,
/// or empty when nothing above sets it (the built-in default applies).
struct OptionSources {
    QString followRedirects;
    QString timeout;
    QString verifyTls;
    /// Source of the client certificate group (certificate, key and passphrase).
    QString clientCert;
    /// Source of the proxy group (mode and URL).
    QString proxy;
};

/// The auth and options an item inherits, with their sources.
struct InheritedSettings {
    /// Auth that applies when the item itself inherits (never Inherit).
    core::Auth auth = core::noAuth();
    /// Name of the folder or collection that provides `auth`; empty when there is no collection.
    QString authSource;
    /// `core::ownerKey` of the folder or collection that provides `auth` (its OAuth 2.0 token
    /// is kept under it).
    std::string authOwner;
    /// That item for messages: `collection` or `folder "<name>"`.
    std::string authOwnerLabel = "collection";
    /// `core::ownerKey` of the item itself (the request or folder whose settings these are).
    std::string itemOwner;
    /// Options set by the folders above and the collection, field by field.
    core::Options options;
    /// The sources of `options`.
    OptionSources optionSources;
};

/// The settings the item (request or folder) at `itemPath` inherits from the folders strictly
/// above it and the collection, read from `c` as it is now. A folder missing along the path ends
/// the chain, as in `core::effectiveAuth`. The item's own settings are not looked at.
InheritedSettings inheritedAbove(const core::Collection& c, const core::ItemPath& itemPath);

} // namespace mr::ui
