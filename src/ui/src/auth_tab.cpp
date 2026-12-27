#include "auth_editor.h"
#include "inherit_info.h"
#include "manual_window.h"
#include "mr/core/model.h"
#include "mr/core/oauth2.h"
#include "mr/core/url.h"
#include "mr/core/variables.h"
#include "oauth2_login.h"
#include "send_pipeline.h"
#include "token_broker.h"
#include "variable_completer.h"
#include "variable_highlight.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QString>
#include <QTimer>
#include <QVBoxLayout>
#include <array>
#include <chrono>
#include <optional>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

constexpr std::array<core::AuthKind, 6> kKinds = {core::AuthKind::Inherit, core::AuthKind::None,
                                                  core::AuthKind::Basic,   core::AuthKind::Bearer,
                                                  core::AuthKind::ApiKey,  core::AuthKind::OAuth2};

QLineEdit* makeField(const QString& objectName, bool secret) {
    auto* edit = new QLineEdit;
    edit->setObjectName(objectName);
    if (secret) {
        edit->setEchoMode(QLineEdit::Password);
    }
    return edit;
}

/// How often the token line is recomputed while shown.
constexpr int kTokenRefreshMs = 30 * 1000;

/// How long after an edit the token line is recomputed.
constexpr int kTokenEditDelayMs = 300;

constexpr const char* kGetTokenText = "Get New Access Token";

} // namespace

QString tokenStatusText(const std::optional<core::OAuth2Token>& token, core::OAuth2Grant grant,
                        std::chrono::system_clock::time_point now) {
    if (!token) {
        return "No token";
    }
    if (!core::isTokenValid(*token, now)) {
        if (!token->refreshToken.empty()) {
            return "Expired; Send will refresh it";
        }
        return grant == core::OAuth2Grant::ClientCredentials ? "Expired; Send will fetch a new one"
                                                             : "Expired; get a new one";
    }
    if (!token->expiresAt) {
        return "No expiry";
    }
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(*token->expiresAt - now);
    if (left.count() < 60) {
        return QString("Expires in %1 s").arg(left.count());
    }
    return QString("Expires in %1 min").arg((left.count() + 59) / 60);
}

QString authKindLabel(core::AuthKind kind) {
    switch (kind) {
    case core::AuthKind::Inherit:
        return "Inherit";
    case core::AuthKind::None:
        return "No auth";
    case core::AuthKind::Basic:
        return "Basic";
    case core::AuthKind::Bearer:
        return "Bearer token";
    case core::AuthKind::ApiKey:
        return "API key";
    case core::AuthKind::OAuth2:
        return "OAuth 2.0";
    }
    return {};
}

AuthEditor::AuthEditor(bool allowInherit, QWidget* parent)
    : QWidget(parent), form_(new QFormLayout), kind_(new QComboBox), inheritLine_(new QLabel),
      username_(makeField("authUsername", false)), password_(makeField("authPassword", true)),
      token_(makeField("authToken", true)), keyName_(makeField("authKeyName", false)),
      keyValue_(makeField("authKeyValue", true)), keyIn_(new QComboBox),
      show_(new QCheckBox("Show")), oauth2Grant_(new QComboBox),
      oauth2AuthUrl_(makeField("oauth2AuthUrl", false)),
      oauth2TokenUrl_(makeField("oauth2TokenUrl", false)),
      oauth2ClientId_(makeField("oauth2ClientId", false)),
      oauth2ClientSecret_(makeField("oauth2ClientSecret", true)), oauth2SecretRow_(new QWidget),
      oauth2ShowSecret_(new QCheckBox("Show")), oauth2Scope_(makeField("oauth2Scope", false)),
      oauth2CallbackUrl_(makeField("oauth2CallbackUrl", false)), oauth2ClientAuth_(new QComboBox),
      tokenRow_(new QWidget), tokenStatus_(new QLabel), getToken_(new QPushButton(kGetTokenText)),
      clearToken_(new QPushButton("Clear Token")), tokenTimer_(new QTimer(this)),
      tokenEditTimer_(new QTimer(this)) {
    setHelpTopic(this, QStringLiteral("05-auth.md"));
    kind_->setObjectName("authKind");
    for (const core::AuthKind kind : kKinds) {
        if (kind != core::AuthKind::Inherit || allowInherit) {
            kind_->addItem(authKindLabel(kind), static_cast<int>(kind));
        }
    }
    inheritLine_->setObjectName("authInheritLine");
    inheritLine_->setEnabled(false); // greyed, read-only
    keyIn_->setObjectName("authKeyIn");
    keyIn_->addItem("Header", static_cast<int>(core::ApiKeyIn::Header));
    keyIn_->addItem("Query parameter", static_cast<int>(core::ApiKeyIn::Query));
    show_->setObjectName("authShowSecrets");
    oauth2Grant_->setObjectName("oauth2Grant");
    oauth2Grant_->addItem("Client Credentials",
                          static_cast<int>(core::OAuth2Grant::ClientCredentials));
    oauth2Grant_->addItem("Authorization Code (PKCE)",
                          static_cast<int>(core::OAuth2Grant::AuthorizationCode));
    oauth2CallbackUrl_->setPlaceholderText("http://127.0.0.1:<random port>/callback");
    oauth2ShowSecret_->setObjectName("oauth2ShowSecret");
    auto* secretLayout = new QHBoxLayout(oauth2SecretRow_);
    secretLayout->setContentsMargins(0, 0, 0, 0);
    secretLayout->addWidget(oauth2ClientSecret_, 1);
    secretLayout->addWidget(oauth2ShowSecret_);
    oauth2ClientAuth_->setObjectName("oauth2ClientAuth");
    oauth2ClientAuth_->addItem("Send as Basic Auth header",
                               static_cast<int>(core::OAuth2ClientAuth::Basic));
    oauth2ClientAuth_->addItem("Send in body", static_cast<int>(core::OAuth2ClientAuth::Body));
    tokenStatus_->setObjectName("oauth2TokenStatus");
    tokenStatus_->setWordWrap(true);
    getToken_->setObjectName("oauth2GetToken");
    clearToken_->setObjectName("oauth2ClearToken");
    auto* tokenLayout = new QHBoxLayout(tokenRow_);
    tokenLayout->setContentsMargins(0, 0, 0, 0);
    tokenLayout->addWidget(tokenStatus_, 1);
    tokenLayout->addWidget(getToken_);
    tokenLayout->addWidget(clearToken_);
    tokenTimer_->setInterval(kTokenRefreshMs);

    form_->addRow("Type:", kind_);
    form_->addRow(inheritLine_);
    form_->addRow("Username:", username_);
    form_->addRow("Password:", password_);
    form_->addRow("Token:", token_);
    form_->addRow("Key name:", keyName_);
    form_->addRow("Key value:", keyValue_);
    form_->addRow("Add to:", keyIn_);
    form_->addRow(QString(), show_);
    form_->addRow("Grant type:", oauth2Grant_);
    form_->addRow("Auth URL:", oauth2AuthUrl_);
    form_->addRow("Token URL:", oauth2TokenUrl_);
    form_->addRow("Client ID:", oauth2ClientId_);
    form_->addRow("Client Secret:", oauth2SecretRow_);
    form_->addRow("Scope:", oauth2Scope_);
    form_->addRow("Callback URL:", oauth2CallbackUrl_);
    form_->addRow("Client auth:", oauth2ClientAuth_);
    form_->addRow("Token:", tokenRow_);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form_);
    layout->addStretch(1);

    connect(kind_, &QComboBox::currentIndexChanged, this, [this] {
        cancelLogin(); // what it was started for is not what is edited any more
        showKind();
        emit changed();
    });
    // Picking the entry that is already shown changes no index but is still the user's choice.
    connect(kind_, &QComboBox::activated, this, &AuthEditor::changed);
    connect(show_, &QCheckBox::toggled, this, [this](bool on) {
        for (QLineEdit* edit : {password_, token_, keyValue_}) {
            edit->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
        }
    });
    for (QLineEdit* edit : {username_, password_, token_, keyName_, keyValue_}) {
        connect(edit, &QLineEdit::textEdited, this, &AuthEditor::changed);
    }
    connect(keyIn_, &QComboBox::currentIndexChanged, this, &AuthEditor::changed);
    connect(oauth2ShowSecret_, &QCheckBox::toggled, this, [this](bool on) {
        oauth2ClientSecret_->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
    });
    for (QLineEdit* edit : {oauth2AuthUrl_, oauth2TokenUrl_, oauth2ClientId_, oauth2ClientSecret_,
                            oauth2Scope_, oauth2CallbackUrl_}) {
        connect(edit, &QLineEdit::textEdited, this, &AuthEditor::changed);
    }
    connect(oauth2Grant_, &QComboBox::currentIndexChanged, this, [this] {
        cancelLogin();
        showKind();
        emit changed();
    });
    connect(oauth2ClientAuth_, &QComboBox::currentIndexChanged, this, &AuthEditor::changed);
    // Any edit by the user is the next action: an old error of the token line goes, and the
    // line is recomputed (debounced) since the stored token may no longer match the settings.
    tokenEditTimer_->setSingleShot(true);
    tokenEditTimer_->setInterval(kTokenEditDelayMs);
    connect(tokenEditTimer_, &QTimer::timeout, this, &AuthEditor::updateTokenLine);
    connect(this, &AuthEditor::changed, this, [this] {
        if (!tokenError_.isEmpty()) {
            tokenError_.clear();
            updateTokenLine();
        }
        tokenEditTimer_->start();
    });
    connect(getToken_, &QPushButton::clicked, this, &AuthEditor::onGetToken);
    connect(clearToken_, &QPushButton::clicked, this, &AuthEditor::onClearToken);
    connect(tokenTimer_, &QTimer::timeout, this, [this] {
        if (isVisible()) {
            updateTokenLine();
        }
    });
    showKind();
}

AuthEditor::~AuthEditor() = default;

void AuthEditor::setRowVisible(QWidget* field, bool visible) {
    form_->setRowVisible(field, visible);
}

void AuthEditor::showKind() {
    const core::AuthKind kind = auth().kind;
    setRowVisible(inheritLine_, kind == core::AuthKind::Inherit);
    setRowVisible(username_, kind == core::AuthKind::Basic);
    setRowVisible(password_, kind == core::AuthKind::Basic);
    setRowVisible(token_, kind == core::AuthKind::Bearer);
    setRowVisible(keyName_, kind == core::AuthKind::ApiKey);
    setRowVisible(keyValue_, kind == core::AuthKind::ApiKey);
    setRowVisible(keyIn_, kind == core::AuthKind::ApiKey);
    const bool secrets = kind == core::AuthKind::Basic || kind == core::AuthKind::Bearer ||
                         kind == core::AuthKind::ApiKey;
    setRowVisible(show_, secrets);
    const bool oauth2 = kind == core::AuthKind::OAuth2;
    const bool code = static_cast<core::OAuth2Grant>(oauth2Grant_->currentData().toInt()) ==
                      core::OAuth2Grant::AuthorizationCode;
    for (QWidget* field :
         {static_cast<QWidget*>(oauth2Grant_), static_cast<QWidget*>(oauth2TokenUrl_),
          static_cast<QWidget*>(oauth2ClientId_), oauth2SecretRow_,
          static_cast<QWidget*>(oauth2Scope_), static_cast<QWidget*>(oauth2ClientAuth_)}) {
        setRowVisible(field, oauth2);
    }
    setRowVisible(oauth2AuthUrl_, oauth2 && code);
    setRowVisible(oauth2CallbackUrl_, oauth2 && code);
    updateTokenLine();
}

void AuthEditor::setAuth(const core::Auth& value) {
    const QSignalBlocker blocker(this); // every child signal only feeds `changed`
    const int index = kind_->findData(static_cast<int>(value.kind));
    kind_->setCurrentIndex(index >= 0 ? index : 0);
    keyIn_->setCurrentIndex(keyIn_->findData(static_cast<int>(value.in)));
    username_->setText(QString::fromStdString(value.username));
    password_->setText(QString::fromStdString(value.password));
    token_->setText(QString::fromStdString(value.token));
    keyName_->setText(QString::fromStdString(value.keyName));
    keyValue_->setText(QString::fromStdString(value.keyValue));
    const core::OAuth2Settings& o = value.oauth2;
    oauth2Grant_->setCurrentIndex(oauth2Grant_->findData(static_cast<int>(o.grant)));
    oauth2AuthUrl_->setText(QString::fromStdString(o.authUrl));
    oauth2TokenUrl_->setText(QString::fromStdString(o.tokenUrl));
    oauth2ClientId_->setText(QString::fromStdString(o.clientId));
    oauth2ClientSecret_->setText(QString::fromStdString(o.clientSecret));
    oauth2Scope_->setText(QString::fromStdString(o.scope));
    oauth2CallbackUrl_->setText(QString::fromStdString(o.callbackUrl));
    oauth2ClientAuth_->setCurrentIndex(oauth2ClientAuth_->findData(static_cast<int>(o.clientAuth)));
    tokenError_.clear();
    showKind();
}

core::Auth AuthEditor::auth() const {
    core::Auth result;
    result.kind = static_cast<core::AuthKind>(kind_->currentData().toInt());
    switch (result.kind) {
    case core::AuthKind::Basic:
        result.username = username_->text().toStdString();
        result.password = password_->text().toStdString();
        break;
    case core::AuthKind::Bearer:
        result.token = token_->text().toStdString();
        break;
    case core::AuthKind::ApiKey:
        result.keyName = keyName_->text().toStdString();
        result.keyValue = keyValue_->text().toStdString();
        result.in = static_cast<core::ApiKeyIn>(keyIn_->currentData().toInt());
        break;
    case core::AuthKind::OAuth2:
        result.oauth2.grant = static_cast<core::OAuth2Grant>(oauth2Grant_->currentData().toInt());
        result.oauth2.authUrl = oauth2AuthUrl_->text().toStdString();
        result.oauth2.tokenUrl = oauth2TokenUrl_->text().toStdString();
        result.oauth2.clientId = oauth2ClientId_->text().toStdString();
        result.oauth2.clientSecret = oauth2ClientSecret_->text().toStdString();
        result.oauth2.scope = oauth2Scope_->text().toStdString();
        result.oauth2.callbackUrl = oauth2CallbackUrl_->text().toStdString();
        result.oauth2.clientAuth =
            static_cast<core::OAuth2ClientAuth>(oauth2ClientAuth_->currentData().toInt());
        break;
    case core::AuthKind::Inherit:
    case core::AuthKind::None:
        break;
    }
    return result;
}

void AuthEditor::setInherited(const InheritedSettings& inherited) {
    inherited_ = inherited;
    updateInheritLine();
    updateTokenLine();
}

QString AuthEditor::inheritText() const { return inheritLine_->text(); }

void AuthEditor::setVariableSupport(const VariableLookup& lookup, const VariableLister& lister) {
    for (QLineEdit* edit : {username_, password_, token_, keyName_, keyValue_}) {
        attachVariableSupport(edit, lookup, lister);
    }
    // Send and Get New Access Token refuse functions in the OAuth 2.0 fields: marked as errors.
    for (QLineEdit* edit : {oauth2AuthUrl_, oauth2TokenUrl_, oauth2ClientId_, oauth2ClientSecret_,
                            oauth2Scope_, oauth2CallbackUrl_}) {
        attachVariableSupport(edit, lookup, lister)->setFunctionUse(FunctionUse::Refused);
    }
}

void AuthEditor::refreshVariables() {
    for (UrlVariableHighlighter* highlighter : findChildren<UrlVariableHighlighter*>()) {
        highlighter->refresh();
    }
    updateTokenLine(); // the active environment may have changed
}

void AuthEditor::setTokenSupport(TokenSupport support) {
    disconnect(brokerConnection_);
    support_ = std::move(support);
    if (support_.broker != nullptr) {
        brokerConnection_ = connect(support_.broker.get(), &detail::TokenBroker::tokensChanged,
                                    this, &AuthEditor::updateTokenLine);
    }
    updateTokenLine();
}

AuthEditor::TokenTarget AuthEditor::tokenTarget() const {
    const core::AuthKind kind = static_cast<core::AuthKind>(kind_->currentData().toInt());
    if (kind == core::AuthKind::OAuth2) {
        return {.applies = true,
                .settings = auth().oauth2,
                .owner = support_.owner,
                .ownerLabel = support_.ownerLabel};
    }
    if (kind == core::AuthKind::Inherit && inherited_.auth.kind == core::AuthKind::OAuth2 &&
        !inherited_.authSource.isEmpty()) {
        return {.applies = true,
                .settings = inherited_.auth.oauth2,
                .owner = inherited_.authOwner,
                .ownerLabel = inherited_.authOwnerLabel};
    }
    return {};
}

void AuthEditor::updateTokenLine() {
    const TokenTarget target = tokenTarget();
    const bool shown = target.applies && support_.broker != nullptr;
    setRowVisible(tokenRow_, shown);
    if (!shown) {
        tokenTimer_->stop();
        return;
    }
    if (!tokenTimer_->isActive()) {
        tokenTimer_->start();
    }
    getToken_->setText(login_ != nullptr ? QString("Cancel") : QString(kGetTokenText));
    if (!tokenError_.isEmpty()) {
        tokenStatus_->setStyleSheet("color: #c00000;");
        tokenStatus_->setText(tokenError_);
        return;
    }
    tokenStatus_->setStyleSheet(QString());
    const std::string environment = support_.environment ? support_.environment() : std::string();
    std::optional<core::OAuth2Token> token = support_.broker->stored(target.owner, environment);
    if (token) {
        // What Send does: a token fetched with other settings (or settings that do not resolve
        // now) is not used, so it counts as none. The client secret does not matter here.
        const core::VariableScopes scopes =
            support_.scopes ? support_.scopes() : core::VariableScopes{};
        const detail::ResolvedOAuth2 resolved =
            detail::resolveOAuth2(target.settings, scopes, {}, false);
        if (!resolved.refusal.isEmpty() || !core::tokenMatches(*token, resolved.settings)) {
            token.reset();
        }
    }
    tokenStatus_->setText(
        tokenStatusText(token, target.settings.grant, std::chrono::system_clock::now()));
}

void AuthEditor::onGetToken() {
    if (login_ != nullptr) {
        login_->cancel();
        return;
    }
    tokenError_.clear();
    const TokenTarget target = tokenTarget();
    if (!target.applies || support_.broker == nullptr) {
        updateTokenLine();
        return;
    }
    const core::VariableScopes scopes =
        support_.scopes ? support_.scopes() : core::VariableScopes{};
    const std::vector<std::string> secrets =
        support_.secretNames ? support_.secretNames() : std::vector<std::string>{};
    detail::ResolvedOAuth2 resolved = detail::resolveOAuth2(target.settings, scopes, secrets, true);
    if (!resolved.refusal.isEmpty()) {
        tokenError_ = resolved.refusal;
    } else if (resolved.settings.tokenUrl.empty()) {
        tokenError_ = "Set the Token URL first";
    } else if (resolved.settings.grant == core::OAuth2Grant::AuthorizationCode &&
               resolved.settings.authUrl.empty()) {
        tokenError_ = "Set the Auth URL first";
    } else if (resolved.settings.grant == core::OAuth2Grant::AuthorizationCode &&
               !core::isHttpUrl(resolved.settings.authUrl)) {
        tokenError_ = detail::kAuthUrlNotHttp; // never a file, a share or a protocol handler
    }
    if (!tokenError_.isEmpty()) {
        updateTokenLine();
        return;
    }
    detail::LoginRequest request;
    request.resolved = std::move(resolved.settings);
    request.owner = target.owner;
    request.ownerLabel = target.ownerLabel;
    request.environment = support_.environment ? support_.environment() : std::string();
    request.options = support_.options ? support_.options() : http::SendOptions{};
    auto* login = new detail::OAuth2Login(std::move(request), support_.broker, window(), this);
    login_ = login;
    connect(login, &detail::OAuth2Login::finished, this, [this, login](const QString& error) {
        if (login_ == login) {
            login_ = nullptr;
            tokenError_ = error;
            updateTokenLine();
        }
        login->deleteLater();
    });
    updateTokenLine();
    login->start();
}

void AuthEditor::cancelLogin() {
    if (login_ != nullptr) {
        login_->cancel();
    }
}

void AuthEditor::onClearToken() {
    tokenError_.clear();
    const TokenTarget target = tokenTarget();
    if (target.applies && support_.broker != nullptr) {
        const std::string environment =
            support_.environment ? support_.environment() : std::string();
        support_.broker->clear(target.owner, environment);
    }
    updateTokenLine();
}

void AuthEditor::updateInheritLine() {
    if (inherited_.authSource.isEmpty()) {
        inheritLine_->setText("Nothing to inherit: no auth");
        return;
    }
    inheritLine_->setText(QString("Using %1 from %2")
                              .arg(authKindLabel(inherited_.auth.kind), inherited_.authSource));
}

} // namespace mr::ui
