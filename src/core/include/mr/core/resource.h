/// @file
/// New Resource: the five REST requests of one resource path, wired by a script.
#pragma once

#include <cstddef>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mr::core {

/// What New Resource suggests for a typed path.
struct ResourceGuess {
    /// The last segment that is not a `{{placeholder}}`, as typed (`blog-posts`); empty when none.
    std::string folderName;
    /// `<base>:last_id` (`blog_posts:last_id`), where the base is the folder name lowercased with
    /// `-` and `.` turned into `_` and other characters dropped; empty when that is not a valid
    /// variable name.
    std::string variable;
    /// The first segment before the last one that matches `^v[0-9]+$` (`v1`), when there is one.
    std::optional<std::string> version;
    bool operator==(const ResourceGuess&) const = default;
};

/// The choices of the New Resource dialog.
struct ResourceOptions {
    /// The path as typed, e.g. `{{base_url}}/api/v1/categories`.
    std::string path;
    /// Name of the resource folder.
    std::string folderName;
    /// Variable the create request saves the new id into.
    std::string variable;
    /// Member of the create response that holds the id.
    std::string idField = "id";
    /// Put the requests in a version folder and read its name through `{{ParentDir(1)}}`; ignored
    /// when the path has no version segment.
    bool useVersionFolder = true;
};

/// What New Resource adds.
struct GeneratedResource {
    /// The resource folder with its five requests (list, create, show, update, delete).
    Folder resource;
    /// The folders above `resource`, outermost first: the path's segments between the host and
    /// the resource that are not empty and not `{{placeholders}}` (`/api/v1/users`: `api`, `v1`).
    std::vector<std::string> parents;
    /// The index in `parents` of the version folder, when it is used: the URLs then read its name
    /// through `{{ParentDir(n)}}`, n being the number of folders from `resource` up to it.
    std::optional<std::size_t> versionIndex;
    /// The variable to declare (empty stored value): on the version folder when there is one (the
    /// create script then uses `folder.set`), else on the collection (`collection.set`).
    Variable variable;
};

/// The suggestions for `path`; a trailing `/` is ignored.
ResourceGuess guessResource(std::string_view path);

/// The one-line reason `options` cannot be used, or "" when they can: an empty path, a query or
/// fragment, no resource name, an empty folder name, an invalid variable or an empty id field.
std::string resourceRefusal(const ResourceOptions& options);

/// The folder and variable for `options`, which `resourceRefusal` must accept. Every request
/// gets a tests script that checks for a 2xx status; create also saves the id field of its JSON
/// response into the variable with `collection.set`. No script runs here.
GeneratedResource makeResource(const ResourceOptions& options);

} // namespace mr::core
