#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mr/core/variables.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mr::core {

struct Collection;

/// A folder's path from the root, as child slugs (the same type as `FolderPath` in collection.h).
using FolderPath = std::vector<std::string>;

/// The key of the folder at `path` in `LocalState::folders`: its slugs joined with `/`
/// (`v1/categories`); empty for the root.
std::string folderKey(const FolderPath& path);

/// A named variable with its stored (git-tracked) value.
struct Variable {
    std::string name;
    /// Stored value; always empty when `secret`.
    std::string value;
    /// Secret variables have no stored value; their value lives only in the local file.
    bool secret = false;
    bool operator==(const Variable&) const = default;
};

/// A set of variables selectable per collection.
struct Environment {
    std::string slug;
    std::string name;
    std::vector<Variable> variables;
    bool operator==(const Environment&) const = default;
};

/// Current values by variable name; a present entry (even `""`) is set.
using LocalValues = std::map<std::string, std::string, std::less<>>;

/// Local (untracked) current values of one collection.
struct LocalState {
    /// Current values of the collection variables.
    LocalValues collection;
    /// Current values per environment, keyed by environment slug.
    std::map<std::string, LocalValues, std::less<>> environments;
    /// Current values per folder (`folder.local.yaml`), keyed by `folderKey`.
    std::map<std::string, LocalValues, std::less<>> folders;
    bool operator==(const LocalState&) const = default;
};

/// App-level variables: stored values and current values, both outside any collection.
struct Globals {
    std::vector<Variable> variables;
    LocalValues current;
    bool operator==(const Globals&) const = default;
};

/// The effective values of one folder above a request.
struct FolderScope {
    /// The folder's path from the root.
    FolderPath path;
    /// Its display name.
    std::string name;
    /// Effective values (same rule as the other scopes).
    VariableMap values;
    /// Names the folder declares, in declaration order, each once.
    std::vector<std::string> declared;
    /// Names with a current value the folder does not declare (local-only), sorted.
    std::vector<std::string> localOnly;
    bool operator==(const FolderScope&) const = default;
};

/// Effective values per scope: the current value if present (even `""`), else the stored one; a
/// secret without a current value is absent. A current value for a name the scope does not declare
/// is kept (local-only).
struct ScopeValues {
    VariableMap globals;
    VariableMap collection;
    /// Empty (nullopt) when no environment is active.
    std::optional<VariableMap> environment;
    /// Script-local variables (`vars`).
    VariableMap local;
    /// The folders above the request, outermost first; empty for a request at the root.
    std::vector<FolderScope> folders;
};

/// Effective values of every scope for the given state; `local` of the result is empty.
/// `folder` is the folder holding the request (`{}`: the root or no collection); every folder on
/// the way to it gives a scope.
ScopeValues scopeValues(const Collection& c, const std::string* activeEnvSlug,
                        const LocalState& local, const Globals& globals,
                        const FolderPath& folder = {});

/// Scope stack from `values`: globals, collection, environment, folders (outer to inner), local
/// (last wins).
VariableScopes toScopes(const ScopeValues& values);

/// Scope a variable edit applies to.
enum class EditScope : std::uint8_t { Environment, Collection, Globals, Folder };

/// A change of one current value.
struct VariableEdit {
    EditScope scope;
    std::string name;
    /// The new current value; nullopt unsets the current value.
    std::optional<std::string> value;
    /// The folder a `Folder` edit applies to (unused for the other scopes).
    FolderPath folder;
    bool operator==(const VariableEdit&) const = default;
};

/// Applies `edit` to `values`: a set gives the scope `value`; an unset falls back to the stored
/// value (absent for a secret or an undeclared name). An Environment edit is ignored when no
/// environment is active, a Folder edit when `values` has no scope for its folder.
void applyEdit(ScopeValues& values, const VariableEdit& edit, const Collection& c,
               const std::string* activeEnvSlug, const LocalState& local, const Globals& globals,
               const FolderPath& folder = {});

/// Builds the scope stack for a send. Precedence, highest first: `scriptLocal`, the folders
/// above the request (`folder`, nearest first), the active
/// environment (`activeEnvSlug`, may be null or unknown), collection variables, globals. Within a
/// scope the current value wins over the stored one when present (even `""`); a secret without a
/// current value is absent from the scope. Current values for undeclared names are used too
/// (local-only variables). Equals `toScopes(scopeValues(...))` with `scriptLocal` as `local`.
VariableScopes buildScopes(const Collection& c, const std::string* activeEnvSlug,
                           const LocalState& local, const Globals& globals,
                           VariableMap scriptLocal = {}, const FolderPath& folder = {});

/// The names in `unresolved` that are declared secret in some scope (folders above `folder`,
/// active environment, collection, globals) and have no current value there.
std::vector<std::string> missingSecrets(const Collection& c, const std::string* activeEnvSlug,
                                        const LocalState& local, const Globals& globals,
                                        const std::vector<std::string>& unresolved,
                                        const FolderPath& folder = {});

/// Where a variable's value comes from.
struct VariableSource {
    std::string value;
    /// `"Folder: <name>"`, `"Environment: <name>"`, `"Collection"` or `"Globals"`, plus `" (local
    /// only)"` for a current value with no declaration.
    std::string scope;
    bool secret;
    bool operator==(const VariableSource&) const = default;
};

/// Describes the scope that provides `name` (same precedence as `buildScopes`, script-local
/// excluded); nullopt when no scope provides a value.
std::optional<VariableSource> describeVariable(std::string_view name, const Collection& c,
                                               const std::string* activeEnvSlug,
                                               const LocalState& local, const Globals& globals,
                                               const FolderPath& folder = {});

/// A variable name in scope with the scope that provides it.
struct NamedVariable {
    std::string name;
    VariableSource source;
    bool operator==(const NamedVariable&) const = default;
};

/// Every variable name in scope once, with the winning scope (same precedence and wording as
/// `describeVariable`), sorted by name. The value of a secret is never returned: `value` is always
/// empty when `secret` is set (the UI shows the flag only). A declared secret without a value
/// anywhere is also listed with empty scope.
std::vector<NamedVariable> listVariables(const Collection& c, const std::string* activeEnvSlug,
                                         const LocalState& local, const Globals& globals,
                                         const FolderPath& folder = {});

} // namespace mr::core
