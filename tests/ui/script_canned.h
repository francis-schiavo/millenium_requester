/// @file
/// The canned request, scopes and response that the Insert example snippets and the scripting
/// tutorial's code blocks run against.
#pragma once

#include "mr/core/environment.h"
#include "mr/core/model.h"

#include <chrono>
#include <string>

namespace mr_test {

/// The JSON body of `cannedRequest()`.
inline const std::string kCannedBody = R"({"name":"Rex"})";
/// The value of `signing_key` in `cannedScopes()`.
inline const std::string kCannedSigningKey = "test-key";

/// A JSON POST to 127.0.0.1 (never sent).
inline mr::core::Request cannedRequest() {
    mr::core::Request r;
    r.method = "POST";
    r.url = "http://127.0.0.1:1/pets";
    r.headers = {{.name = "Accept", .value = "application/json", .enabled = true}};
    r.body.kind = mr::core::BodyKind::Json;
    r.body.text = kCannedBody;
    return r;
}

/// An active environment that has `signing_key`.
inline mr::core::ScopeValues cannedScopes() {
    mr::core::ScopeValues scopes;
    scopes.environment = mr::core::VariableMap{{"signing_key", kCannedSigningKey}};
    return scopes;
}

/// A 200 JSON response with `id`, `token` and `items`, 120 ms.
inline mr::core::Response cannedResponse() {
    mr::core::Response r;
    r.status = 200;
    r.reason = "OK";
    r.headers = {{.name = "Content-Type", .value = "application/json", .enabled = true}};
    r.body = R"({"id": 7, "token": "abc", "items": [1,2]})";
    r.timings.total = std::chrono::milliseconds(120);
    return r;
}

} // namespace mr_test
