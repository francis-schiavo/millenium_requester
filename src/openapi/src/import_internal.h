#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <mr/core/collection.h>
#include <mr/openapi/spec.h>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mr::openapi::detail {

/// Longest parameter example or default (in bytes) used as text.
inline constexpr std::size_t kMaxParamTextBytes = 4096;
/// Largest example body text (in bytes) used for one request.
inline constexpr std::size_t kMaxBodyTextBytes = 1024 * 1024;
/// Total bytes of example text one import may produce.
inline constexpr std::uintmax_t kMaxImportTextBytes = 128ULL * 1024 * 1024;

/// A security scheme found in `components/securitySchemes` and the file holding it.
struct SchemeRef {
    const Json* node = nullptr;
    std::string file;
};

/// How an example body is turned into text (each has its own size once rendered).
enum class ExampleRendering : std::uint8_t {
    /// JSON text (`application/json`, `+json`).
    JsonText,
    /// The string as is, other values as JSON (raw bodies).
    RawText,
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
    /// Variable suffix (`""`, `"_2"`, ...) of each OAuth2 scheme, by scheme name.
    std::map<std::string, std::string, std::less<>> oauthVariables;
    /// Every scope any security requirement of the spec lists, by scheme name: deduplicated, in
    /// first-seen order.
    std::map<std::string, std::vector<std::string>, std::less<>> oauthScopes;
    /// The first server URL (its variables expanded); relative OAuth2 URLs resolve against it.
    std::string firstServer;
    /// Variable names given to parameters, by sanitized parameter name.
    std::map<std::string, std::string, std::less<>> paramVariables;
    std::set<std::string> paramVariableNames;
    /// Bodies already built, by the media-type node they come from (shared `$ref`s build once).
    std::unordered_map<const Json*, core::Body> bodies;
    /// Location of the operation being mapped (for warnings raised deep inside).
    std::string where;
    /// Example nodes (as `exampleSourceOf` gives them) already refused as larger than 1 MB, with
    /// the rendering refused: met again for that rendering, they are skipped without being
    /// built, charged or warned about.
    std::set<std::pair<const Json*, ExampleRendering>> refusedExamples;
    std::uintmax_t producedBytes = 0;
    bool budgetCut = false;
};

/// One operation being mapped; `file` is the file its path item lives in (refs resolve there).
struct Operation {
    const Json* pathItem = nullptr;
    const Json* node = nullptr;
    std::string file;
    std::string path;
    std::string method;
    std::string where;
    std::string name;
};

/// ASCII lower-case copy of @p s.
inline std::string lowerAscii(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

/// The string member @p key of @p node, or empty.
inline std::string stringMember(const Json& node, const char* key) {
    if (!node.is_object()) {
        return {};
    }
    const auto it = node.find(key);
    return it != node.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// True when @p text has a CR, LF or NUL (never allowed in a header or URL).
inline bool hasControlChar(std::string_view text) {
    return text.find_first_of(std::string_view("\r\n\0", 3)) != std::string_view::npos;
}

/// @p s without leading and trailing spaces and tabs.
inline std::string trimBlanks(const std::string& s) {
    const auto b = s.find_first_not_of(" \t");
    if (b == std::string::npos) {
        return {};
    }
    return s.substr(b, s.find_last_not_of(" \t") - b + 1);
}

/// Warning text for an example of @p name that contains `{{` and is therefore not used.
inline std::string bracesNotUsed(const std::string& name) {
    return R"(Example of ")" + name + R"(" contains "{{"; not used)";
}

/// Warning text for a name from the spec that contains `{{` and is therefore skipped.
inline std::string bracesSkipped(const std::string& name) {
    return R"(Name ")" + name + R"(" contains "{{"; skipped)";
}

/// True when @p name is an RFC 9110 token (a valid header name).
bool isHeaderToken(std::string_view name);

/// Counts @p bytes against the import-wide example budget; false (with one warning) once spent.
bool chargeBytes(Context& ctx, std::size_t bytes);

/// @p text if it fits the import-wide budget, else empty.
std::string takeExample(Context& ctx, std::string text);

/// Declares collection variable @p variable once. A later secret declaration turns it secret and
/// drops its stored value; otherwise the first value wins. The value counts against the budget.
void declareVariable(Context& ctx, core::Variable variable);

/// snake_case form of @p name, a valid variable name: camelCase steps split into words
/// (`petId` -> `pet_id`, `HTTPCode` -> `http_code`), every character outside `[a-z0-9]` after
/// lowercasing becomes `_`, repeated `_` collapse, leading and trailing `_` are dropped, a leading
/// digit gets `v_` and an empty result becomes `v`.
std::string toSnakeCase(std::string_view name);

/// Variable name for a parameter called @p name: trimmed, then `toSnakeCase`; never one of the
/// names owned by `base_url` or the auth variables (`param_<name>`), and a name another parameter
/// already took gets `_2`, `_3`... (`petId` and `pet_id` give `pet_id` and `pet_id_2`). The same
/// parameter name always gives the same variable.
std::string paramVariable(Context& ctx, const std::string& name);

/// Text of a JSON value as typed into a field: strings as is, null empty, arrays joined by
/// commas, anything else compact JSON.
std::string valueText(const Json& value);

/// `<file>#/paths/<path>/<method>` style location.
std::string whereOf(const Context& ctx, const std::string& path, std::string_view method);

/// @p reference resolved against the absolute URL @p base (RFC 3986 section 5.2, dot segments
/// removed); a reference with a scheme is returned as is.
std::string resolveReference(std::string_view base, std::string_view reference);

/// Records in `ctx.oauthScopes` the scopes every requirement of @p security lists, per scheme.
void collectScopes(Context& ctx, const Json& security);

/// Indexes `components/securitySchemes` of the main file once.
void indexSecuritySchemes(Context& ctx);

/// True when scheme @p name is `type: oauth2` with an `authorizationCode` or `clientCredentials`
/// flow (one import maps).
bool isMappableOAuth2(const Context& ctx, const std::string& name);

/// Auth for the scheme called @p name (as one requirement naming only it would give).
core::Auth authFromScheme(Context& ctx, const std::string& name, std::string_view where);

/// Auth for a `security` array (first requirement, first scheme); unsupported schemes warn once.
core::Auth authFromSecurity(Context& ctx, const Json& security, std::string_view where);

/// Applies path, query and header parameters of an operation to @p request (URL query included).
void applyParameters(Context& ctx, const Operation& op, core::Request& request);

/// Applies the request body of @p op to @p request.
void applyBody(Context& ctx, const Operation& op, core::Request& request);

} // namespace mr::openapi::detail
