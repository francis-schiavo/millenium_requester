#include "mr/core/model.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <mr/core/functions.h>
#include <mr/core/variables.h>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::core {

bool isValidVariableName(std::string_view name) {
    const auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto part = [&](std::string_view p) {
        return !p.empty() && lower(p.front()) &&
               std::ranges::all_of(p, [&](char c) { return lower(c) || digit(c) || c == '_'; });
    };
    const auto colon = name.find(':');
    if (colon == std::string_view::npos) {
        return part(name);
    }
    return part(name.substr(0, colon)) && part(name.substr(colon + 1));
}

void VariableScopes::push(VariableMap scope) { scopes_.push_back(std::move(scope)); }

std::optional<std::string> VariableScopes::lookup(std::string_view name) const {
    for (const auto& scope : std::views::reverse(scopes_)) {
        if (auto found = scope.find(name); found != scope.end()) {
            return found->second;
        }
    }
    return std::nullopt;
}

namespace {

std::string_view trim(std::string_view s) {
    constexpr std::string_view kSpaces = " \t";
    const auto first = s.find_first_not_of(kSpaces);
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = s.find_last_not_of(kSpaces);
    return s.substr(first, last - first + 1);
}

void addUnique(std::vector<std::string>& list, const std::string& name) {
    if (std::ranges::find(list, name) == list.end()) {
        list.push_back(name);
    }
}

/// Where function placeholders go: evaluated with `context` (when set), failures into `errors`
/// (when set).
struct FunctionSink {
    const FunctionContext* context = nullptr;
    std::vector<FunctionError>* errors = nullptr;
};

void addUniqueError(std::vector<FunctionError>& list, const std::string& text, std::string reason) {
    if (std::ranges::find(list, text, &FunctionError::text) == list.end()) {
        list.push_back({text, std::move(reason)});
    }
}

std::string resolveInto(std::string_view input, const VariableScopes& scopes,
                        std::vector<std::string>& unresolved, const FunctionSink& functions) {
    std::string out;
    out.reserve(input.size());
    std::size_t pos = 0;
    for (const auto& placeholder : findPlaceholders(input)) {
        out.append(input.substr(pos, placeholder.begin - pos));
        const auto typed = input.substr(placeholder.begin, placeholder.end - placeholder.begin);
        if (isFunctionName(placeholder.name)) {
            if (functions.context == nullptr) {
                out.append(typed);
            } else if (auto result = callFunction(placeholder.name, *functions.context);
                       result.value) {
                out.append(*result.value);
            } else {
                out.append(typed);
                if (functions.errors != nullptr) {
                    addUniqueError(*functions.errors, placeholder.name, std::move(result.error));
                }
            }
        } else if (auto value = scopes.lookup(placeholder.name)) {
            out.append(*value);
        } else {
            out.append(typed);
            addUnique(unresolved, placeholder.name);
        }
        pos = placeholder.end;
    }
    out.append(input.substr(pos));
    return out;
}

} // namespace

std::vector<Placeholder> findPlaceholders(std::string_view text) {
    std::vector<Placeholder> found;
    std::size_t pos = 0;
    while (pos < text.size()) {
        auto open = text.find("{{", pos);
        if (open == std::string_view::npos) {
            break;
        }
        // "{{{x}}}": the innermost "{{" opens the variable; extra braces stay literal.
        while (open + 2 < text.size() && text[open + 2] == '{') {
            ++open;
        }
        const auto close = text.find("}}", open + 2);
        if (close == std::string_view::npos) {
            break;
        }
        found.push_back(
            {open, close + 2, std::string(trim(text.substr(open + 2, close - open - 2)))});
        pos = close + 2;
    }
    return found;
}

Resolved resolveVariables(std::string_view input, const VariableScopes& scopes) {
    return resolveVariables(input, scopes, nullptr);
}

Resolved resolveVariables(std::string_view input, const VariableScopes& scopes,
                          const FunctionContext* functions) {
    Resolved result;
    result.text = resolveInto(input, scopes, result.unresolved,
                              {.context = functions, .errors = &result.functionErrors});
    return result;
}

Auth resolveAuth(const Auth& auth, const VariableScopes& scopes,
                 std::vector<std::string>& unresolved, const FunctionContext* functions,
                 std::vector<FunctionError>* functionErrors) {
    const FunctionSink sink{.context = functions, .errors = functionErrors};
    // Only the fields the kind uses: a leftover from an earlier kind is not sent, so it must not
    // stop the send either.
    Auth out = auth;
    switch (auth.kind) {
    case AuthKind::Basic:
        out.username = resolveInto(out.username, scopes, unresolved, sink);
        out.password = resolveInto(out.password, scopes, unresolved, sink);
        break;
    case AuthKind::Bearer:
        out.token = resolveInto(out.token, scopes, unresolved, sink);
        break;
    case AuthKind::ApiKey:
        out.keyName = resolveInto(out.keyName, scopes, unresolved, sink);
        out.keyValue = resolveInto(out.keyValue, scopes, unresolved, sink);
        break;
    case AuthKind::OAuth2:
        for (std::string* field :
             {&out.oauth2.authUrl, &out.oauth2.tokenUrl, &out.oauth2.clientId,
              &out.oauth2.clientSecret, &out.oauth2.scope, &out.oauth2.callbackUrl}) {
            *field = resolveInto(*field, scopes, unresolved, sink);
        }
        break;
    case AuthKind::Inherit:
    case AuthKind::None:
        break;
    }
    return out;
}

Request resolveRequest(const Request& request, const VariableScopes& scopes,
                       std::vector<std::string>& unresolved, const FunctionContext* functions,
                       std::vector<FunctionError>* functionErrors) {
    const FunctionSink sink{.context = functions, .errors = functionErrors};
    Request out = request;
    out.url = resolveInto(request.url, scopes, unresolved, sink);
    for (auto& header : out.headers) {
        if (!header.enabled) {
            continue;
        }
        header.name = resolveInto(header.name, scopes, unresolved, sink);
        header.value = resolveInto(header.value, scopes, unresolved, sink);
    }
    if (request.body.kind != BodyKind::None) {
        out.body.text = resolveInto(request.body.text, scopes, unresolved, sink);
        out.body.filePath = resolveInto(request.body.filePath, scopes, unresolved, sink);
        for (auto& field : out.body.fields) {
            if (!field.enabled) {
                continue;
            }
            field.name = resolveInto(field.name, scopes, unresolved, sink);
            field.value = resolveInto(field.value, scopes, unresolved, sink);
        }
    }
    out.auth = resolveAuth(request.auth, scopes, unresolved, functions, functionErrors);
    if (out.options.proxyUrl && out.options.proxy == ProxyMode::Manual) {
        out.options.proxyUrl = resolveInto(*out.options.proxyUrl, scopes, unresolved, sink);
    }
    return out;
}

} // namespace mr::core
