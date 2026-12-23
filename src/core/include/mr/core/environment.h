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
    bool operator==(const LocalState&) const = default;
};

/// App-level variables: stored values and current values, both outside any collection.
struct Globals {
    std::vector<Variable> variables;
    LocalValues current;
    bool operator==(const Globals&) const = default;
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
};

/// Effective values of every scope for the given state; `local` of the result is empty.
ScopeValues scopeValues(const Collection& c, const std::string* activeEnvSlug,
                        const LocalState& local, const Globals& globals);

/// Scope stack from `values`: globals, collection, environment, local (last wins).
VariableScopes toScopes(const ScopeValues& values);

/// Scope a variable edit applies to.
enum class EditScope : std::uint8_t { Environment, Collection, Globals };

/// A change of one current value.
struct VariableEdit {
    EditScope scope;
    std::string name;
    /// The new current value; nullopt unsets the current value.
    std::optional<std::string> value;
    bool operator==(const VariableEdit&) const = default;
};

/// Applies `edit` to `values`: a set gives the scope `value`; an unset falls back to the stored
/// value (absent for a secret or an undeclared name). An Environment edit is ignored when no
/// environment is active.
void applyEdit(ScopeValues& values, const VariableEdit& edit, const Collection& c,
               const std::string* activeEnvSlug, const LocalState& local, const Globals& globals);

/// Builds the scope stack for a send. Precedence, highest first: `scriptLocal`, the active
/// environment (`activeEnvSlug`, may be null or unknown), collection variables, globals. Within a
/// scope the current value wins over the stored one when present (even `""`); a secret without a
/// current value is absent from the scope. Current values for undeclared names are used too
/// (local-only variables). Equals `toScopes(scopeValues(...))` with `scriptLocal` as `local`.
VariableScopes buildScopes(const Collection& c, const std::string* activeEnvSlug,
                           const LocalState& local, const Globals& globals,
                           VariableMap scriptLocal = {});

/// The names in `unresolved` that are declared secret in some scope (active environment,
/// collection, globals) and have no current value there.
std::vector<std::string> missingSecrets(const Collection& c, const std::string* activeEnvSlug,
                                        const LocalState& local, const Globals& globals,
                                        const std::vector<std::string>& unresolved);

/// Where a variable's value comes from.
struct VariableSource {
    std::string value;
    /// `"Environment: <name>"`, `"Collection"` or `"Globals"`, plus `" (local only)"` for a current
    /// value with no declaration.
    std::string scope;
    bool secret;
    bool operator==(const VariableSource&) const = default;
};

/// Describes the scope that provides `name` (same precedence as `buildScopes`, script-local
/// excluded); nullopt when no scope provides a value.
std::optional<VariableSource> describeVariable(std::string_view name, const Collection& c,
                                               const std::string* activeEnvSlug,
                                               const LocalState& local, const Globals& globals);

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
                                         const LocalState& local, const Globals& globals);

} // namespace mr::core
