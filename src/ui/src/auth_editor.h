/// @file
/// Internal: the auth settings widget shared by the request's Auth tab and the Properties dialog.
#pragma once

#include "inherit_info.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/core/oauth2.h"
#include "mr/http/client.h"
#include "variable_highlight.h"

#include <QPointer>
#include <QWidget>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;

namespace mr::ui {

namespace detail {
class OAuth2Login;
class TokenBroker;
} // namespace detail

/// What the OAuth 2.0 token line of an `AuthEditor` acts on and resolves with.
struct TokenSupport {
    /// The tokens of the collection (or of the scratch tabs); null hides the token line.
    std::shared_ptr<detail::TokenBroker> broker;
    /// `core::ownerKey` of the item the editor edits (used when its own auth is OAuth 2.0; an
    /// inherited OAuth 2.0 auth acts on `InheritedSettings::authOwner`).
    std::string owner;
    /// That item for messages: `collection`, `folder "<name>"` or `request`.
    std::string ownerLabel;
    /// The active environment's slug (`""` for none), read at each use.
    std::function<std::string()> environment;
    /// The variables Get New Access Token resolves the settings with, read when it is pressed.
    std::function<core::VariableScopes()> scopes;
    /// The transport options of the token request, read when it is pressed.
    std::function<http::SendOptions()> options;
    /// Secret variables declared without a value on this machine (for the refusal wording).
    std::function<std::vector<std::string>()> secretNames;
};

/// Kind selector (Inherit, No auth, Basic, Bearer token, API key, OAuth 2.0) and the fields of
/// the chosen kind. Secret fields are masked until "Show" is ticked (the client secret has its
/// own). With Inherit chosen a read-only line says what is inherited and from where.
///
/// With token support (`setTokenSupport`), an OAuth 2.0 auth, its own or inherited, shows the
/// token line: the state of the owner's token in the active environment (`tokenStatusText`,
/// never the token), Get New Access Token (Cancel while it runs) and Clear Token. It updates when
/// the tokens change, in `refreshVariables` (the environment may have changed), 300 ms after an
/// edit and every 30 s while shown; a stored token that Send would not use (fetched with other
/// settings, or settings that do not resolve) shows as `No token`. An error shows there in red
/// until the next press or edit. Changing the kind or the grant cancels a Get New Access Token in
/// progress.
class AuthEditor : public QWidget {
    Q_OBJECT
  public:
    /// `allowInherit` is false for the collection, which has nothing above it to inherit from.
    explicit AuthEditor(bool allowInherit = true, QWidget* parent = nullptr);

    /// Stops a Get New Access Token in progress (its worker threads end first).
    ~AuthEditor() override;

    AuthEditor(const AuthEditor&) = delete;
    AuthEditor& operator=(const AuthEditor&) = delete;
    AuthEditor(AuthEditor&&) = delete;
    AuthEditor& operator=(AuthEditor&&) = delete;

    /// Shows `auth` without emitting `changed`.
    void setAuth(const core::Auth& auth);

    /// The auth as edited; only the fields of the chosen kind are filled.
    [[nodiscard]] core::Auth auth() const;

    /// Sets what Inherit resolves to (`authSource` names the folder or collection providing it)
    /// and refreshes the read-only line. Does not emit `changed`.
    void setInherited(const InheritedSettings& inherited);

    /// The text of the read-only inherit line.
    [[nodiscard]] QString inheritText() const;

    /// Colours, explains and completes the `{{variables}}` of the username, password, token, API
    /// key name, API key value and OAuth 2.0 text fields (see `attachVariableSupport`); while a
    /// secret field is hidden every value it shows is masked.
    void setVariableSupport(const VariableLookup& lookup, const VariableLister& lister);

    /// Recomputes the variable colours (after the variables changed) and the token line.
    void refreshVariables();

    /// Sets what the token line acts on; an empty broker hides it. A login in progress goes on
    /// with what it started with.
    void setTokenSupport(TokenSupport support);

  signals:
    /// The user changed the kind or a field.
    void changed();

  private:
    /// The OAuth 2.0 settings and owner the token line acts on.
    struct TokenTarget {
        bool applies = false;
        core::OAuth2Settings settings;
        std::string owner;
        std::string ownerLabel;
    };

    void showKind();
    void updateInheritLine();
    void setRowVisible(QWidget* field, bool visible);
    [[nodiscard]] TokenTarget tokenTarget() const;
    void updateTokenLine();
    void onGetToken();
    void onClearToken();
    /// Stops a Get New Access Token in progress (no error is shown).
    void cancelLogin();

    QFormLayout* form_;
    QComboBox* kind_;
    QLabel* inheritLine_;
    QLineEdit* username_;
    QLineEdit* password_;
    QLineEdit* token_;
    QLineEdit* keyName_;
    QLineEdit* keyValue_;
    QComboBox* keyIn_;
    QCheckBox* show_;
    QComboBox* oauth2Grant_;
    QLineEdit* oauth2AuthUrl_;
    QLineEdit* oauth2TokenUrl_;
    QLineEdit* oauth2ClientId_;
    QLineEdit* oauth2ClientSecret_;
    /// The client secret with its own Show (the row's field).
    QWidget* oauth2SecretRow_;
    QCheckBox* oauth2ShowSecret_;
    QLineEdit* oauth2Scope_;
    QLineEdit* oauth2CallbackUrl_;
    QComboBox* oauth2ClientAuth_;
    /// The token line (the row's field): status, Get New Access Token, Clear Token.
    QWidget* tokenRow_;
    QLabel* tokenStatus_;
    QPushButton* getToken_;
    QPushButton* clearToken_;
    QTimer* tokenTimer_;
    /// Recomputes the token line shortly after the last edit.
    QTimer* tokenEditTimer_;
    /// The last error of the token line, shown until the next press or edit.
    QString tokenError_;
    TokenSupport support_;
    QMetaObject::Connection brokerConnection_;
    QPointer<detail::OAuth2Login> login_;
    InheritedSettings inherited_;
};

/// The token line's text for `token` (`No token`, `Expires in <n> min`, `Expires in <n> s`,
/// `No expiry`, or when it is no longer valid `Expired; Send will refresh it` (it has a refresh
/// token), `Expired; Send will fetch a new one` (Client Credentials) or `Expired; get a new
/// one`). Never shows the token.
QString tokenStatusText(const std::optional<core::OAuth2Token>& token, core::OAuth2Grant grant,
                        std::chrono::system_clock::time_point now);

/// The label of an auth kind as the kind selector shows it ("Bearer token").
QString authKindLabel(core::AuthKind kind);

} // namespace mr::ui
