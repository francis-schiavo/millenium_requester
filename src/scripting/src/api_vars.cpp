#include "api_internal.h"
#include "host_guard.h"
#include "mr/core/environment.h"
#include "mr/core/variables.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <quickjs.h>
#include <ranges>
#include <string>
#include <utility>

namespace mr::scripting::detail {
namespace {

enum Fn : std::uint8_t { VarGet, VarSet, VarUnset, HasEnv };

/// Scope indexes shared with the glue: 0 env, 1 collection, 2 globals, 3 vars, 4 folder
/// (`folderFn`).
core::VariableMap* mapOf(ApiState& st, int scope) {
    switch (scope) {
    case 0:
        return st.scopes.environment ? &*st.scopes.environment : nullptr;
    case 1:
        return &st.scopes.collection;
    case 2:
        return &st.scopes.globals;
    default:
        return &st.scopes.local;
    }
}

const core::VariableMap* storedMapOf(const ApiState& st, int scope) {
    // Not reachable from `runPreRequest` or `runTests`: both refuse an input without a stored
    // snapshot before a script runs. It guards any other code that fills an `ApiState` (tests,
    // future entry points) and leaves `stored` null.
    if (st.stored == nullptr) {
        return nullptr;
    }
    switch (scope) {
    case 0:
        return st.stored->environment ? &*st.stored->environment : nullptr;
    case 1:
        return &st.stored->collection;
    case 2:
        return &st.stored->globals;
    default:
        return nullptr; // script-local `vars` has no stored values
    }
}

/// Host bytes of an optional entry: none when @p value is null.
std::int64_t bytesOf(const std::string& name, const std::string* value) {
    return value != nullptr ? entryBytes(name.size(), value->size()) : 0;
}

/// Store index of `folder` in the glue.
constexpr int kFolderStore = 4;

/// Sets (or, with a null @p value, unsets) @p name in @p map, its edit when @p scope is tracked
/// (`folder` names the folder of a `folder` store edit), and charges the host bytes first.
/// @p shown is what the map holds afterwards.
JSValue change(JSContext* ctx, ApiState& st, int scope, core::VariableMap& map,
               const std::string& name, const std::optional<std::string>& value,
               const std::string* shown, const core::FolderPath& folder = {}) {
    const auto it = map.find(name);
    std::int64_t delta =
        bytesOf(name, shown) - bytesOf(name, it != map.end() ? &it->second : nullptr);
    const bool tracked = scope != 3;
    const core::EditScope editScope = scope == 0              ? core::EditScope::Environment
                                      : scope == 1            ? core::EditScope::Collection
                                      : scope == kFolderStore ? core::EditScope::Folder
                                                              : core::EditScope::Globals;
    const std::string folderText = core::folderKey(folder);
    EditKey key{editScope, folderText, name};
    const auto edit = tracked ? st.edits.find(key) : st.edits.end();
    if (tracked) {
        const std::size_t newBytes = value ? value->size() : 0;
        if (edit != st.edits.end()) {
            const std::optional<std::string>& old = edit->second.value;
            const std::size_t oldBytes = old.has_value() ? old->size() : 0;
            delta += static_cast<std::int64_t>(newBytes) - static_cast<std::int64_t>(oldBytes);
        } else {
            // The key and the edit hold the name (and a folder edit its folder twice).
            delta += entryBytes(2 * (name.size() + folderText.size()), newBytes);
        }
    }
    if (!chargeHost(ctx, st, delta)) {
        return throwOutOfMemory(ctx);
    }
    if (shown != nullptr) {
        map.insert_or_assign(name, *shown);
    } else if (it != map.end()) {
        map.erase(it);
    }
    if (tracked) {
        const std::uint64_t order = st.nextEditOrder++;
        if (edit != st.edits.end()) {
            edit->second = EditSlot{.order = order, .value = value, .folder = folder};
        } else {
            st.edits.emplace(std::move(key),
                             EditSlot{.order = order, .value = value, .folder = folder});
        }
    }
    return JS_UNDEFINED;
}

/// The folder `folder.set` / `folder.unset` of @p name write to: the nearest folder declaring it,
/// else the nearest holding a value it does not declare (local-only), else (for a set) the
/// request's own folder; nullptr when there is none.
core::FolderScope* folderTarget(ApiState& st, const std::string& name, bool forSet) {
    auto& folders = st.scopes.folders;
    for (core::FolderScope& f : std::views::reverse(folders)) {
        if (std::ranges::find(f.declared, name) != f.declared.end()) {
            return &f;
        }
    }
    for (core::FolderScope& f : std::views::reverse(folders)) {
        if (f.values.contains(name)) {
            return &f;
        }
    }
    return forSet && !folders.empty() ? &folders.back() : nullptr;
}

/// `folder.get/set/unset`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): name then value, as in the glue
JSValue folderFn(JSContext* ctx, ApiState& st, int magic, const std::string& name,
                 const std::string& value) {
    auto& folders = st.scopes.folders;
    if (magic == VarGet) {
        for (const core::FolderScope& f : std::views::reverse(folders)) {
            if (const auto it = f.values.find(name); it != f.values.end()) {
                return newString(ctx, it->second);
            }
        }
        return JS_UNDEFINED;
    }
    if (folders.empty()) {
        return JS_ThrowPlainError(ctx, "no folder holds this request");
    }
    core::FolderScope* target = folderTarget(st, name, magic == VarSet);
    if (target == nullptr) {
        return JS_UNDEFINED; // unset of a name no folder holds
    }
    if (magic == VarSet) {
        return change(ctx, st, kFolderStore, target->values, name, value, &value, target->path);
    }
    const std::string* fallback = nullptr;
    if (st.stored != nullptr) {
        const auto& storedFolders = st.stored->folders;
        const auto f = std::ranges::find(storedFolders, target->path, &core::FolderScope::path);
        if (f != storedFolders.end() && std::ranges::find(f->declared, name) != f->declared.end()) {
            if (const auto it = f->values.find(name); it != f->values.end()) {
                fallback = &it->second;
            }
        }
    }
    return change(ctx, st, kFolderStore, target->values, name, std::nullopt, fallback,
                  target->path);
}

JSValue hostFnImpl(JSContext* ctx, int argc, JSValueConst* argv, int magic) {
    ApiState& st = apiState();
    if (magic == HasEnv) {
        return JS_NewBool(ctx, st.hasEnvironment);
    }
    int32_t scope = 0;
    std::string name;
    std::string value;
    if (argc < 2 || JS_ToInt32(ctx, &scope, argv[0]) < 0 || !argString(ctx, argv[1], name) ||
        (argc > 2 && !argString(ctx, argv[2], value))) {
        return JS_EXCEPTION;
    }
    if (magic != VarGet && !core::isValidVariableName(name)) {
        // Checked before any change; the glue has already refused env without an environment.
        return JS_ThrowPlainError(ctx, "Variable name \"%s\" is not snake_case", name.c_str());
    }
    if (scope == kFolderStore) {
        return folderFn(ctx, st, magic, name, value);
    }
    core::VariableMap* map = mapOf(st, scope);
    if (map == nullptr) {
        return JS_UNDEFINED; // no environment: get is undefined (the glue throws for set/unset)
    }
    if (magic == VarGet) {
        const auto it = map->find(name);
        return it == map->end() ? JS_UNDEFINED : newString(ctx, it->second);
    }
    if (magic == VarSet) {
        return change(ctx, st, scope, *map, name, value, &value);
    }
    // Unset: the stored value (if any) shows again.
    const std::string* fallback = nullptr;
    if (const auto* stored = storedMapOf(st, scope)) {
        if (const auto it = stored->find(name); it != stored->end()) {
            fallback = &it->second;
        }
    }
    return change(ctx, st, scope, *map, name, std::nullopt, fallback);
}

JSValue hostFn(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv, int magic) {
    return guardHost(ctx, [&] { return hostFnImpl(ctx, argc, argv, magic); });
}

} // namespace

void addVarsHost(JSContext* ctx, JSValueConst host) {
    const std::array<const char*, 4> names = {"varGet", "varSet", "varUnset", "hasEnv"};
    for (int i = 0; i < 4; ++i) {
        JS_SetPropertyStr(ctx, host, names.at(static_cast<std::size_t>(i)),
                          JS_NewCFunctionMagic(ctx, hostFn, names.at(static_cast<std::size_t>(i)),
                                               3, JS_CFUNC_generic_magic, i));
    }
}

const char* const kVarsGlue = R"JS(
const makeVars = (scope, needsEnv) => Object.freeze({
  get(name) { return h.varGet(scope, String(name)); },
  set(name, value) {
    if (needsEnv && !h.hasEnv()) throw new Error('no environment is active');
    h.varSet(scope, String(name), String(value));
  },
  unset(name) {
    if (needsEnv && !h.hasEnv()) throw new Error('no environment is active');
    h.varUnset(scope, String(name));
  },
});
globalThis.env = makeVars(0, true);
globalThis.collection = makeVars(1, false);
globalThis.globals = makeVars(2, false);
globalThis.vars = makeVars(3, false);
globalThis.folder = makeVars(4, false);
)JS";

} // namespace mr::scripting::detail
