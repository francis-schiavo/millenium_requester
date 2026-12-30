#include "mr/core/variables.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::core {

namespace {

/// What a scope view is.
enum class ViewKind : std::uint8_t { Folder, Environment, Collection, Globals };

/// One scope in precedence order (highest first).
struct ScopeView {
    std::string label;
    const std::vector<Variable>* variables;
    const LocalValues* current;
    ViewKind kind = ViewKind::Collection;
    /// The folder's path (Folder views only).
    ItemPath path;
};

const LocalValues& noValues() {
    static const LocalValues empty;
    return empty;
}

const LocalValues& folderValues(const LocalState& local, const ItemPath& path) {
    const auto it = local.folders.find(folderKey(path));
    return it != local.folders.end() ? it->second : noValues();
}

std::vector<ScopeView> scopeViews(const Collection& c, const std::string* activeEnvSlug,
                                  const LocalState& local, const Globals& globals,
                                  const ItemPath& folder) {
    std::vector<ScopeView> views;
    // The folders on the way to `folder`, innermost first (it wins).
    std::vector<ScopeView> folders;
    const Folder* at = &c.root;
    ItemPath path;
    for (const std::string& slug : folder) {
        const auto child = std::ranges::find(at->folders, slug, &Folder::slug);
        if (child == at->folders.end()) {
            break;
        }
        at = &*child;
        path.push_back(slug);
        folders.push_back({"Folder: " + at->name, &at->variables, &folderValues(local, path),
                           ViewKind::Folder, path});
    }
    views.insert(views.end(), folders.rbegin(), folders.rend());
    if (activeEnvSlug != nullptr) {
        const auto env = std::ranges::find(c.environments, *activeEnvSlug, &Environment::slug);
        if (env != c.environments.end()) {
            const auto cur = local.environments.find(*activeEnvSlug);
            views.push_back({"Environment: " + env->name,
                             &env->variables,
                             cur != local.environments.end() ? &cur->second : &noValues(),
                             ViewKind::Environment,
                             {}});
        }
    }
    views.push_back({"Collection", &c.variables, &local.collection, ViewKind::Collection, {}});
    views.push_back({"Globals", &globals.variables, &globals.current, ViewKind::Globals, {}});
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

/// One resolvable name of a scope.
struct ScopeEntry {
    std::string name;
    std::string value;
    bool secret;
    /// A current value for a name the scope does not declare.
    bool localOnly;
};

/// The single place that decides what a scope provides: declared variables first (first
/// declaration of a name wins), then current values nobody declares (local-only).
std::vector<ScopeEntry> entriesOf(const ScopeView& view) {
    std::vector<ScopeEntry> entries;
    std::set<std::string, std::less<>> declared;
    for (const auto& variable : *view.variables) {
        if (!declared.insert(variable.name).second) {
            continue;
        }
        if (auto value = valueOf(variable, view)) {
            entries.push_back({variable.name, std::move(*value), variable.secret, false});
        }
    }
    for (const auto& [name, value] : *view.current) {
        if (!declared.contains(name)) {
            entries.push_back({name, value, false, true});
        }
    }
    return entries;
}

VariableMap mapOf(const ScopeView& view) {
    VariableMap map;
    for (auto& entry : entriesOf(view)) {
        map.emplace(entry.name, std::move(entry.value));
    }
    return map;
}

FolderScope folderScopeOf(const ScopeView& view) {
    FolderScope scope;
    scope.path = view.path;
    scope.name = view.label.substr(std::string_view("Folder: ").size());
    for (auto& entry : entriesOf(view)) {
        if (entry.localOnly) {
            scope.localOnly.push_back(entry.name);
        }
        scope.values.emplace(entry.name, std::move(entry.value));
    }
    for (const Variable& v : *view.variables) {
        if (std::ranges::find(scope.declared, v.name) == scope.declared.end()) {
            scope.declared.push_back(v.name);
        }
    }
    return scope;
}

} // namespace

std::string folderKey(const ItemPath& path) {
    std::string key;
    for (const std::string& slug : path) {
        if (!key.empty()) {
            key += '/';
        }
        key += slug;
    }
    return key;
}

ScopeValues scopeValues(const Collection& c, const std::string* activeEnvSlug,
                        const LocalState& local, const Globals& globals, const ItemPath& folder) {
    ScopeValues values;
    for (const auto& view : scopeViews(c, activeEnvSlug, local, globals, folder)) {
        switch (view.kind) {
        case ViewKind::Collection:
            values.collection = mapOf(view);
            break;
        case ViewKind::Globals:
            values.globals = mapOf(view);
            break;
        case ViewKind::Environment:
            values.environment = mapOf(view);
            break;
        case ViewKind::Folder:
            // Views are innermost first; `folders` is outermost first.
            values.folders.insert(values.folders.begin(), folderScopeOf(view));
            break;
        }
    }
    return values;
}

VariableScopes toScopes(const ScopeValues& values) {
    // VariableScopes: the scope pushed last wins, so push lowest precedence first.
    VariableScopes scopes;
    scopes.push(values.globals);
    scopes.push(values.collection);
    if (values.environment) {
        scopes.push(*values.environment);
    }
    for (const FolderScope& folder : values.folders) {
        scopes.push(folder.values);
    }
    scopes.push(values.local);
    return scopes;
}

VariableScopes buildScopes(const Collection& c, const std::string* activeEnvSlug,
                           const LocalState& local, const Globals& globals, VariableMap scriptLocal,
                           const ItemPath& folder) {
    auto values = scopeValues(c, activeEnvSlug, local, globals, folder);
    values.local = std::move(scriptLocal);
    return toScopes(values);
}

void applyEdit(ScopeValues& values, const VariableEdit& edit, const Collection& c,
               const std::string* activeEnvSlug, const LocalState& /*local*/,
               const Globals& globals, const ItemPath& /*folder*/) {
    VariableMap* map = nullptr;
    const std::vector<Variable>* declared = nullptr;
    switch (edit.scope) {
    case EditScope::Environment: {
        if (!values.environment || activeEnvSlug == nullptr) {
            return;
        }
        map = &*values.environment;
        const auto env = std::ranges::find(c.environments, *activeEnvSlug, &Environment::slug);
        declared = env != c.environments.end() ? &env->variables : nullptr;
        break;
    }
    case EditScope::Collection:
        map = &values.collection;
        declared = &c.variables;
        break;
    case EditScope::Globals:
        map = &values.globals;
        declared = &globals.variables;
        break;
    case EditScope::Folder: {
        const auto scope = std::ranges::find(values.folders, edit.folder, &FolderScope::path);
        if (scope == values.folders.end()) {
            return;
        }
        map = &scope->values;
        const Folder* f = findFolder(c, edit.folder);
        declared = f != nullptr ? &f->variables : nullptr;
        break;
    }
    }
    if (edit.value) {
        (*map)[edit.name] = *edit.value;
        return;
    }
    map->erase(edit.name);
    if (declared != nullptr) {
        const auto v = std::ranges::find(*declared, edit.name, &Variable::name);
        if (v != declared->end() && !v->secret) {
            (*map)[edit.name] = v->value;
        }
    }
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): names then a path; the tests pin the order
std::vector<std::string> missingSecrets(const Collection& c, const std::string* activeEnvSlug,
                                        const LocalState& local, const Globals& globals,
                                        const std::vector<std::string>& unresolved,
                                        const ItemPath& folder) {
    // NOLINTEND(bugprone-easily-swappable-parameters)
    const auto views = scopeViews(c, activeEnvSlug, local, globals, folder);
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
                                               const LocalState& local, const Globals& globals,
                                               const ItemPath& folder) {
    for (const auto& view : scopeViews(c, activeEnvSlug, local, globals, folder)) {
        for (auto& entry : entriesOf(view)) {
            if (entry.name == name) {
                return VariableSource{.value = std::move(entry.value),
                                      .scope =
                                          view.label + (entry.localOnly ? " (local only)" : ""),
                                      .secret = entry.secret};
            }
        }
    }
    return std::nullopt;
}

std::vector<NamedVariable> listVariables(const Collection& c, const std::string* activeEnvSlug,
                                         const LocalState& local, const Globals& globals,
                                         const ItemPath& folder) {
    std::map<std::string, NamedVariable, std::less<>> found;
    std::set<std::string, std::less<>> secretNames;
    for (const auto& view : scopeViews(c, activeEnvSlug, local, globals, folder)) {
        for (auto& entry : entriesOf(view)) {
            const std::string scope = view.label + (entry.localOnly ? " (local only)" : "");
            // A secret's value never leaves this function.
            found.try_emplace(
                entry.name,
                NamedVariable{.name = entry.name,
                              .source = VariableSource{
                                  .value = entry.secret ? std::string() : std::move(entry.value),
                                  .scope = scope,
                                  .secret = entry.secret}});
        }
        for (const auto& variable : *view.variables) {
            if (variable.secret) {
                secretNames.insert(variable.name);
            }
        }
    }
    // Declared secrets with no value anywhere (the `isMissingSecret` convention).
    for (const auto& name : secretNames) {
        found.try_emplace(name, NamedVariable{.name = name,
                                              .source = VariableSource{
                                                  .value = "", .scope = "", .secret = true}});
    }
    std::vector<NamedVariable> list;
    list.reserve(found.size());
    for (auto& entry : found) {
        list.push_back(std::move(entry.second));
    }
    return list;
}

} // namespace mr::core
