#include <algorithm>
#include <initializer_list>
#include <mr/core/variables.h>
#include <ranges>
#include <utility>

namespace mr::core {

bool isValidVariableName(std::string_view name) {
    const auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    return !name.empty() && lower(name.front()) &&
           std::ranges::all_of(name, [&](char c) { return lower(c) || digit(c) || c == '_'; });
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

std::string resolveInto(std::string_view input, const VariableScopes& scopes,
                        std::vector<std::string>& unresolved) {
    std::string out;
    out.reserve(input.size());
    std::size_t pos = 0;
    for (const auto& placeholder : findPlaceholders(input)) {
        out.append(input.substr(pos, placeholder.begin - pos));
        if (auto value = scopes.lookup(placeholder.name)) {
            out.append(*value);
        } else {
            out.append(input.substr(placeholder.begin, placeholder.end - placeholder.begin));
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
    Resolved result;
    result.text = resolveInto(input, scopes, result.unresolved);
    return result;
}

Auth resolveAuth(const Auth& auth, const VariableScopes& scopes,
                 std::vector<std::string>& unresolved) {
    // Only the fields the kind uses: a leftover from an earlier kind is not sent, so it must not
    // stop the send either.
    Auth out = auth;
    switch (auth.kind) {
    case AuthKind::Basic:
        out.username = resolveInto(out.username, scopes, unresolved);
        out.password = resolveInto(out.password, scopes, unresolved);
        break;
    case AuthKind::Bearer:
        out.token = resolveInto(out.token, scopes, unresolved);
        break;
    case AuthKind::ApiKey:
        out.keyName = resolveInto(out.keyName, scopes, unresolved);
        out.keyValue = resolveInto(out.keyValue, scopes, unresolved);
        break;
    case AuthKind::OAuth2:
        for (std::string* field :
             {&out.oauth2.authUrl, &out.oauth2.tokenUrl, &out.oauth2.clientId,
              &out.oauth2.clientSecret, &out.oauth2.scope, &out.oauth2.callbackUrl}) {
            *field = resolveInto(*field, scopes, unresolved);
        }
        break;
    case AuthKind::Inherit:
    case AuthKind::None:
        break;
    }
    return out;
}

Request resolveRequest(const Request& request, const VariableScopes& scopes,
                       std::vector<std::string>& unresolved) {
    Request out = request;
    out.url = resolveInto(request.url, scopes, unresolved);
    for (auto& header : out.headers) {
        if (!header.enabled) {
            continue;
        }
        header.name = resolveInto(header.name, scopes, unresolved);
        header.value = resolveInto(header.value, scopes, unresolved);
    }
    if (request.body.kind != BodyKind::None) {
        out.body.text = resolveInto(request.body.text, scopes, unresolved);
        out.body.filePath = resolveInto(request.body.filePath, scopes, unresolved);
        for (auto& field : out.body.fields) {
            if (!field.enabled) {
                continue;
            }
            field.name = resolveInto(field.name, scopes, unresolved);
            field.value = resolveInto(field.value, scopes, unresolved);
        }
    }
    out.auth = resolveAuth(request.auth, scopes, unresolved);
    if (out.options.proxyUrl && out.options.proxy == ProxyMode::Manual) {
        out.options.proxyUrl = resolveInto(*out.options.proxyUrl, scopes, unresolved);
    }
    return out;
}

} // namespace mr::core
