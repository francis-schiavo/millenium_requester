#pragma once

// Helpers shared by the YAML readers and writers of `format.cpp` and `format_fields.cpp`.
// Not part of the public API.

#include <mr/core/collection.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <yaml-cpp/yaml.h>

namespace mr::storage::detail {

/// Thrown by the field readers; carries the user-facing message.
struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Appends `<indent spaces><key>: <text>` as a plain, double-quoted or block scalar.
void emitKey(std::string& out, int indent, const char* key, const std::string& text);

/// Appends `<indent spaces><key>: <text>` where `key` is arbitrary text (quoted when needed).
void emitKeyText(std::string& out, int indent, const std::string& key, const std::string& text);

/// Appends the `order:` list; nothing when `order` is empty.
void emitOrder(std::string& out, const std::vector<std::string>& order);

/// The text "<where>: <what> (line N)" of a format error; `where` names the parent key path.
std::string problem(const std::string& where, const char* what, const YAML::Node& at);

/// Reads `key` as text; absent or null yields `fallback`. `parent` prefixes the key in errors.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `fallback` then `parent`, both text
std::string readText(const YAML::Node& map, const char* key, std::string fallback,
                     const std::string& parent = "");

/// The node for `key` if present and non-null, checked to be a map or a sequence; else undefined.
YAML::Node readContainer(const YAML::Node& map, const char* key, YAML::NodeType::value type);

/// Reads the `order` list.
std::vector<std::string> readOrder(const YAML::Node& map);

/// Reads `key` as true/false; nullopt when absent or null.
std::optional<bool> readBool(const YAML::Node& map, const char* key, const std::string& parent);

/// `path` with backslashes turned into `/`: file paths are always written that way.
std::string yamlPath(const std::string& path);

/// The YAML name of `grant`: `client_credentials` or `authorization_code`.
const char* grantName(core::OAuth2Grant grant);

/// The grant named `name` (`client_credentials` or `authorization_code`), else nullopt.
std::optional<core::OAuth2Grant> grantFromName(std::string_view name);

/// Appends the `auth:` map unless `auth.kind` equals `defaultKind` (the default of its level).
void emitAuth(std::string& out, const core::Auth& auth, core::AuthKind defaultKind);

/// Reads `auth` from `map`; an absent key gives an Auth of kind `defaultKind`, and so does a
/// map without `kind`.
core::Auth readAuth(const YAML::Node& map, core::AuthKind defaultKind);

/// Appends `<key>:` with the options that are set; nothing when none is.
void emitOptions(std::string& out, const char* key, const core::Options& options);

/// Reads the options map `key` of `map`; absent gives all-unset options.
core::Options readOptions(const YAML::Node& map, const char* key);

/// Appends the `fields:` list of a form or multipart body (indented for the `body` map).
void emitFormFields(std::string& out, const std::vector<core::FormField>& fields);

/// Reads the `fields` list of a body map.
std::vector<core::FormField> readFormFields(const YAML::Node& body);

/// Appends the `variables:` list (nothing when empty); a secret's value is never written.
void emitVariables(std::string& out, const std::vector<core::Variable>& variables);

/// Reads the `variables` list. A non-empty `value` on a secret is dropped and its name appended
/// to `ignoredSecrets` (when not null).
std::vector<core::Variable> readVariables(const YAML::Node& map,
                                          std::vector<std::string>* ignoredSecrets);

/// Appends `<key>:` and the sorted `name: value` entries of `values`; nothing when empty.
void emitValues(std::string& out, const char* key, const core::LocalValues& values);

/// Reads the map `key` of `map` into name -> current value.
core::LocalValues readValues(const YAML::Node& map, const char* key);

} // namespace mr::storage::detail
