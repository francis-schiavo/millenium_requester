#include "token_broker.h"

#include "mr/core/model.h"
#include "mr/core/oauth2.h"
#include "mr/http/client.h"
#include "mr/http/oauth2.h"
#include "mr/storage/store.h"
#include "mr/storage/tokens.h"

#include <QString>
#include <QThread>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui::detail {

namespace {

using Clock = std::chrono::system_clock;

/// How often a caller waiting for another's fetch checks its own cancel.
constexpr std::chrono::milliseconds kWaitPoll{50};

/// The error of a cancelled send.
QString cancelledText() { return QStringLiteral("Cancelled"); }

bool usable(const core::OAuth2Token& token, const core::OAuth2Settings& resolved) {
    return core::tokenMatches(token, resolved) && core::isTokenValid(token, Clock::now());
}

} // namespace

core::OAuth2Token tokenFromResponse(const TokenBroker::Need& need,
                                    const http::TokenResponse& response,
                                    const std::string& previousRefresh) {
    core::OAuth2Token token;
    token.owner = need.owner;
    token.environment = need.environment;
    token.grant = need.resolved.grant;
    token.tokenUrl = need.resolved.tokenUrl;
    if (need.resolved.grant == core::OAuth2Grant::AuthorizationCode) {
        token.authUrl = need.resolved.authUrl;
    }
    token.clientId = need.resolved.clientId;
    token.scope = need.resolved.scope;
    token.accessToken = response.accessToken;
    token.refreshToken = response.refreshToken.empty() ? previousRefresh : response.refreshToken;
    if (response.expiresIn) {
        token.expiresAt = std::chrono::time_point_cast<Clock::duration>(Clock::now()) +
                          std::chrono::duration_cast<Clock::duration>(*response.expiresIn);
    }
    return token;
}

TokenBroker::TokenBroker(std::filesystem::path collectionDir, bool readOnly)
    : dir_(std::move(collectionDir)), readOnly_(readOnly) {
    connect(
        this, &TokenBroker::savesQueued, this,
        [this] {
            writePending();
            emit tokensChanged();
        },
        Qt::QueuedConnection);
    if (dir_.empty()) {
        return;
    }
    storage::TokensLoad loaded = storage::loadTokens(dir_);
    if (!loaded.error.empty()) {
        loadError_ = QString::fromStdString(loaded.error);
        fileBroken_ = true;
        reported_.push_back(loaded.error); // the session shows it with the load warnings
        return;
    }
    for (core::OAuth2Token& token : loaded.tokens) {
        Key key{token.owner, token.environment};
        tokens_.insert_or_assign(std::move(key), std::move(token));
    }
}

TokenBroker::~TokenBroker() { writePending(); }

QString TokenBroker::loadError() const { return loadError_; }

std::optional<core::OAuth2Token> TokenBroker::stored(std::string_view owner,
                                                     std::string_view environment) const {
    const std::scoped_lock lock(mutex_);
    const auto it = tokens_.find(Key{std::string(owner), std::string(environment)});
    if (it == tokens_.end()) {
        return std::nullopt;
    }
    return it->second;
}

TokenBroker::Outcome TokenBroker::obtain(const Need& need, const http::CancelToken& cancel) {
    const Key key{need.owner, need.environment};
    std::unique_lock lock(mutex_);
    for (;;) {
        if (const auto it = tokens_.find(key);
            it != tokens_.end() && usable(it->second, need.resolved)) {
            return {.token = it->second, .note = {}, .error = {}};
        }
        if (!need.allowFetch) {
            return {};
        }
        const auto running = flights_.find(key);
        if (running == flights_.end()) {
            break;
        }
        const std::shared_ptr<Flight> flight = running->second;
        while (!flight->done) {
            if (cancel.isCancelled()) {
                return {.token = std::nullopt, .note = {}, .error = cancelledText()};
            }
            flightDone_.wait_for(lock, kWaitPoll);
        }
        // Its result is ours when it asked for the same thing and was not cancelled by its own
        // sender; otherwise look again (and fetch ourselves if still needed).
        if (flight->settings == need.resolved && flight->outcome.error != cancelledText()) {
            return {.token = flight->outcome.token, .note = {}, .error = flight->outcome.error};
        }
    }
    auto flight = std::make_shared<Flight>();
    flight->settings = need.resolved;
    flights_[key] = flight;
    lock.unlock();

    // However this ends (an exception included), the flight is finished and its waiters woken,
    // or every later send for this key would wait until cancelled.
    // It shares `lock`: an exception thrown while `lock` is held (after `lock.lock()` below)
    // must not lock `mutex_` again.
    struct Landing {
        Landing(TokenBroker& owner, std::unique_lock<std::mutex>& shared, const Key& slot,
                Flight& running)
            : broker(owner), held(shared), key(slot), flight(running) {}
        TokenBroker& broker;
        std::unique_lock<std::mutex>& held;
        const Key& key;
        Flight& flight;
        bool landed = false;
        Landing(const Landing&) = delete;
        Landing& operator=(const Landing&) = delete;
        Landing(Landing&&) = delete;
        Landing& operator=(Landing&&) = delete;
        ~Landing() {
            if (landed) {
                return;
            }
            if (!held.owns_lock()) {
                held.lock();
            }
            flight.outcome = {.token = std::nullopt,
                              .note = {},
                              .error = QStringLiteral("Token request failed: internal error")};
            flight.done = true;
            broker.flights_.erase(key);
            held.unlock();
            broker.flightDone_.notify_all();
        }
    } landing(*this, lock, key, *flight);

    Outcome outcome = fetch(need, cancel);

    lock.lock();
    if (failLanding_.exchange(false)) {
        throw std::bad_alloc(); // test only (`failNextLandingForTest`)
    }
    const bool fresh = outcome.token.has_value() && !outcome.note.isEmpty();
    if (outcome.token) {
        tokens_.insert_or_assign(key, *outcome.token);
    }
    if (fresh) {
        pendingSaves_.push_back(*outcome.token);
    }
    flight->outcome = outcome;
    flight->done = true;
    flights_.erase(key);
    landing.landed = true;
    lock.unlock();
    flightDone_.notify_all();
    if (fresh) {
        emit savesQueued(); // queued: the write runs on the broker's thread
    }
    return outcome;
}

TokenBroker::Outcome TokenBroker::fetch(const Need& need, const http::CancelToken& cancel) {
    const Key key{need.owner, need.environment};
    std::optional<core::OAuth2Token> current;
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = tokens_.find(key); it != tokens_.end()) {
            current = it->second;
        }
    }
    // Another window or app instance may have fetched or refreshed meanwhile: its refresh token
    // may be the only one still accepted. A file that cannot be read leaves the memory as it is.
    if (!dir_.empty() && !fileBroken_) {
        const storage::TokensLoad loaded = storage::loadTokens(dir_);
        if (loaded.error.empty()) {
            const auto it = std::ranges::find_if(loaded.tokens, [&](const core::OAuth2Token& t) {
                return t.owner == need.owner && t.environment == need.environment;
            });
            if (it != loaded.tokens.end()) {
                current = *it;
            }
        }
    }
    if (current && usable(*current, need.resolved)) {
        return {.token = current, .note = {}, .error = {}};
    }
    // A read-only broker never refreshes: with refresh-token rotation the new refresh token would
    // live only in its memory and the one on disk, the app's, would be dead.
    if (!readOnly_ && current && core::tokenMatches(*current, need.resolved) &&
        !current->refreshToken.empty()) {
        if (!need.secretRefusal.isEmpty()) {
            return {.token = std::nullopt, .note = {}, .error = need.secretRefusal};
        }
        http::TokenRequest request;
        request.grant = http::TokenGrant::RefreshToken;
        request.settings = need.resolved;
        request.refreshToken = current->refreshToken;
        const http::TokenResult result = http::requestToken(request, need.options, cancel);
        if (cancel.isCancelled()) {
            return {.token = std::nullopt, .note = {}, .error = cancelledText()};
        }
        if (result.token) {
            return {.token = tokenFromResponse(need, *result.token, current->refreshToken),
                    .note = QStringLiteral("Refreshed the access token"),
                    .error = {}};
        }
        // A refused refresh token: fetch a new one where the grant allows it.
    }
    if (need.resolved.grant == core::OAuth2Grant::AuthorizationCode) {
        return {.token = std::nullopt,
                .note = {},
                .error = QString("No access token: press Get New Access Token in the %1 auth")
                             .arg(QString::fromStdString(need.ownerLabel))};
    }
    if (!need.secretRefusal.isEmpty()) {
        return {.token = std::nullopt, .note = {}, .error = need.secretRefusal};
    }
    http::TokenRequest request;
    request.grant = http::TokenGrant::ClientCredentials;
    request.settings = need.resolved;
    const http::TokenResult result = http::requestToken(request, need.options, cancel);
    if (cancel.isCancelled()) {
        return {.token = std::nullopt, .note = {}, .error = cancelledText()};
    }
    if (!result.token) {
        return {.token = std::nullopt, .note = {}, .error = QString::fromStdString(result.error)};
    }
    return {.token = tokenFromResponse(need, *result.token, {}),
            .note = QStringLiteral("Fetched a new access token"),
            .error = {}};
}

void TokenBroker::put(const core::OAuth2Token& token) {
    {
        const std::scoped_lock lock(mutex_);
        tokens_.insert_or_assign(Key{token.owner, token.environment}, token);
    }
    {
        const std::scoped_lock writing(writeMutex_);
        persist(token);
    }
    emit tokensChanged();
}

void TokenBroker::clear(std::string_view owner, std::string_view environment) {
    {
        const std::scoped_lock lock(mutex_);
        tokens_.erase(Key{std::string(owner), std::string(environment)});
    }
    if (!dir_.empty() && !fileBroken_) {
        const std::scoped_lock writing(writeMutex_);
        const storage::SaveResult result = storage::removeToken(dir_, owner, environment);
        if (!result.ok) {
            report(result.error);
        }
    }
    emit tokensChanged();
}

void TokenBroker::writePending() {
    const std::scoped_lock writing(writeMutex_);
    std::vector<core::OAuth2Token> pending;
    {
        const std::scoped_lock lock(mutex_);
        pending.swap(pendingSaves_);
    }
    for (const core::OAuth2Token& token : pending) {
        persist(token);
    }
}

void TokenBroker::persist(const core::OAuth2Token& token) {
    if (dir_.empty() || fileBroken_ || readOnly_) {
        return;
    }
    const storage::SaveResult result = storage::saveToken(dir_, token);
    if (!result.ok) {
        report(result.error);
    } else if (!result.warning.empty()) {
        report(result.warning);
    }
}

void TokenBroker::report(const std::string& message) {
    if (std::ranges::find(reported_, message) != reported_.end()) {
        return;
    }
    reported_.push_back(message);
    emit problem(QString::fromStdString(message));
}

std::shared_ptr<TokenBroker> makeTokenBroker(std::filesystem::path collectionDir, bool readOnly) {
    return {new TokenBroker(std::move(collectionDir), readOnly), [](TokenBroker* broker) {
                if (QThread::currentThread() == broker->thread()) {
                    delete broker;
                } else {
                    // At quit the broker's thread may run no event loop again: write here, or a
                    // fetched token is lost (and fetched again next run).
                    broker->flushPendingSaves();
                    broker->deleteLater();
                }
            }};
}

} // namespace mr::ui::detail
