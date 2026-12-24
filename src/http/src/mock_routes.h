#pragma once

/// @file
/// The mock server's routes as a pure function, so tests can call them without a socket.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::http::detail {

/// Largest request body a route accepts (1 MB); the server refuses larger ones before routing.
inline constexpr std::size_t kMockMaxBodyBytes = std::size_t{1024} * 1024;

/// Largest `/bytes/{n}` (1 MB).
inline constexpr std::size_t kMockMaxBytes = std::size_t{1024} * 1024;

/// Longest `/delay/{s}`, in seconds.
inline constexpr int kMockMaxDelaySeconds = 10;

/// Most hops of `/redirect/{n}`.
inline constexpr int kMockMaxRedirects = 10;

/// Deepest nesting of arrays and objects a route parses from a request body.
inline constexpr int kMockMaxJsonDepth = 64;

/// The `error` of a `400` for a body nested deeper than `kMockMaxJsonDepth`.
inline constexpr std::string_view kMockJsonTooDeepMessage = "JSON nested deeper than 64 levels";

/// Outcome of `parseJsonLimited`.
struct MockJson {
    /// How the parse went.
    enum class Result : std::uint8_t {
        /// `value` holds the document.
        Ok,
        /// Not JSON; `value` is null.
        Invalid,
        /// Nested deeper than allowed; not parsed, `value` is null.
        TooDeep
    };
    /// How the parse went.
    Result result = Result::Invalid;
    /// The document when `result` is `Ok`.
    nlohmann::json value;
};

/// Parses a request body as JSON, refusing it unparsed when arrays and objects nest deeper than
/// @p maxDepth (`core::jsonNestingWithin`): nlohmann/json parses, copies and dumps recursively, so
/// a deep body would overflow the stack, and a moderately deep one would make a huge indented echo.
/// Every route that reads a JSON body uses it and answers `TooDeep` with `400` and
/// `kMockJsonTooDeepMessage`.
MockJson parseJsonLimited(std::string_view body, int maxDepth = kMockMaxJsonDepth);

/// One request as the mock server received it.
struct MockRequest {
    /// The method, upper case as sent.
    std::string method;
    /// The path as sent, still percent-encoded, without the query.
    std::string path;
    /// The query as sent (after `?`, without it), still percent-encoded.
    std::string query;
    /// The request headers in the order received, names as sent.
    std::vector<std::pair<std::string, std::string>> headers;
    /// The request body.
    std::string body;
};

/// What the mock server answers.
struct MockResponse {
    /// The status code.
    int status = 200;
    /// Response headers (`Content-Type` among them when there is a body).
    std::vector<std::pair<std::string, std::string>> headers;
    /// The response body.
    std::string body;
    /// How long the server waits before answering (`/delay/{s}`); a stop cuts it short.
    std::chrono::milliseconds delay{0};
};

/// In-memory state of one mock server run (pets, issued codes and tokens). Thread-safe: every
/// method locks the private mutex (routes run on several server threads at once).
class MockState {
  public:
    /// Empties the state; the server calls it on every start.
    void reset();

  private:
    std::mutex mutex_;
};

/// Answers @p request. Never throws for any input; bad input gives a 4xx with a JSON body
/// `{"error": "..."}`, an unknown path a 404 whose JSON also lists the routes.
MockResponse route(const MockRequest& request, MockState& state);

} // namespace mr::http::detail
