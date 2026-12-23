#pragma once

#include <cstddef>
#include <map>
#include <mr/core/collection.h>
#include <mr/openapi/spec.h>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mr::openapi::detail {

/// A security scheme found in `components/securitySchemes` and the file holding it.
struct SchemeRef {
    const Json* node = nullptr;
    std::string file;
};

/// State shared by the import steps.
struct Context {
    const Spec& spec;
    std::string file;
    std::vector<Problem>& warnings;
    core::Collection& collection;
    std::unordered_map<std::string, std::size_t> variableIndex;
    std::map<std::string, SchemeRef, std::less<>> schemes;
    std::set<std::string> warnedSchemes;
    std::map<std::string, std::string, std::less<>> apiKeyVariables;
};

/// Declares collection variable @p name once. A later secret declaration turns it secret and
/// drops its stored value; otherwise the first value wins.
void declareVariable(Context& ctx, const std::string& name, const std::string& value, bool secret);

/// Variable name usable inside `{{ }}` for a parameter called @p name.
std::string variableName(const std::string& name);

/// Text of a JSON value as typed into a field: strings as is, null empty, arrays joined by
/// commas, anything else compact JSON.
std::string valueText(const Json& value);

/// `<file>#/paths/<path>/<method>` style location.
std::string whereOf(const Context& ctx, const std::string& path, std::string_view method);

/// Indexes `components/securitySchemes` of the main file once.
void indexSecuritySchemes(Context& ctx);

/// Auth for a `security` array (first requirement, first scheme); unsupported schemes warn once.
core::Auth authFromSecurity(Context& ctx, const Json& security, std::string_view where);

/// Applies path, query and header parameters of an operation to @p request (URL query included).
void applyParameters(Context& ctx, const Json& pathItem, const Json& operation,
                     const std::string& path, std::string_view where, core::Request& request);

/// Applies the request body of @p operation to @p request.
void applyBody(Context& ctx, const Json& operation, std::string_view where, core::Request& request);

} // namespace mr::openapi::detail
