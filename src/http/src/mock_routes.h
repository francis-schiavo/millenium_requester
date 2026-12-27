#pragma once

/// @file
/// The mock server's routes as a pure function, so tests can call them without a socket.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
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

/// Most `/delay` requests that wait at once; more are answered `503` with
/// `kMockTooManyDelaysMessage` at once, so delays never hold every worker thread.
inline constexpr int kMockMaxConcurrentDelays = 4;

/// The `error` of the `503` for a `/delay` past `kMockMaxConcurrentDelays`.
inline constexpr std::string_view kMockTooManyDelaysMessage =
    "Too many delayed requests at once (at most 4); try again later";
// The message, the manual (chapters 12 and 13), docs and tests quote the number: changing the
// constant needs all of them changed too.
static_assert(kMockMaxConcurrentDelays == 4,
              "kMockTooManyDelaysMessage, the manual and the tests say \"at most 4\"");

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

/// The only OAuth 2.0 client the mock knows.
inline constexpr std::string_view kMockClientId = "mock-client";

/// The secret of `kMockClientId`.
inline constexpr std::string_view kMockClientSecret = "mock-secret";

/// `expires_in` of every access token the mock issues, in seconds.
inline constexpr int kMockTokenLifetimeSeconds = 3600;

/// How long an authorization code can be exchanged after it was issued.
inline constexpr std::chrono::minutes kMockCodeLifetime{10};

/// Most authorization codes kept at once; issuing another drops the oldest.
inline constexpr std::size_t kMockMaxCodes = 1000;

/// Most refresh tokens kept at once; issuing another drops the oldest.
inline constexpr std::size_t kMockMaxRefreshTokens = 1000;

/// Most pets in the `/pets` store.
inline constexpr std::size_t kMockMaxPets = 1000;

/// Longest pet `name` and `tag`, in characters (Unicode code points).
inline constexpr std::size_t kMockMaxPetText = 200;

/// An authorization code issued by `/oauth/authorize`, with what the exchange must match.
struct MockAuthCode {
    /// The code itself (opaque, random).
    std::string code;
    /// The client it was issued to.
    std::string clientId;
    /// The `redirect_uri` of the authorization request.
    std::string redirectUri;
    /// The S256 `code_challenge`.
    std::string challenge;
    /// The `scope` of the authorization request; empty when none.
    std::string scope;
    /// When it was issued.
    std::chrono::steady_clock::time_point issued;
};

/// A refresh token issued by `/oauth/token`.
struct MockRefreshToken {
    /// The token itself (opaque, random).
    std::string token;
    /// The client it was issued to.
    std::string clientId;
    /// The scope granted; empty when none.
    std::string scope;
};

/// A pet in the `/pets` store.
struct MockPet {
    /// Its id, from 1, never reused until the server restarts.
    std::int64_t id = 0;
    /// Its name (1 to 200 characters).
    std::string name;
    /// Its tag (at most 200 characters), when it has one.
    std::optional<std::string> tag;
};

/// In-memory state of one mock server run (pets, issued codes and tokens). Thread-safe: every
/// method locks the private mutex (routes run on several server threads at once).
class MockState {
  public:
    /// Empties the state; the server calls it on every start.
    void reset();

    /// Keeps @p code, dropping the oldest when more than `kMockMaxCodes` are kept.
    void addCode(MockAuthCode code);

    /// Removes and returns the code @p code (single use); nullopt when it is not kept.
    std::optional<MockAuthCode> takeCode(std::string_view code);

    /// Keeps @p token, dropping the oldest when more than `kMockMaxRefreshTokens` are kept.
    void addRefreshToken(MockRefreshToken token);

    /// Removes and returns the refresh token @p token (tokens rotate); nullopt when not kept.
    std::optional<MockRefreshToken> takeRefreshToken(std::string_view token);

    /// Every pet, in id order.
    std::vector<MockPet> pets() const;

    /// The pet with id @p id, if any.
    std::optional<MockPet> pet(std::int64_t id) const;

    /// Stores a new pet with the next id; nullopt when `kMockMaxPets` pets are stored.
    std::optional<MockPet> addPet(std::string name, std::optional<std::string> tag);

    /// Replaces the pet with @p pet's id; false when there is none.
    bool replacePet(const MockPet& pet);

    /// Removes the pet with id @p id; false when there is none.
    bool removePet(std::int64_t id);

  private:
    mutable std::mutex mutex_;
    std::deque<MockAuthCode> codes_;
    std::deque<MockRefreshToken> refreshTokens_;
    std::map<std::int64_t, MockPet> pets_;
    std::int64_t nextPetId_ = 1;
};

/// Answers @p request. Never throws for any input; bad input gives a 4xx with a JSON body
/// `{"error": "..."}`, an unknown path a 404 whose JSON also lists the routes.
MockResponse route(const MockRequest& request, MockState& state);

} // namespace mr::http::detail
