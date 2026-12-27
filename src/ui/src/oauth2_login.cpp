#include "oauth2_login.h"

#include "mr/core/model.h"
#include "mr/core/url.h"
#include "mr/http/callback_listener.h"
#include "mr/http/client.h"
#include "mr/http/oauth2.h"
#include "token_broker.h"

#include <QByteArray>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace mr::ui {

namespace {

std::function<bool(const QUrl&)>& urlOpener() {
    static std::function<bool(const QUrl&)> opener;
    return opener;
}

/// The redirect URI for a local Callback URL @p url that asks for any free port, once the
/// listener got @p port: `http://127.0.0.1:<port>/callback` for an empty URL, else @p url with
/// its explicit port (`:0`) replaced by @p port. Surrounding whitespace is dropped.
std::string withPort(std::string_view url, int port) {
    const std::size_t begin = url.find_first_not_of(" \t\r\n");
    url = begin == std::string_view::npos ? std::string_view() : url.substr(begin);
    url = url.substr(0, url.find_last_not_of(" \t\r\n") + 1);
    if (url.empty()) {
        return "http://127.0.0.1:" + std::to_string(port) + "/callback";
    }
    const std::size_t authority = url.find("://");
    if (authority == std::string_view::npos) {
        return std::string(url);
    }
    const std::size_t hostBegin = authority + 3;
    const std::size_t hostEnd = std::min(url.find_first_of("/?#", hostBegin), url.size());
    const std::size_t colon = url.find(':', hostBegin);
    if (colon == std::string_view::npos || colon > hostEnd) {
        return std::string(url);
    }
    return std::string(url.substr(0, colon + 1)) + std::to_string(port) +
           std::string(url.substr(hostEnd));
}

} // namespace

void setUrlOpener(std::function<bool(const QUrl&)> opener) { urlOpener() = std::move(opener); }

bool openUrl(const QUrl& url) {
    const QString scheme = url.scheme().toLower();
    if (scheme != "http" && scheme != "https") {
        return false; // never a file, a share or a protocol handler
    }
    if (const auto& opener = urlOpener()) {
        return opener(url);
    }
    return QDesktopServices::openUrl(url);
}

namespace detail {

LoginDialog::LoginDialog(QWidget* parent)
    : QDialog(parent), status_(new QLabel("Starting the login…")), paste_(new QLineEdit),
      use_(new QPushButton("Use")), pasteError_(new QLabel) {
    setObjectName("oauth2LoginDialog");
    setWindowTitle("Log In");
    status_->setObjectName("oauth2LoginStatus");
    status_->setWordWrap(true);
    paste_->setObjectName("oauth2PasteUrl");
    paste_->setPlaceholderText("Paste the redirect URL the browser ended on");
    use_->setObjectName("oauth2UsePasted");
    use_->setAutoDefault(false);
    pasteError_->setObjectName("oauth2PasteError");
    pasteError_->setStyleSheet("color: #c00000;");
    pasteError_->setWordWrap(true);
    pasteError_->hide();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* pasteRow = new QHBoxLayout;
    pasteRow->addWidget(paste_, 1);
    pasteRow->addWidget(use_);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(status_);
    layout->addSpacing(8);
    layout->addWidget(new QLabel("Paste redirect URL:"));
    layout->addLayout(pasteRow);
    layout->addWidget(pasteError_);
    layout->addStretch(1);
    layout->addWidget(buttons);
    resize(520, 180);
    setPasteEnabled(false);

    const auto usePasted = [this] {
        if (use_->isEnabled()) {
            emit pasted(paste_->text());
        }
    };
    connect(use_, &QPushButton::clicked, this, usePasted);
    connect(paste_, &QLineEdit::returnPressed, this, usePasted);
}

void LoginDialog::setStatus(const QString& text) { status_->setText(text); }

void LoginDialog::setPasteError(const QString& message) {
    pasteError_->setText(message);
    pasteError_->setVisible(!message.isEmpty());
}

void LoginDialog::setPasteEnabled(bool enabled) {
    paste_->setEnabled(enabled);
    use_->setEnabled(enabled);
}

void LoginDialog::setListening(bool listening) { listening_ = listening; }

bool LoginDialog::isListening() const { return listening_; }

struct OAuth2Login::Workers {
    http::CancelToken listenCancel;
    http::CancelToken tokenCancel;
    std::mutex mutex;
    std::condition_variable idle;
    /// The login to notify; null once it is being destroyed (guarded by `mutex`).
    OAuth2Login* owner = nullptr;
    /// Worker threads still running (guarded by `mutex`).
    int running = 0;
    http::CallbackResult callbackResult;
    http::TokenResult tokenResult;

    /// Runs `notify(owner)` under the lock when the login still exists. Its signals are queued
    /// to the UI thread, so emitting one only posts an event.
    template <class F> void tell(F notify) {
        const std::scoped_lock lock(mutex);
        if (owner != nullptr) {
            notify(owner);
        }
    }

    /// Starts `work` on a detached thread that co-owns this state.
    template <class F> static void launch(const std::shared_ptr<Workers>& self, F work) {
        {
            const std::scoped_lock lock(self->mutex);
            ++self->running;
        }
        std::thread([self, work = std::move(work)]() mutable {
            work(*self);
            const std::scoped_lock lock(self->mutex);
            --self->running;
            self->idle.notify_all();
        }).detach();
    }
};

OAuth2Login::OAuth2Login(LoginRequest request, std::shared_ptr<TokenBroker> broker,
                         QWidget* dialogParent, QObject* parent)
    : QObject(parent), request_(std::move(request)), broker_(std::move(broker)),
      dialogParent_(dialogParent), workers_(std::make_shared<Workers>()) {
    workers_->owner = this;
    // The worker threads emit these; the slots run here, on the UI thread.
    connect(this, &OAuth2Login::workerListening, this, &OAuth2Login::onListening,
            Qt::QueuedConnection);
    connect(
        this, &OAuth2Login::workerCallbackDone, this,
        [this] {
            http::CallbackResult result;
            {
                const std::scoped_lock lock(workers_->mutex);
                result = workers_->callbackResult;
            }
            onCallback(result);
        },
        Qt::QueuedConnection);
    connect(
        this, &OAuth2Login::workerTokenDone, this,
        [this] {
            http::TokenResult result;
            {
                const std::scoped_lock lock(workers_->mutex);
                result = workers_->tokenResult;
            }
            onToken(result);
        },
        Qt::QueuedConnection);
}

OAuth2Login::~OAuth2Login() {
    workers_->listenCancel.cancel();
    workers_->tokenCancel.cancel();
    {
        std::unique_lock lock(workers_->mutex);
        workers_->owner = nullptr; // no worker reaches this object any more
        // Normally done within ~100 ms; a hung DNS lookup is left to end on its own.
        workers_->idle.wait_for(lock, std::chrono::milliseconds(kWorkerWaitMs),
                                [this] { return workers_->running == 0; });
    }
    if (dialog_ != nullptr) {
        dialog_->disconnect(this);
        dialog_->hide();
        dialog_->deleteLater();
    }
}

bool OAuth2Login::listenerStarted() const { return listenerStarted_; }

LoginDialog* OAuth2Login::dialog() const { return dialog_.data(); }

void OAuth2Login::start() {
    if (request_.resolved.grant == core::OAuth2Grant::AuthorizationCode) {
        startLogin();
        return;
    }
    http::TokenRequest tokenRequest;
    tokenRequest.grant = http::TokenGrant::ClientCredentials;
    tokenRequest.settings = request_.resolved;
    exchange(std::move(tokenRequest));
}

void OAuth2Login::startLogin() {
    if (!core::isHttpUrl(request_.resolved.authUrl)) {
        finish(kAuthUrlNotHttp); // the auth editor refuses it first; this is a second check
        return;
    }
    verifier_ = http::pkceVerifier();
    state_ = http::oauthState();
    auto* waiting = new LoginDialog(dialogParent_.data());
    waiting->setAttribute(Qt::WA_DeleteOnClose);
    waiting->setWindowModality(Qt::WindowModal);
    dialog_ = waiting;
    connect(waiting, &QDialog::finished, this, [this] {
        if (!done_) {
            finish({});
        }
    });
    connect(waiting, &LoginDialog::pasted, this, &OAuth2Login::onPasted);

    const http::CallbackTarget target = http::parseCallbackUrl(request_.resolved.callbackUrl);
    if (!target.local) {
        // Not on this machine: no listener; the user pastes where the browser ended up.
        waiting->setStatus(
            "This callback URL is not on this machine; paste the redirect URL after logging in");
        waiting->show();
        redirectUri_ = request_.resolved.callbackUrl;
        waiting->setPasteEnabled(true);
        const std::string url = http::authorizationUrl(request_.resolved, redirectUri_, state_,
                                                       http::pkceChallenge(verifier_));
        if (!openUrl(QUrl::fromEncoded(QByteArray::fromStdString(url)))) {
            waiting->setPasteError(detail::kBrowserNotOpened);
        }
        return;
    }
    waiting->setListening(true);
    waiting->show();
    http::CallbackOptions options;
    options.port = target.port;
    options.path = target.path;
    options.state = state_;
    listenerStarted_ = true;
    Workers::launch(workers_, [options](Workers& w) {
        http::CallbackResult result =
            http::listenForCallback(options, w.listenCancel, [&w](int port) {
                w.tell([port](OAuth2Login* owner) { emit owner->workerListening(port); });
            });
        w.tell([&w, &result](OAuth2Login* owner) {
            w.callbackResult = std::move(result);
            emit owner->workerCallbackDone();
        });
    });
}

void OAuth2Login::onListening(int port) {
    if (done_ || dialog_ == nullptr) {
        return;
    }
    const http::CallbackTarget target = http::parseCallbackUrl(request_.resolved.callbackUrl);
    if (target.port == 0) {
        // No Callback URL, or one with port 0: the redirect URI names the port we got.
        redirectUri_ = withPort(request_.resolved.callbackUrl, port);
    } else {
        redirectUri_ = request_.resolved.callbackUrl;
    }
    dialog_->setStatus(QString("Log in in your browser. Waiting for the reply on "
                               "http://127.0.0.1:%1%2")
                           .arg(port)
                           .arg(QString::fromStdString(target.path)));
    dialog_->setPasteEnabled(true);
    const std::string url = http::authorizationUrl(request_.resolved, redirectUri_, state_,
                                                   http::pkceChallenge(verifier_));
    if (!openUrl(QUrl::fromEncoded(QByteArray::fromStdString(url)))) {
        dialog_->setPasteError(detail::kBrowserNotOpened);
    }
}

void OAuth2Login::onCallback(const http::CallbackResult& result) {
    if (dialog_ != nullptr) {
        dialog_->setListening(false);
    }
    if (done_ || exchanging_) {
        return; // cancelled, or a pasted URL won the race
    }
    if (!result.message.empty()) {
        finish(QString::fromStdString(result.message));
        return;
    }
    exchangeCode(result.code);
}

void OAuth2Login::onPasted(const QString& url) {
    if (done_ || exchanging_ || redirectUri_.empty()) {
        return;
    }
    std::string message;
    const std::optional<std::string> code =
        http::codeFromRedirectUrl(url.toStdString(), state_, message);
    if (!code) {
        if (dialog_ != nullptr) {
            dialog_->setPasteError(QString::fromStdString(message));
        }
        return;
    }
    workers_->listenCancel.cancel(); // the listener is not needed any more
    exchangeCode(*code);
}

void OAuth2Login::exchangeCode(const std::string& code) {
    http::TokenRequest tokenRequest;
    tokenRequest.grant = http::TokenGrant::AuthorizationCode;
    tokenRequest.settings = request_.resolved;
    tokenRequest.code = code;
    tokenRequest.redirectUri = redirectUri_;
    tokenRequest.codeVerifier = verifier_;
    exchange(std::move(tokenRequest));
}

void OAuth2Login::exchange(http::TokenRequest tokenRequest) {
    exchanging_ = true;
    if (dialog_ != nullptr) {
        dialog_->setStatus("Getting the access token…");
        dialog_->setPasteError({});
        dialog_->setPasteEnabled(false);
    }
    Workers::launch(
        workers_, [tokenRequest = std::move(tokenRequest), options = request_.options](Workers& w) {
            http::TokenResult result = http::requestToken(tokenRequest, options, w.tokenCancel);
            w.tell([&w, &result](OAuth2Login* owner) {
                w.tokenResult = std::move(result);
                emit owner->workerTokenDone();
            });
        });
}

void OAuth2Login::onToken(const http::TokenResult& result) {
    if (done_) {
        return;
    }
    if (!result.token) {
        finish(QString::fromStdString(result.error));
        return;
    }
    TokenBroker::Need need;
    need.owner = request_.owner;
    need.ownerLabel = request_.ownerLabel;
    need.environment = request_.environment;
    need.resolved = request_.resolved;
    if (broker_ != nullptr) {
        broker_->put(tokenFromResponse(need, *result.token, {}));
    }
    finish({});
}

void OAuth2Login::cancel() {
    if (!done_) {
        finish({});
    }
}

void OAuth2Login::finish(const QString& error) {
    done_ = true;
    workers_->listenCancel.cancel();
    workers_->tokenCancel.cancel();
    if (dialog_ != nullptr) {
        dialog_->disconnect(this);
        dialog_->close();
    }
    emit finished(error);
}

} // namespace detail
} // namespace mr::ui
