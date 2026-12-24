#pragma once

/// @file
/// Helpers shared by the mock server tests: building requests for `detail::route`, reading its
/// answers, and a running server on a free port.

#include "mock_routes.h"
#include "mr/core/model.h"
#include "mr/http/client.h"
#include "mr/http/mock_server.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mock_test {

/// A request for @p target (path and optional `?query`) with `Host: 127.0.0.1:8086`.
inline mr::http::detail::MockRequest
req(std::string method, std::string target, std::string body = {},
    std::vector<std::pair<std::string, std::string>> headers = {}) {
    mr::http::detail::MockRequest r;
    r.method = std::move(method);
    if (const auto q = target.find('?'); q != std::string::npos) {
        r.query = target.substr(q + 1);
        target.resize(q);
    }
    r.path = std::move(target);
    r.headers = std::move(headers);
    r.headers.emplace_back("Host", "127.0.0.1:8086");
    r.body = std::move(body);
    return r;
}

/// Routes @p r with a fresh state.
inline mr::http::detail::MockResponse call(const mr::http::detail::MockRequest& r) {
    mr::http::detail::MockState state;
    return mr::http::detail::route(r, state);
}

/// The first header named @p name (any case).
inline std::optional<std::string> header(const mr::http::detail::MockResponse& res,
                                         std::string_view name) {
    for (const auto& [n, v] : res.headers) {
        if (n.size() == name.size() &&
            std::equal(n.begin(), n.end(), name.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) ==
                       std::tolower(static_cast<unsigned char>(b));
            })) {
            return v;
        }
    }
    return std::nullopt;
}

/// Every header named exactly @p name.
inline std::vector<std::string> headers(const mr::http::detail::MockResponse& res,
                                        std::string_view name) {
    std::vector<std::string> out;
    for (const auto& [n, v] : res.headers) {
        if (n == name) {
            out.push_back(v);
        }
    }
    return out;
}

/// The body parsed as JSON (throws when it is not JSON).
inline nlohmann::json bodyJson(const mr::http::detail::MockResponse& res) {
    return nlohmann::json::parse(res.body);
}

/// A started mock server on a free port.
struct Running {
    /// The server.
    mr::http::MockServer server;
    /// Starts `server` on a free port (a failure is reported, not thrown).
    Running() {
        const auto started = server.start(0);
        EXPECT_TRUE(started.ok) << started.error;
    }
    /// `http://127.0.0.1:<port>` followed by @p path.
    [[nodiscard]] std::string url(std::string_view path) const {
        return "http://127.0.0.1:" + std::to_string(server.port()) + std::string(path);
    }
};

/// Options for a send to the mock: no redirects, no proxy, 15 s.
inline mr::http::SendOptions sendOptions() {
    using namespace std::chrono_literals;
    mr::http::SendOptions options;
    options.followRedirects = false;
    options.proxy = mr::http::SendOptions::Proxy::None;
    options.timeout = 15s;
    return options;
}

/// Sends @p method @p url with a raw @p body of @p contentType (`text/plain` when empty).
inline mr::http::SendResult sendTo(const std::string& url, std::string method = "GET",
                                   std::string body = {}, std::string contentType = {}) {
    mr::core::Request r;
    r.method = std::move(method);
    r.url = url;
    if (!body.empty()) {
        r.body.kind = mr::core::BodyKind::Raw;
        r.body.text = std::move(body);
        r.body.contentType = contentType.empty() ? "text/plain" : std::move(contentType);
    }
    return mr::http::send(r, sendOptions(), mr::http::CancelToken{});
}

} // namespace mock_test
