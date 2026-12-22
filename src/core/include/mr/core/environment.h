#pragma once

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

/// Builds the scope stack for a send. Precedence, highest first: `scriptLocal`, the active
/// environment (`activeEnvSlug`, may be null or unknown), collection variables, globals. Within a
/// scope the current value wins over the stored one when present (even `""`); a secret without a
/// current value is absent from the scope.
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
    /// `"Environment: <name>"`, `"Collection"` or `"Globals"`.
    std::string scope;
    bool secret;
};

/// Describes the scope that provides `name` (same precedence as `buildScopes`, script-local
/// excluded); nullopt when no scope provides a value.
std::optional<VariableSource> describeVariable(std::string_view name, const Collection& c,
                                               const std::string* activeEnvSlug,
                                               const LocalState& local, const Globals& globals);

} // namespace mr::core
