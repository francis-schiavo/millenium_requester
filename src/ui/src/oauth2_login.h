/// @file
/// Internal: Get New Access Token: the token request of Client Credentials, and the Authorization
/// Code login (listener, browser, waiting dialog, code exchange).
#pragma once

#include "mr/core/model.h"
#include "mr/http/callback_listener.h"
#include "mr/http/client.h"
#include "mr/http/oauth2.h"

#include <QDialog>
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
#include <memory>
#include <string>

class QLabel;
class QLineEdit;
class QPushButton;
class QUrl;

namespace mr::ui {

/// Replaces how the app opens the system browser, process-wide (tests use it so no real browser
/// opens). An empty function restores the default, `QDesktopServices::openUrl`. UI thread.
void setUrlOpener(std::function<bool(const QUrl&)> opener);

/// Opens `url` in the system browser with the opener `setUrlOpener` set; false when it could
/// not. Only `http` and `https` URLs are ever opened: any other scheme returns false without
/// calling the opener. UI thread.
bool openUrl(const QUrl& url);

namespace detail {

/// The refusal for an Auth URL that does not start with `http://` or `https://`.
inline constexpr const char* kAuthUrlNotHttp = "The Auth URL must start with http:// or https://";

/// The message when `openUrl` could not open the system browser (OAuth2 login and the manual).
inline constexpr const char* kBrowserNotOpened = "Could not open the browser";

class TokenBroker;

/// The waiting dialog of an Authorization Code login: what it waits for, a Paste redirect URL
/// field with Use, and Cancel. Closing it in any way (Cancel, the window's close button, Escape)
/// emits `finished`, which ends the login.
class LoginDialog : public QDialog {
    Q_OBJECT
  public:
    /// An empty dialog (status `Starting the login…`, Use disabled).
    explicit LoginDialog(QWidget* parent = nullptr);

    /// Sets the line saying what the dialog waits for (`oauth2LoginStatus`).
    void setStatus(const QString& text);

    /// Shows `message` under the paste field (empty hides it).
    void setPasteError(const QString& message);

    /// Enables or disables the paste field and Use.
    void setPasteEnabled(bool enabled);

    /// Records whether the callback listener runs for this login (for the waiting text and tests).
    void setListening(bool listening);

    /// True while the callback listener runs for this login.
    [[nodiscard]] bool isListening() const;

  signals:
    /// The user pressed Use (or Return in the paste field) with `url`.
    void pasted(QString url);

  private:
    QLabel* status_;
    QLineEdit* paste_;
    QPushButton* use_;
    QLabel* pasteError_;
    bool listening_ = false;
};

/// What Get New Access Token asks for.
struct LoginRequest {
    /// The settings with every variable resolved (the client secret and callback URL too).
    core::OAuth2Settings resolved;
    /// `core::ownerKey` of the item whose auth it is; the token is kept under it.
    std::string owner;
    /// That item for messages: `collection`, `folder "<name>"` or `request`.
    std::string ownerLabel;
    /// The environment active when the button was pressed (`""` for none); the token is kept
    /// under it.
    std::string environment;
    /// Transport options of the token request.
    http::SendOptions options;
};

/// One Get New Access Token, from the press to the kept token.
///
/// Client Credentials: one token request on a worker thread. Authorization Code: makes a PKCE
/// verifier and a `state`, starts `http::listenForCallback` on a worker thread when the callback
/// URL is on this machine (an empty one gets a free port and the redirect URI
/// `http://127.0.0.1:<port>/callback`), then opens the browser (`openUrl`) at the authorization
/// URL and shows the `LoginDialog`; a non-local callback URL starts no listener and the user
/// pastes the redirect URL. The code (from the listener or pasted) is exchanged for a token on a
/// worker thread. The token is kept with `TokenBroker::put` on the UI thread.
///
/// `cancel`, closing the dialog and destroying this object stop the listener and the token
/// request. The worker threads share nothing with this object but a `Workers` state they co-own;
/// the destructor waits at most `kWorkerWaitMs` for them (each normally stops within about
/// 100 ms of a cancel) and otherwise leaves them to end on their own (a DNS lookup that hangs),
/// so closing a tab or quitting never hangs. Nothing here logs or shows the token, the
/// client secret, the code or the verifier.
class OAuth2Login : public QObject {
    Q_OBJECT
  public:
    /// Prepares the login; nothing starts before `start`. `dialogParent` parents the waiting
    /// dialog.
    OAuth2Login(LoginRequest request, std::shared_ptr<TokenBroker> broker, QWidget* dialogParent,
                QObject* parent = nullptr);

    /// Cancels what still runs and waits for the worker threads.
    ~OAuth2Login() override;

    OAuth2Login(const OAuth2Login&) = delete;
    OAuth2Login& operator=(const OAuth2Login&) = delete;
    OAuth2Login(OAuth2Login&&) = delete;
    OAuth2Login& operator=(OAuth2Login&&) = delete;

    /// Starts the token request (Client Credentials) or the login (Authorization Code).
    void start();

    /// Stops the login: the listener and the token request are cancelled, the dialog closes and
    /// `finished` is emitted with no error.
    void cancel();

    /// The waiting dialog while it is open, else nullptr.
    [[nodiscard]] LoginDialog* dialog() const;

    /// True once the callback listener was started for this login (never for a non-local
    /// callback URL or Client Credentials).
    [[nodiscard]] bool listenerStarted() const;

    /// How long the destructor waits for the worker threads before leaving them behind.
    static constexpr int kWorkerWaitMs = 1000;

  signals:
    /// Emitted once: with an empty `error` when the token was kept or the login was cancelled,
    /// else with the message (`Token request failed: ...`, `Login failed: ...`, `Port <port> is in
    /// use; change the Callback URL`, `Login timed out after 5 minutes`, ...).
    void finished(QString error);
    /// Internal: the listener is bound to `port` (emitted on the listener's thread).
    void workerListening(int port);
    /// Internal: the listener returned (emitted on its thread; the result is kept here).
    void workerCallbackDone();
    /// Internal: the token request returned (emitted on its thread; the result is kept here).
    void workerTokenDone();

  private:
    void startLogin();
    void onListening(int port);
    void onCallback(const http::CallbackResult& result);
    void onPasted(const QString& url);
    void exchange(http::TokenRequest tokenRequest);
    void exchangeCode(const std::string& code);
    void onToken(const http::TokenResult& result);
    void finish(const QString& error);

    /// The state the worker threads co-own (cancel tokens, results, the owner to notify).
    struct Workers;

    LoginRequest request_;
    std::shared_ptr<TokenBroker> broker_;
    QPointer<QWidget> dialogParent_;
    QPointer<LoginDialog> dialog_;
    std::string verifier_;
    std::string state_;
    /// The `redirect_uri` sent to the provider; empty until it is known.
    std::string redirectUri_;
    /// True once a code is being exchanged (a late listener result is then ignored).
    bool exchanging_ = false;
    bool done_ = false;
    bool listenerStarted_ = false;
    std::shared_ptr<Workers> workers_;
};

} // namespace detail
} // namespace mr::ui
