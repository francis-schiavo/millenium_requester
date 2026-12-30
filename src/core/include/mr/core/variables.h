#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <mr/core/functions.h>
#include <mr/core/model.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mr::core {

/// The rule text shown wherever a variable name is refused.
inline constexpr std::string_view kVariableNameRule =
    "Use snake_case: lowercase letters, digits and _, starting with a letter, with at most one "
    "namespace before a colon (categories:last_id)";

/// True when `name` matches `^[a-z][a-z0-9_]*(:[a-z][a-z0-9_]*)?$`: snake_case, optionally with
/// one namespace before a colon (`categories:last_id`).
bool isValidVariableName(std::string_view name);

/// Variable name to value mapping.
using VariableMap = std::map<std::string, std::string, std::less<>>;

/// Stack of variable scopes; scopes pushed later win on lookup.
class VariableScopes {
  public:
    /// Pushes a scope on top of the existing ones.
    void push(VariableMap scope);

    /// Returns the value of `name` from the topmost scope defining it.
    [[nodiscard]] std::optional<std::string> lookup(std::string_view name) const;

  private:
    std::vector<VariableMap> scopes_;
};

/// Result of variable resolution.
struct Resolved {
    /// The text with every resolved placeholder replaced.
    std::string text;
    /// Variable names that no scope defines, without duplicates.
    std::vector<std::string> unresolved;
    /// Function placeholders that failed (left as typed), without duplicate texts; only filled
    /// when a `FunctionContext` was given.
    std::vector<FunctionError> functionErrors;
};

/// One `{{name}}` occurrence: byte offsets `[begin, end)` including the braces, and the trimmed
/// name.
struct Placeholder {
    std::size_t begin;
    std::size_t end;
    std::string name;
};

/// Finds the `{{ name }}` placeholders of `text` in order, with the exact parsing rules of
/// `resolveVariables` (which is built on it): `{{}}` has name `""`, spaces and tabs around the name
/// are trimmed, `{{{x}}}` is `x` with the outer brace outside the span, an unterminated `{{` is
/// not a placeholder.
std::vector<Placeholder> findPlaceholders(std::string_view text);

/// Replaces `{{ name }}` placeholders in a single pass. Unresolved
/// placeholders stay verbatim and are listed (without duplicates) in
/// `unresolved`; an unterminated `{{` is literal text.
/// Function placeholders (`isFunctionName`) are left as typed and listed nowhere.
Resolved resolveVariables(std::string_view input, const VariableScopes& scopes);

/// As above; with a `functions` context, function placeholders are replaced by their value or,
/// when they fail, left as typed and listed in `functionErrors`. With `nullptr` they are left as
/// typed and listed nowhere (Copy as curl).
Resolved resolveVariables(std::string_view input, const VariableScopes& scopes,
                          const FunctionContext* functions);

/// Resolves the `{{variables}}` in the text fields that `auth`'s kind uses (for OAuth2, every text
/// field of `oauth2`), appending unresolved names to `unresolved` without duplicates. Fields of
/// other kinds are left as typed. For OAuth2 the caller decides which unresolved names stop the
/// current step (matching a stored token needs fewer fields than fetching one). Function
/// placeholders are evaluated with `functions` (failures appended to `functionErrors` when given)
/// or, without a context, left as typed.
Auth resolveAuth(const Auth& auth, const VariableScopes& scopes,
                 std::vector<std::string>& unresolved, const FunctionContext* functions = nullptr,
                 std::vector<FunctionError>* functionErrors = nullptr);

/// Resolves url, header names/values and body text of `request`, appending
/// unresolved variable names to `unresolved` without duplicates. Function placeholders are
/// evaluated with `functions` (one context, so one instant, for the whole request; failures
/// appended to `functionErrors` without duplicate texts when given) or, without a context, left
/// as typed.
Request resolveRequest(const Request& request, const VariableScopes& scopes,
                       std::vector<std::string>& unresolved,
                       const FunctionContext* functions = nullptr,
                       std::vector<FunctionError>* functionErrors = nullptr);

} // namespace mr::core
