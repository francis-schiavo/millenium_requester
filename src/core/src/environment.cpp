#include <algorithm>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <ranges>
#include <utility>

namespace mr::core {

namespace {

/// One scope in precedence order (highest first).
struct ScopeView {
    std::string label;
    const std::vector<Variable>* variables;
    const LocalValues* current;
};

const LocalValues& noValues() {
    static const LocalValues empty;
    return empty;
}

std::vector<ScopeView> scopeViews(const Collection& c, const std::string* activeEnvSlug,
                                  const LocalState& local, const Globals& globals) {
    std::vector<ScopeView> views;
    if (activeEnvSlug != nullptr) {
        const auto env = std::ranges::find(c.environments, *activeEnvSlug, &Environment::slug);
        if (env != c.environments.end()) {
            const auto cur = local.environments.find(*activeEnvSlug);
            views.push_back({"Environment: " + env->name, &env->variables,
                             cur != local.environments.end() ? &cur->second : &noValues()});
        }
    }
    views.push_back({"Collection", &c.variables, &local.collection});
    views.push_back({"Globals", &globals.variables, &globals.current});
    return views;
}

/// Value of `v` in `view`: current if present, else stored (none for a secret without current).
std::optional<std::string> valueOf(const Variable& v, const ScopeView& view) {
    if (const auto cur = view.current->find(v.name); cur != view.current->end()) {
        return cur->second;
    }
    if (v.secret) {
        return std::nullopt;
    }
    return v.value;
}

} // namespace

VariableScopes buildScopes(const Collection& c, const std::string* activeEnvSlug,
                           const LocalState& local, const Globals& globals,
                           VariableMap scriptLocal) {
    // VariableScopes: the scope pushed last wins, so push lowest precedence first.
    const auto views = scopeViews(c, activeEnvSlug, local, globals);
    VariableScopes scopes;
    for (const auto& view : std::views::reverse(views)) {
        VariableMap map;
        for (const auto& variable : *view.variables) {
            if (auto value = valueOf(variable, view)) {
                map.emplace(variable.name, std::move(*value));
            }
        }
        scopes.push(std::move(map));
    }
    scopes.push(std::move(scriptLocal));
    return scopes;
}

std::vector<std::string> missingSecrets(const Collection& c, const std::string* activeEnvSlug,
                                        const LocalState& local, const Globals& globals,
                                        const std::vector<std::string>& unresolved) {
    const auto views = scopeViews(c, activeEnvSlug, local, globals);
    std::vector<std::string> missing;
    for (const auto& name : unresolved) {
        const bool secretWithoutValue = std::ranges::any_of(views, [&](const ScopeView& view) {
            return std::ranges::any_of(*view.variables, [&](const Variable& v) {
                return v.secret && v.name == name && !view.current->contains(v.name);
            });
        });
        if (secretWithoutValue && std::ranges::find(missing, name) == missing.end()) {
            missing.push_back(name);
        }
    }
    return missing;
}

std::optional<VariableSource> describeVariable(std::string_view name, const Collection& c,
                                               const std::string* activeEnvSlug,
                                               const LocalState& local, const Globals& globals) {
    for (const auto& view : scopeViews(c, activeEnvSlug, local, globals)) {
        for (const auto& variable : *view.variables) {
            if (variable.name != name) {
                continue;
            }
            if (auto value = valueOf(variable, view)) {
                return VariableSource{
                    .value = std::move(*value), .scope = view.label, .secret = variable.secret};
            }
        }
    }
    return std::nullopt;
}

} // namespace mr::core
