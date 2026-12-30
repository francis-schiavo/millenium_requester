/// @file
/// Internal: the OAuth 2.0 tokens of one collection (or of the scratch tabs), shared by every send.
#pragma once

#include "mr/core/model.h"
#include "mr/core/oauth2.h"
#include "mr/http/client.h"
#include "mr/http/oauth2.h"

#include <QObject>
#include <QString>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui::detail {

/// The OAuth 2.0 tokens of one collection, by owner (`core::ownerKey`) and environment.
///
/// Thread-safe: `stored` and `obtain` may be called from any thread (sends run on worker
/// threads); `put`, `clear` and the destructor run on the thread that created the broker (the UI
/// thread), which also does the writes of `tokens.local.yaml` (`storage::saveToken`): `obtain`
/// updates the memory at once and posts the write there (`savesQueued`, a queued connection).
/// When the last reference drops on another thread, that thread writes what is still queued (the
/// UI thread's event loop may have ended, at quit); writes never overlap.
/// Tokens are read from the file once, at construction, and again before every refresh (another
/// window may have refreshed already).
///
/// An empty directory makes a memory-only broker (the scratch tabs): nothing is ever written.
/// A file that cannot be read or parsed at construction is never read or written again: `loadError`
/// says why (the session reports it once, like a broken local file) and the tokens live in memory
/// for the session.
///
/// Create it with `makeTokenBroker`, so the last reference, wherever it drops (a send ending on a
/// worker thread), deletes the broker on its own thread.
class TokenBroker : public QObject {
    Q_OBJECT
  public:
    /// Reads `<collectionDir>/tokens.local.yaml`; an empty path keeps tokens in memory only.
    /// `readOnly`: the file is read at construction and before each fetch but never written, and
    /// no refresh token is used (a rotating provider would void the one on disk); a fetched
    /// token lives in memory only (the MCP server's sends).
    explicit TokenBroker(std::filesystem::path collectionDir, bool readOnly = false);

    /// Writes the tokens whose save is still queued.
    ~TokenBroker() override;

    TokenBroker(const TokenBroker&) = delete;
    TokenBroker& operator=(const TokenBroker&) = delete;
    TokenBroker(TokenBroker&&) = delete;
    TokenBroker& operator=(TokenBroker&&) = delete;

    /// Why the token file could not be read at construction (`tokens.local.yaml: <reason>`), or
    /// empty.
    [[nodiscard]] QString loadError() const;

    /// The token kept for `owner` in `environment`, valid or not, matching the settings or not.
    [[nodiscard]] std::optional<core::OAuth2Token> stored(std::string_view owner,
                                                          std::string_view environment) const;

    /// What a send needs a token for.
    struct Need {
        /// `core::ownerKey` of the item whose auth applies.
        std::string owner;
        /// For messages: `collection`, `folder "<name>"` or `request`.
        std::string ownerLabel;
        /// The environment active when Send was pressed (`""` for none); the token is saved under
        /// it.
        std::string environment;
        /// The settings with every variable resolved (the client secret too, unless
        /// `secretRefusal` is set).
        core::OAuth2Settings resolved;
        /// Transport options of the token request (those of the request being sent).
        http::SendOptions options;
        /// False: only look up a valid matching token, never fetch or refresh (Copy as curl).
        bool allowFetch = true;
        /// Set when the client secret did not resolve: the refusal given instead of a fetch or a
        /// refresh, which need it. A valid stored token is still used.
        QString secretRefusal;
    };

    /// What `obtain` got.
    struct Outcome {
        /// The token to send, when there is one.
        std::optional<core::OAuth2Token> token;
        /// `Fetched a new access token`, `Refreshed the access token`, or empty.
        QString note;
        /// Why there is no token (empty when there is one, and for a lookup that found none).
        QString error;
    };

    /// Finds a token for `need`, on a worker thread (it blocks on the network). A valid token that
    /// matches the settings is returned as it is. Otherwise, unless `allowFetch` is false: the file
    /// is read again (another window may hold a newer token), then a refresh token is used
    /// (`grant_type=refresh_token`); when there is none or the refresh fails, Client Credentials
    /// fetches a new token and Authorization Code gives `No access token: press Get New Access
    /// Token in the <ownerLabel> auth`. A token request that fails gives its message. Calls for
    /// the same owner and environment while one is fetching wait for it and share its result.
    /// Cancelling `cancel` stops the wait and the token request (`error` is then `Cancelled`).
    Outcome obtain(const Need& need, const http::CancelToken& cancel);

    /// Keeps `token` (from Get New Access Token) and saves it. UI thread.
    void put(const core::OAuth2Token& token);

    /// Forgets the token of `owner` in `environment` and removes it from the file. UI thread.
    void clear(std::string_view owner, std::string_view environment);

    /// Writes the saves `obtain` queued, now, on the calling thread (any thread).
    void flushPendingSaves() { writePending(); }

    /// Test only: the next `obtain` that lands a fetch throws `std::bad_alloc` right after it
    /// takes the lock to land it (as an allocation there could).
    void failNextLandingForTest() { failLanding_ = true; }

  signals:
    /// A token was kept, replaced or forgotten (emitted on the broker's thread).
    void tokensChanged();
    /// Saving failed or needs attention (one line for the status bar); each message once.
    void problem(QString message);
    /// Internal: `obtain` queued a save (emitted on a worker thread; handled, queued, on the
    /// broker's thread, which writes it and emits `tokensChanged`).
    void savesQueued();

  private:
    using Key = std::pair<std::string, std::string>;
    /// One fetch or refresh in progress, shared by every caller that needs the same token.
    struct Flight {
        /// What it asks for: a waiter with other settings does not take its result.
        core::OAuth2Settings settings;
        bool done = false;
        Outcome outcome;
    };

    Outcome fetch(const Need& need, const http::CancelToken& cancel);
    void writePending();
    void persist(const core::OAuth2Token& token);
    void report(const std::string& message);

    std::filesystem::path dir_;
    QString loadError_;
    /// Set at construction when the file could not be read or parsed: it is then never read or
    /// written again this session (it is not ours to overwrite); tokens live in memory only.
    /// Never changes afterwards, so worker threads read it without the lock.
    bool fileBroken_ = false;
    /// Set at construction: never write the file (see the constructor).
    bool readOnly_ = false;
    mutable std::mutex mutex_;
    std::condition_variable flightDone_;
    std::map<Key, core::OAuth2Token> tokens_;
    std::map<Key, std::shared_ptr<Flight>> flights_;
    /// Held for every write of the file and every use of `reported_` (`writePending` may run on
    /// a worker while the UI thread handles a queued save).
    std::mutex writeMutex_;
    /// Tokens `obtain` got whose write has not happened yet (guarded by `mutex_`).
    std::vector<core::OAuth2Token> pendingSaves_;
    /// Messages already reported (UI thread only).
    std::vector<std::string> reported_;
    /// See `failNextLandingForTest`.
    std::atomic<bool> failLanding_{false};
};

/// The token record for what the endpoint answered to a request made for `need`: its owner,
/// environment and resolved settings (never the client secret), the response's tokens, and
/// `expiresAt` from `expires_in` counted from now. A response without a refresh token keeps
/// `previousRefresh`.
core::OAuth2Token tokenFromResponse(const TokenBroker::Need& need,
                                    const http::TokenResponse& response,
                                    const std::string& previousRefresh);

/// A new broker for `collectionDir` (empty: memory only) whose last reference deletes it on the
/// thread that called this (with `deleteLater` when that is another thread, which first writes
/// the saves still queued: `deleteLater` never runs once that thread's event loop has ended).
std::shared_ptr<TokenBroker> makeTokenBroker(std::filesystem::path collectionDir,
                                             bool readOnly = false);

} // namespace mr::ui::detail
