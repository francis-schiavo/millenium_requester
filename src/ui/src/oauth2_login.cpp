#include "oauth2_login.h"

#include "token_broker.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

namespace mr::ui {

namespace {

std::function<bool(const QUrl&)>& urlOpener() {
    static std::function<bool(const QUrl&)> opener;
    return opener;
}

} // namespace

void setUrlOpener(std::function<bool(const QUrl&)> opener) { urlOpener() = std::move(opener); }

bool openUrl(const QUrl& url) {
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

OAuth2Login::OAuth2Login(LoginRequest request, std::shared_ptr<TokenBroker> broker,
                         QWidget* dialogParent, QObject* parent)
    : QObject(parent), request_(std::move(request)), broker_(std::move(broker)),
      dialogParent_(dialogParent), listenCancel_(std::make_shared<http::CancelToken>()),
      tokenCancel_(std::make_shared<http::CancelToken>()) {
    // The worker threads emit these; the slots run here, on the UI thread.
    connect(this, &OAuth2Login::workerListening, this, &OAuth2Login::onListening,
            Qt::QueuedConnection);
    connect(
        this, &OAuth2Login::workerCallbackDone, this,
        [this] {
            http::CallbackResult result;
            {
                const std::scoped_lock lock(resultsMutex_);
                result = callbackResult_;
            }
            onCallback(result);
        },
        Qt::QueuedConnection);
    connect(
        this, &OAuth2Login::workerTokenDone, this,
        [this] {
            http::TokenResult result;
            {
                const std::scoped_lock lock(resultsMutex_);
                result = tokenResult_;
            }
            onToken(result);
        },
        Qt::QueuedConnection);
}

OAuth2Login::~OAuth2Login() {
    stopThreads();
    if (dialog_ != nullptr) {
        dialog_->disconnect(this);
        dialog_->hide();
        dialog_->deleteLater();
    }
}

void OAuth2Login::stopThreads() {
    listenCancel_->cancel();
    tokenCancel_->cancel();
    if (listenThread_.joinable()) {
        listenThread_.join();
    }
    if (tokenThread_.joinable()) {
        tokenThread_.join();
    }
}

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
            waiting->setPasteError("Could not open the browser");
        }
        return;
    }
    waiting->setListening(true);
    waiting->show();
    http::CallbackOptions options;
    options.port = target.port;
    options.path = target.path;
    options.state = state_;
    listenThread_ = std::thread([this, options, cancel = listenCancel_] {
        http::CallbackResult result = http::listenForCallback(
            options, *cancel, [this](int port) { emit workerListening(port); });
        {
            const std::scoped_lock lock(resultsMutex_);
            callbackResult_ = std::move(result);
        }
        emit workerCallbackDone();
    });
}

void OAuth2Login::onListening(int port) {
    if (done_ || dialog_ == nullptr) {
        return;
    }
    const http::CallbackTarget target = http::parseCallbackUrl(request_.resolved.callbackUrl);
    redirectUri_ = request_.resolved.callbackUrl.empty()
                       ? "http://127.0.0.1:" + std::to_string(port) + "/callback"
                       : request_.resolved.callbackUrl;
    dialog_->setStatus(QString("Log in in your browser. Waiting for the reply on "
                               "http://127.0.0.1:%1%2")
                           .arg(port)
                           .arg(QString::fromStdString(target.path)));
    dialog_->setPasteEnabled(true);
    const std::string url = http::authorizationUrl(request_.resolved, redirectUri_, state_,
                                                   http::pkceChallenge(verifier_));
    if (!openUrl(QUrl::fromEncoded(QByteArray::fromStdString(url)))) {
        dialog_->setPasteError("Could not open the browser");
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
    http::TokenRequest tokenRequest;
    tokenRequest.grant = http::TokenGrant::AuthorizationCode;
    tokenRequest.settings = request_.resolved;
    tokenRequest.code = result.code;
    tokenRequest.redirectUri = redirectUri_;
    tokenRequest.codeVerifier = verifier_;
    exchange(std::move(tokenRequest));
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
    listenCancel_->cancel(); // the listener is not needed any more
    http::TokenRequest tokenRequest;
    tokenRequest.grant = http::TokenGrant::AuthorizationCode;
    tokenRequest.settings = request_.resolved;
    tokenRequest.code = *code;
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
    tokenThread_ = std::thread([this, tokenRequest = std::move(tokenRequest),
                                options = request_.options, cancel = tokenCancel_] {
        http::TokenResult result = http::requestToken(tokenRequest, options, *cancel);
        {
            const std::scoped_lock lock(resultsMutex_);
            tokenResult_ = std::move(result);
        }
        emit workerTokenDone();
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
    listenCancel_->cancel();
    tokenCancel_->cancel();
    if (dialog_ != nullptr) {
        dialog_->disconnect(this);
        dialog_->close();
    }
    emit finished(error);
}

} // namespace detail
} // namespace mr::ui
