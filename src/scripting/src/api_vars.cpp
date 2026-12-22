#include "api_internal.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <quickjs.h>
#include <string>

namespace mr::scripting::detail {
namespace {

enum Fn : std::uint8_t { VarGet, VarSet, VarUnset, HasEnv };

/// Scope indexes shared with the glue: 0 env, 1 collection, 2 globals, 3 vars.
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

JSValue hostFn(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv, int magic) {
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
    core::VariableMap* map = mapOf(st, scope);
    if (map == nullptr) {
        return JS_UNDEFINED; // no environment: get is undefined (the glue throws for set/unset)
    }
    if (magic == VarGet) {
        const auto it = map->find(name);
        return it == map->end() ? JS_UNDEFINED : newString(ctx, it->second);
    }
    const core::EditScope editScope = scope == 0   ? core::EditScope::Environment
                                      : scope == 1 ? core::EditScope::Collection
                                                   : core::EditScope::Globals;
    if (magic == VarSet) {
        (*map)[name] = value;
        if (scope != 3) {
            st.edits.push_back({editScope, name, value});
        }
        return JS_UNDEFINED;
    }
    // Unset: the stored value (if any) shows again.
    map->erase(name);
    if (const auto* stored = storedMapOf(st, scope)) {
        if (const auto it = stored->find(name); it != stored->end()) {
            (*map)[name] = it->second;
        }
    }
    if (scope != 3) {
        st.edits.push_back({editScope, name, std::nullopt});
    }
    return JS_UNDEFINED;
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
)JS";

} // namespace mr::scripting::detail
