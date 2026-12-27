// The OAuth 2.0 form of the auth editor, the token line (Get New Access Token, Clear Token) and
// the Authorization Code login with its waiting dialog.
#include "auth_editor.h"
#include "collection_wiring.h"
#include "mr/core/oauth2.h"
#include "mr/core/url.h"
#include "mr/http/client.h"
#include "mr/http/oauth2.h"
#include "mr/storage/store.h"
#include "mr/storage/tokens.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/runner_window.h"
#include "oauth2_login.h"
#include "token_broker.h"
#include "variable_highlight.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolTip>
#include <QTreeWidget>
#include <QUrl>
#include <QUrlQuery>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <string>
#include <test_server.h>
#include <thread>
#include <vector>

namespace {

namespace core = mr::core;
namespace http = mr::http;
using mr::ui::AppPaths;
using mr::ui::AuthEditor;
using mr::ui::CollectionSession;
using mr::ui::CollectionWiring;
using mr::ui::MainWindow;
using mr::ui::PropertiesDialog;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::detail::LoginDialog;
using Clock = std::chrono::system_clock;

constexpr int kAuthTab = 3;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

QString readAll(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

/// The value of form field `name` in an `application/x-www-form-urlencoded` body.
std::string formValue(const std::string& body, const std::string& name) {
    const QUrlQuery query(QString::fromStdString(body));
    return query.queryItemValue(QString::fromStdString(name), QUrl::FullyDecoded).toStdString();
}

/// The open login dialog, or nullptr.
LoginDialog* loginDialog() {
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* d = qobject_cast<LoginDialog*>(w); d != nullptr && d->isVisible()) {
            return d;
        }
    }
    return nullptr;
}

/// Plays the browser: records the URLs the app opens and, when `reply` is set, GETs the
/// `redirect_uri` with the URL's `state` and `code=C1` from a worker thread.
struct FakeBrowser {
    std::mutex mutex;
    std::vector<QUrl> opened;
    std::vector<std::thread> workers;
    std::atomic<int> replies{0};
    bool reply = true;
    /// Replied instead of `code=C1` when set (e.g. `error=access_denied`).
    std::string replyQuery = "code=C1";

    ~FakeBrowser() {
        mr::ui::setUrlOpener({});
        for (std::thread& t : workers) {
            t.join();
        }
    }

    void install() {
        mr::ui::setUrlOpener([this](const QUrl& url) {
            const std::scoped_lock lock(mutex);
            opened.push_back(url);
            if (reply) {
                const QUrlQuery query(url);
                const std::string target =
                    query.queryItemValue("redirect_uri", QUrl::FullyDecoded).toStdString() +
                    "?state=" + query.queryItemValue("state", QUrl::FullyDecoded).toStdString() +
                    "&" + replyQuery;
                workers.emplace_back([this, target] {
                    core::Request request;
                    request.url = target;
                    const http::CancelToken never;
                    const http::SendResult result = http::send(request, http::SendOptions{}, never);
                    if (result.response && result.response->status == 200) {
                        ++replies;
                    }
                });
            }
            return true;
        });
    }

    [[nodiscard]] std::vector<QUrl> urls() {
        const std::scoped_lock lock(mutex);
        return opened;
    }
};

/// A token endpoint (`POST /token`).
struct Endpoint {
    std::atomic<int> hits{0};
    std::atomic<int> delayMs{0};
    std::mutex mutex;
    std::string lastBody;

    void attach(TestServer& server) {
        server.server().Post(
            "/token", [this, &server](const httplib::Request& req, httplib::Response& res) {
                ++hits;
                if (const int ms = delayMs.load(); ms > 0) {
                    server.sleepInterruptibly(std::chrono::milliseconds(ms));
                }
                {
                    const std::scoped_lock lock(mutex);
                    lastBody = req.body;
                }
                res.set_content(R"({"access_token":"T1","token_type":"Bearer","expires_in":3600})",
                                "application/json");
            });
    }

    [[nodiscard]] std::string body() {
        const std::scoped_lock lock(mutex);
        return lastBody;
    }
};

class OAuth2Ui : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
        dir = tmp.path() + "/pets";
        endpoint.attach(server);
    }

    void TearDown() override {
        if (LoginDialog* d = loginDialog()) {
            d->reject();
        }
    }

    [[nodiscard]] core::OAuth2Settings clientCredentials() const {
        core::OAuth2Settings s;
        s.grant = core::OAuth2Grant::ClientCredentials;
        s.tokenUrl = server.url("/token");
        s.clientId = "app";
        s.clientSecret = "s3cret";
        return s;
    }

    [[nodiscard]] core::OAuth2Settings authorizationCode() const {
        core::OAuth2Settings s = clientCredentials();
        s.grant = core::OAuth2Grant::AuthorizationCode;
        s.authUrl = server.url("/auth");
        return s;
    }

    static core::Auth oauth2(const core::OAuth2Settings& s) {
        core::Auth a;
        a.kind = core::AuthKind::OAuth2;
        a.oauth2 = s;
        return a;
    }

    /// Writes "Pets API" with folder "Pets" (auth `folderAuth`) holding request "a" (auth
    /// `requestAuth`), opens it and the request's Auth tab.
    void open(const core::Auth& folderAuth, const core::Auth& requestAuth,
              const std::function<void(core::Collection&)>& edit = {}) {
        core::Collection c;
        c.name = "Pets API";
        const auto folder = core::addFolder(c, {}, "Pets");
        ASSERT_TRUE(folder.has_value());
        pets = *folder;
        c.root.folders.back().auth = folderAuth;
        core::Request request;
        request.url = server.url("/api");
        request.auth = requestAuth;
        const auto path = core::addRequest(c, *folder, "a", request);
        ASSERT_TRUE(path.has_value());
        requestPath = *path;
        if (edit) {
            edit(c);
        }
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
        ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), c).ok);
        session = window->openCollection(dir);
        ASSERT_NE(session, nullptr);
        const core::RequestItem* item = core::findRequest(session->collection(), requestPath);
        ASSERT_NE(item, nullptr);
        editor = tabs->openItem(CollectionWiring::key(dir), requestPath, *item);
        ASSERT_NE(editor, nullptr);
        auto* parts = editor->findChild<QTabWidget*>("requestPartTabs");
        ASSERT_NE(parts, nullptr);
        parts->setCurrentIndex(kAuthTab);
        QApplication::processEvents();
    }

    [[nodiscard]] QString status() const {
        auto* label = editor->findChild<QLabel*>("oauth2TokenStatus");
        return label != nullptr ? label->text() : QString("<no label>");
    }

    [[nodiscard]] QPushButton* button(const char* name) const {
        return editor->findChild<QPushButton*>(name);
    }

    ::testing::AssertionResult statusBecomes(const QString& text, int timeoutMs = 5000) {
        return waitFor([&] { return status() == text; }, [&] { return status(); }, timeoutMs);
    }

    [[nodiscard]] core::OAuth2Token storedToken(const std::string& owner,
                                                const std::string& environment) const {
        core::OAuth2Token t;
        t.owner = owner;
        t.environment = environment;
        t.grant = core::OAuth2Grant::ClientCredentials;
        t.tokenUrl = server.url("/token");
        t.clientId = "app";
        t.accessToken = "STORED";
        t.expiresAt =
            std::chrono::time_point_cast<Clock::duration>(Clock::now() + std::chrono::hours(1));
        return t;
    }

    [[nodiscard]] QString tokensFile() const { return dir + "/tokens.local.yaml"; }

    TestServer server;
    Endpoint endpoint;
    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionSession* session = nullptr;
    RequestEditor* editor = nullptr;
    QString dir;
    core::ItemPath pets;
    core::ItemPath requestPath;
};

/// Sends a tooltip request at point `pos` of `target` and returns the tooltip shown.
QString hoverTip(QWidget* target, const QPoint& pos) {
    const QPoint global = target->mapToGlobal(pos);
    QToolTip::showText(global, "stale");
    QHelpEvent event(QEvent::ToolTip, pos, global);
    QCoreApplication::sendEvent(target, &event);
    const QString text = QToolTip::isVisible() ? QToolTip::text() : QString();
    return text == "stale" ? QString() : text;
}

} // namespace

TEST(OAuth2UiForm, FieldsPerGrant) {
    AuthEditor editor;
    editor.show();
    QSignalSpy changed(&editor, &AuthEditor::changed);
    FIND(kind, QComboBox, editor, "authKind");
    kind->setCurrentIndex(kind->findText("OAuth 2.0"));
    ASSERT_EQ(kind->currentText(), "OAuth 2.0");
    EXPECT_EQ(kind->itemText(kind->currentIndex() - 1), "API key");
    FIND(grant, QComboBox, editor, "oauth2Grant");
    FIND(authUrl, QLineEdit, editor, "oauth2AuthUrl");
    FIND(tokenUrl, QLineEdit, editor, "oauth2TokenUrl");
    FIND(clientId, QLineEdit, editor, "oauth2ClientId");
    FIND(secret, QLineEdit, editor, "oauth2ClientSecret");
    FIND(scope, QLineEdit, editor, "oauth2Scope");
    FIND(callback, QLineEdit, editor, "oauth2CallbackUrl");
    FIND(clientAuth, QComboBox, editor, "oauth2ClientAuth");
    EXPECT_EQ(grant->itemText(0), "Client Credentials");
    EXPECT_EQ(grant->itemText(1), "Authorization Code (PKCE)");
    EXPECT_EQ(clientAuth->itemText(0), "Send as Basic Auth header");
    EXPECT_EQ(clientAuth->itemText(1), "Send in body");
    EXPECT_EQ(callback->placeholderText(), "http://127.0.0.1:<random port>/callback");
    EXPECT_NE(secret->echoMode(), QLineEdit::Normal);
    EXPECT_TRUE(tokenUrl->isVisible());
    EXPECT_TRUE(secret->isVisible());
    EXPECT_FALSE(authUrl->isVisible());
    EXPECT_FALSE(callback->isVisible());
    // No token support: no token line.
    FIND(statusLabel, QLabel, editor, "oauth2TokenStatus");
    EXPECT_FALSE(statusLabel->isVisible());

    grant->setCurrentIndex(1);
    EXPECT_TRUE(authUrl->isVisible());
    EXPECT_TRUE(callback->isVisible());

    changed.clear();
    QTest::keyClicks(authUrl, "https://id/auth");
    QTest::keyClicks(tokenUrl, "https://id/token");
    QTest::keyClicks(clientId, "app");
    QTest::keyClicks(secret, "s");
    QTest::keyClicks(scope, "openid");
    QTest::keyClicks(callback, "http://127.0.0.1:5555/cb");
    clientAuth->setCurrentIndex(1);
    EXPECT_GE(changed.count(), 7);
    const core::Auth a = editor.auth();
    EXPECT_EQ(a.kind, core::AuthKind::OAuth2);
    EXPECT_EQ(a.oauth2.grant, core::OAuth2Grant::AuthorizationCode);
    EXPECT_EQ(a.oauth2.authUrl, "https://id/auth");
    EXPECT_EQ(a.oauth2.tokenUrl, "https://id/token");
    EXPECT_EQ(a.oauth2.clientId, "app");
    EXPECT_EQ(a.oauth2.clientSecret, "s");
    EXPECT_EQ(a.oauth2.scope, "openid");
    EXPECT_EQ(a.oauth2.callbackUrl, "http://127.0.0.1:5555/cb");
    EXPECT_EQ(a.oauth2.clientAuth, core::OAuth2ClientAuth::Body);

    grant->setCurrentIndex(0);
    EXPECT_FALSE(authUrl->isVisible());
    EXPECT_FALSE(callback->isVisible());

    // setAuth round-trips without emitting `changed`.
    changed.clear();
    editor.setAuth(a);
    EXPECT_EQ(changed.count(), 0);
    EXPECT_EQ(editor.auth(), a);
}

TEST_F(OAuth2Ui, ClientCredentialsGetToken) {
    open(core::noAuth(), oauth2(clientCredentials()));
    QPushButton* get = button("oauth2GetToken");
    ASSERT_NE(get, nullptr);
    EXPECT_TRUE(get->isVisible());
    EXPECT_EQ(get->text(), "Get New Access Token");
    EXPECT_EQ(status(), "No token");
    QTest::mouseClick(get, Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("Expires in 60 min"));
    EXPECT_EQ(get->text(), "Get New Access Token");
    EXPECT_EQ(endpoint.hits.load(), 1);
    EXPECT_EQ(formValue(endpoint.body(), "grant_type"), "client_credentials");
    EXPECT_TRUE(waitForContains([&] { return readAll(tokensFile()); }, "accessToken: T1"));
    EXPECT_TRUE(readAll(tokensFile()).contains("pets/a"));
    EXPECT_FALSE(status().contains("T1"));
}

TEST_F(OAuth2Ui, AuthorizationCodeFlow) {
    FakeBrowser browser;
    browser.install();
    open(core::noAuth(), oauth2(authorizationCode()));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    EXPECT_EQ(button("oauth2GetToken")->text(), "Cancel");
    ASSERT_TRUE(statusBecomes("Expires in 60 min", 10000));
    const std::vector<QUrl> urls = browser.urls();
    ASSERT_EQ(urls.size(), 1U);
    const QUrlQuery query(urls[0]);
    EXPECT_TRUE(urls[0].toString().startsWith(QString::fromStdString(server.url("/auth"))));
    EXPECT_EQ(query.queryItemValue("code_challenge_method"), "S256");
    EXPECT_EQ(query.queryItemValue("response_type"), "code");
    const QString redirect = query.queryItemValue("redirect_uri", QUrl::FullyDecoded);
    EXPECT_TRUE(
        QRegularExpression("^http://127\\.0\\.0\\.1:\\d+/callback$").match(redirect).hasMatch())
        << redirect.toStdString();
    const std::string body = endpoint.body();
    EXPECT_EQ(formValue(body, "grant_type"), "authorization_code");
    EXPECT_EQ(formValue(body, "code"), "C1");
    EXPECT_EQ(formValue(body, "redirect_uri"), redirect.toStdString());
    const std::string verifier = formValue(body, "code_verifier");
    ASSERT_FALSE(verifier.empty());
    EXPECT_EQ(http::pkceChallenge(verifier),
              query.queryItemValue("code_challenge", QUrl::FullyDecoded).toStdString());
    EXPECT_TRUE(
        waitFor([] { return loginDialog() == nullptr; }, [] { return QString("dialog open"); }));
    EXPECT_EQ(browser.replies.load(), 1);
    EXPECT_EQ(button("oauth2GetToken")->text(), "Get New Access Token");
}

TEST_F(OAuth2Ui, PasteRedirectUrl) {
    FakeBrowser browser;
    browser.reply = false;
    browser.install();
    open(core::noAuth(), oauth2(authorizationCode()));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return browser.urls().size() == 1; },
                        [] { return QString("browser not opened"); }));
    LoginDialog* dialog = loginDialog();
    ASSERT_NE(dialog, nullptr);
    EXPECT_EQ(dialog->objectName(), "oauth2LoginDialog");
    FIND(paste, QLineEdit, *dialog, "oauth2PasteUrl");
    FIND(use, QPushButton, *dialog, "oauth2UsePasted");
    EXPECT_EQ(use->text(), "Use");
    const QUrlQuery query(browser.urls()[0]);
    const QString redirect = query.queryItemValue("redirect_uri", QUrl::FullyDecoded);
    const QString state = query.queryItemValue("state", QUrl::FullyDecoded);

    paste->setText(redirect + "?state=wrong&code=C1");
    QTest::mouseClick(use, Qt::LeftButton);
    const auto dialogText = [&] {
        QStringList texts;
        for (const QLabel* label : dialog->findChildren<QLabel*>()) {
            texts << label->text();
        }
        return texts.join("\n");
    };
    EXPECT_TRUE(waitForContains(dialogText, "The pasted URL has no code for this login"));
    EXPECT_EQ(loginDialog(), dialog);
    EXPECT_EQ(endpoint.hits.load(), 0);

    paste->setText(redirect + "?state=" + state + "&code=C1");
    QTest::mouseClick(use, Qt::LeftButton);
    ASSERT_TRUE(statusBecomes("Expires in 60 min", 10000));
    EXPECT_EQ(formValue(endpoint.body(), "code"), "C1");
    EXPECT_TRUE(
        waitFor([] { return loginDialog() == nullptr; }, [] { return QString("dialog open"); }));
}

TEST_F(OAuth2Ui, NonLocalCallbackOnlyPastes) {
    FakeBrowser browser;
    browser.reply = false;
    browser.install();
    core::OAuth2Settings s = authorizationCode();
    s.callbackUrl = "https://app.example.com/cb";
    open(core::noAuth(), oauth2(s));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(waitFor([] { return loginDialog() != nullptr; }, [] { return QString("none"); }));
    LoginDialog* dialog = loginDialog();
    FIND(label, QLabel, *dialog, "oauth2LoginStatus");
    EXPECT_EQ(label->text(),
              "This callback URL is not on this machine; paste the redirect URL after logging in");
    EXPECT_FALSE(dialog->isListening());
    auto* login = editor->findChild<mr::ui::detail::OAuth2Login*>();
    ASSERT_NE(login, nullptr);
    EXPECT_FALSE(login->listenerStarted());
    ASSERT_TRUE(waitFor([&] { return browser.urls().size() == 1; },
                        [] { return QString("browser not opened"); }));
    EXPECT_EQ(QUrlQuery(browser.urls()[0]).queryItemValue("redirect_uri", QUrl::FullyDecoded),
              "https://app.example.com/cb");
    QApplication::processEvents();
    EXPECT_FALSE(dialog->isListening());
}

TEST_F(OAuth2Ui, CancelStopsListener) {
    FakeBrowser browser;
    browser.reply = false;
    browser.install();
    open(core::noAuth(), oauth2(authorizationCode()));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(waitFor([] { return loginDialog() != nullptr; }, [] { return QString("none"); }));
    QPointer<LoginDialog> dialog = loginDialog();
    FIND(label, QLabel, *dialog, "oauth2LoginStatus");
    const QRegularExpression waiting("^Log in in your browser\\. Waiting for the reply on "
                                     "http://127\\.0\\.0\\.1:(\\d+)/callback$");
    ASSERT_TRUE(waitFor([&] { return waiting.match(label->text()).hasMatch(); },
                        [&] { return label->text(); }));
    EXPECT_TRUE(dialog->isListening());
    const int port = waiting.match(label->text()).captured(1).toInt();
    ASSERT_GT(port, 0);
    FIND(box, QDialogButtonBox, *dialog, "");
    QPushButton* cancel = box->button(QDialogButtonBox::Cancel);
    ASSERT_NE(cancel, nullptr);
    QTest::mouseClick(cancel, Qt::LeftButton);
    EXPECT_TRUE(waitFor([&] { return dialog == nullptr || !dialog->isVisible(); },
                        [] { return QString("dialog still open"); }));
    EXPECT_TRUE(waitFor([&] { return button("oauth2GetToken")->text() == "Get New Access Token"; },
                        [&] { return button("oauth2GetToken")->text(); }));
    const auto refused = [port] {
        core::Request request;
        request.url = "http://127.0.0.1:" + std::to_string(port) + "/favicon.ico";
        http::SendOptions options;
        options.timeout = std::chrono::milliseconds(300);
        const http::CancelToken never;
        return !http::send(request, options, never).response.has_value();
    };
    EXPECT_TRUE(waitFor(refused, [] { return QString("port still answers"); }, 1000));
    EXPECT_EQ(status(), "No token");
}

TEST_F(OAuth2Ui, ClearToken) {
    open(core::noAuth(), oauth2(clientCredentials()));
    session->tokens()->put(storedToken(core::ownerKey(requestPath), ""));
    EXPECT_TRUE(statusBecomes("Expires in 60 min"));
    ASSERT_TRUE(waitForContains([&] { return readAll(tokensFile()); }, "STORED"));
    QTest::mouseClick(button("oauth2ClearToken"), Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("No token"));
    EXPECT_FALSE(session->tokens()->stored(core::ownerKey(requestPath), "").has_value());
    EXPECT_TRUE(waitFor([&] { return !readAll(tokensFile()).contains("STORED"); },
                        [&] { return readAll(tokensFile()); }));
}

TEST_F(OAuth2Ui, InheritedLineHasTokenButtons) {
    open(oauth2(clientCredentials()), core::Auth{});
    auto* line = editor->findChild<QLabel*>("authInheritLine");
    ASSERT_NE(line, nullptr);
    EXPECT_TRUE(line->isVisible());
    EXPECT_TRUE(line->text().contains("OAuth 2.0")) << line->text().toStdString();
    auto* label = editor->findChild<QLabel*>("oauth2TokenStatus");
    ASSERT_NE(label, nullptr);
    EXPECT_TRUE(label->isVisible());
    EXPECT_EQ(status(), "No token");
    EXPECT_TRUE(button("oauth2ClearToken")->isVisible());
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("Expires in 60 min"));
    EXPECT_TRUE(session->tokens()->stored("pets", "").has_value());
    EXPECT_FALSE(session->tokens()->stored(core::ownerKey(requestPath), "").has_value());
}

TEST_F(OAuth2Ui, SecretMaskedInPopupAndTooltip) {
    core::OAuth2Settings s = clientCredentials();
    s.clientSecret = "{{client_secret}}";
    open(core::noAuth(), oauth2(s), [](core::Collection& c) {
        c.variables.push_back({.name = "client_secret", .value = "xyz", .secret = false});
    });
    auto* secret = editor->findChild<QLineEdit*>("oauth2ClientSecret");
    ASSERT_NE(secret, nullptr);
    ASSERT_NE(secret->echoMode(), QLineEdit::Normal);
    const QPoint inside(secret->contentsRect().left() + 8, secret->height() / 2);
    const QString tip = hoverTip(secret, inside);
    EXPECT_TRUE(tip.contains("client_secret = ••••••")) << tip.toStdString();
    EXPECT_FALSE(tip.contains("xyz")) << tip.toStdString();

    secret->setFocus();
    secret->end(false);
    QTest::keyClicks(secret, "{{");
    auto* popup = secret->findChild<QTreeWidget*>("variableCompletions");
    ASSERT_TRUE(waitFor([&] { return popup != nullptr && popup->isVisible(); },
                        [] { return QString("no popup"); }));
    QString preview = "missing";
    for (int i = 0; i < popup->topLevelItemCount(); ++i) {
        if (popup->topLevelItem(i)->text(0) == "client_secret") {
            preview = popup->topLevelItem(i)->text(2);
        }
    }
    EXPECT_EQ(preview, "••••••");
    QTest::keyClick(secret, Qt::Key_Escape);

    // Its own Show reveals it.
    auto* show = editor->findChild<QCheckBox*>("oauth2ShowSecret");
    ASSERT_NE(show, nullptr);
    show->setChecked(true);
    EXPECT_EQ(secret->echoMode(), QLineEdit::Normal);
}

TEST_F(OAuth2Ui, EnvironmentSwitchUpdatesStatus) {
    open(core::noAuth(), oauth2(clientCredentials()), [](core::Collection& c) {
        c.environments.push_back({.slug = "dev", .name = "Dev", .variables = {}});
        c.environments.push_back({.slug = "prod", .name = "Prod", .variables = {}});
    });
    ASSERT_TRUE(session->setActiveEnvironment("dev"));
    session->tokens()->put(storedToken(core::ownerKey(requestPath), "dev"));
    EXPECT_TRUE(statusBecomes("Expires in 60 min"));
    ASSERT_TRUE(session->setActiveEnvironment("prod"));
    EXPECT_TRUE(statusBecomes("No token"));
    ASSERT_TRUE(session->setActiveEnvironment("dev"));
    EXPECT_TRUE(statusBecomes("Expires in 60 min"));
}

TEST_F(OAuth2Ui, UnresolvedVariableRefusedInTokenLine) {
    core::OAuth2Settings s = clientCredentials();
    s.tokenUrl = "{{nope}}/token";
    open(core::noAuth(), oauth2(s));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("Unresolved variable: nope"));
    EXPECT_EQ(endpoint.hits.load(), 0);
}

TEST_F(OAuth2Ui, PropertiesDialogUsesCurrentValues) {
    open(oauth2(clientCredentials()), core::Auth{});
    PropertiesDialog dialog(session, pets);
    dialog.setTokenContext([] { return mr::ui::SendContext{}; });
    dialog.show();
    FIND(label, QLabel, dialog, "oauth2TokenStatus");
    EXPECT_TRUE(label->isVisible());
    EXPECT_EQ(label->text(), "No token");
    FIND(clientId, QLineEdit, dialog, "oauth2ClientId");
    clientId->clear();
    QTest::keyClicks(clientId, "edited");
    FIND(get, QPushButton, dialog, "oauth2GetToken");
    QTest::mouseClick(get, Qt::LeftButton);
    EXPECT_TRUE(waitFor([&] { return label->text() == "Expires in 60 min"; },
                        [&] { return label->text(); }));
    const auto token = session->tokens()->stored("pets", "");
    ASSERT_TRUE(token.has_value());
    EXPECT_EQ(token->clientId, "edited");
    // The request that inherits it uses the stored settings until the dialog is applied: the
    // token (fetched with the edited client ID) does not match them yet.
    // A wait that must time out: the line keeps saying so.
    EXPECT_FALSE(waitFor([&] { return status() != "No token"; }, [&] { return status(); }, 400));
    EXPECT_EQ(status(), "No token");
    dialog.accept();
    EXPECT_TRUE(statusBecomes("Expires in 60 min"));
}

TEST_F(OAuth2Ui, QuitDuringLoginStopsListener) {
    FakeBrowser browser;
    browser.reply = false;
    browser.install();
    open(core::noAuth(), oauth2(authorizationCode()));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return browser.urls().size() == 1; },
                        [] { return QString("browser not opened"); }));
    const QString redirect =
        QUrlQuery(browser.urls()[0]).queryItemValue("redirect_uri", QUrl::FullyDecoded);
    const auto started = std::chrono::steady_clock::now();
    window.reset(); // as at quit: the editor, its login and the dialog go
    editor = nullptr;
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(2));
    EXPECT_EQ(loginDialog(), nullptr);
    core::Request request;
    request.url = redirect.toStdString();
    http::SendOptions options;
    options.timeout = std::chrono::milliseconds(300);
    const http::CancelToken never;
    EXPECT_FALSE(http::send(request, options, never).response.has_value());
}

TEST_F(OAuth2Ui, SettingsChangeHidesMismatchedToken) {
    open(core::noAuth(), oauth2(clientCredentials()));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(statusBecomes("Expires in 60 min"));
    auto* scope = editor->findChild<QLineEdit*>("oauth2Scope");
    ASSERT_NE(scope, nullptr);
    QTest::keyClicks(scope, "x");
    EXPECT_TRUE(statusBecomes("No token")); // Send would not use a token for another scope
    QTest::keyClick(scope, Qt::Key_Backspace);
    EXPECT_TRUE(statusBecomes("Expires in 60 min"));
    // A match field that does not resolve: no token either.
    auto* clientId = editor->findChild<QLineEdit*>("oauth2ClientId");
    QTest::keyClicks(clientId, "{{nope}}");
    EXPECT_TRUE(statusBecomes("No token"));
}

TEST_F(OAuth2Ui, CancelSlowClientCredentials) {
    endpoint.delayMs = 3000;
    open(core::noAuth(), oauth2(clientCredentials()));
    QPushButton* get = button("oauth2GetToken");
    QTest::mouseClick(get, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return endpoint.hits.load() == 1; },
                        [] { return QString("no token request"); }));
    EXPECT_EQ(get->text(), "Cancel");
    QTest::mouseClick(get, Qt::LeftButton);
    EXPECT_EQ(get->text(), "Get New Access Token");
    EXPECT_EQ(status(), "No token");
    // A wait that must time out: no token arrives after the cancel.
    EXPECT_FALSE(waitFor(
        [&] {
            return session->tokens()->stored(core::ownerKey(requestPath), "").has_value() ||
                   status() != "No token";
        },
        [&] { return status(); }, 300));
    EXPECT_FALSE(session->tokens()->stored(core::ownerKey(requestPath), "").has_value());
    EXPECT_EQ(status(), "No token");
}

TEST_F(OAuth2Ui, PortInUseShowsInTokenLine) {
    FakeBrowser browser;
    browser.install();
    core::OAuth2Settings s = authorizationCode();
    s.callbackUrl = server.url("/callback"); // the test server holds that port
    open(core::noAuth(), oauth2(s));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    const QString expected = QString("Port %1 is in use; change the Callback URL")
                                 .arg(QUrl(QString::fromStdString(server.url("/callback"))).port());
    EXPECT_TRUE(statusBecomes(expected));
    auto* label = editor->findChild<QLabel*>("oauth2TokenStatus");
    EXPECT_TRUE(label->styleSheet().contains("color")) << label->styleSheet().toStdString();
    EXPECT_TRUE(
        waitFor([] { return loginDialog() == nullptr; }, [] { return QString("dialog open"); }));
    EXPECT_TRUE(browser.urls().empty()); // the browser opens only once the listener runs
}

TEST_F(OAuth2Ui, ProviderErrorShowsInTokenLine) {
    FakeBrowser browser;
    browser.replyQuery = "error=access_denied&error_description=nope";
    browser.install();
    open(core::noAuth(), oauth2(authorizationCode()));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("Login failed: access_denied: nope", 10000));
    EXPECT_EQ(endpoint.hits.load(), 0);
    EXPECT_TRUE(
        waitFor([] { return loginDialog() == nullptr; }, [] { return QString("dialog open"); }));
}

TEST_F(OAuth2Ui, KindChangeCancelsLogin) {
    FakeBrowser browser;
    browser.reply = false;
    browser.install();
    open(core::noAuth(), oauth2(authorizationCode()));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return browser.urls().size() == 1; },
                        [] { return QString("browser not opened"); }));
    const QString redirect =
        QUrlQuery(browser.urls()[0]).queryItemValue("redirect_uri", QUrl::FullyDecoded);
    auto* kind = editor->findChild<QComboBox*>("authKind");
    kind->setCurrentIndex(kind->findText("No auth"));
    EXPECT_TRUE(
        waitFor([] { return loginDialog() == nullptr; }, [] { return QString("dialog open"); }));
    const auto refused = [&redirect] {
        core::Request request;
        request.url = redirect.toStdString();
        http::SendOptions options;
        options.timeout = std::chrono::milliseconds(300);
        const http::CancelToken never;
        return !http::send(request, options, never).response.has_value();
    };
    EXPECT_TRUE(waitFor(refused, [] { return QString("port still answers"); }, 1000));
}

TEST(OAuth2UiStatus, Texts) {
    using mr::ui::tokenStatusText;
    const auto now = Clock::now();
    EXPECT_EQ(tokenStatusText(std::nullopt, core::OAuth2Grant::ClientCredentials, now), "No token");
    core::OAuth2Token t;
    t.accessToken = "X";
    EXPECT_EQ(tokenStatusText(t, core::OAuth2Grant::ClientCredentials, now), "No expiry");
    t.expiresAt = std::chrono::time_point_cast<Clock::duration>(now + std::chrono::seconds(3600));
    EXPECT_EQ(tokenStatusText(t, core::OAuth2Grant::ClientCredentials, now), "Expires in 60 min");
    t.expiresAt = std::chrono::time_point_cast<Clock::duration>(now + std::chrono::seconds(45));
    EXPECT_EQ(tokenStatusText(t, core::OAuth2Grant::ClientCredentials, now), "Expires in 45 s");
    t.expiresAt = std::chrono::time_point_cast<Clock::duration>(now - std::chrono::seconds(5));
    EXPECT_EQ(tokenStatusText(t, core::OAuth2Grant::ClientCredentials, now),
              "Expired; Send will fetch a new one");
    EXPECT_EQ(tokenStatusText(t, core::OAuth2Grant::AuthorizationCode, now),
              "Expired; get a new one");
    t.refreshToken = "R";
    EXPECT_EQ(tokenStatusText(t, core::OAuth2Grant::AuthorizationCode, now),
              "Expired; Send will refresh it");
}

TEST_F(OAuth2Ui, NonHttpAuthUrlIsRefusedAndNeverOpened) {
    int round = 0;
    for (const char* url : {"file:///tmp/x.exe", "search-ms:query=x", "ms-msdt:/id", "/auth"}) {
        SCOPED_TRACE(url);
        dir = tmp.path() + "/pets" + QString::number(++round);
        FakeBrowser browser;
        browser.reply = false;
        browser.install();
        core::OAuth2Settings s = authorizationCode();
        s.authUrl = url;
        open(core::noAuth(), oauth2(s));
        QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
        EXPECT_TRUE(statusBecomes("The Auth URL must start with http:// or https://"));
        QApplication::processEvents();
        EXPECT_TRUE(browser.urls().empty());
        EXPECT_EQ(loginDialog(), nullptr);
        EXPECT_EQ(editor->findChild<mr::ui::detail::OAuth2Login*>(), nullptr);
        EXPECT_EQ(button("oauth2GetToken")->text(), "Get New Access Token");
        EXPECT_EQ(endpoint.hits.load(), 0);
    }
}

TEST_F(OAuth2Ui, NonHttpAuthUrlFromVariableIsRefused) {
    FakeBrowser browser;
    browser.reply = false;
    browser.install();
    core::OAuth2Settings s = authorizationCode();
    s.authUrl = "{{login_url}}";
    open(core::noAuth(), oauth2(s), [](core::Collection& c) {
        core::Variable v;
        v.name = "login_url";
        v.value = "FILE:///tmp/x.exe";
        c.variables.push_back(v);
    });
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("The Auth URL must start with http:// or https://"));
    QApplication::processEvents();
    EXPECT_TRUE(browser.urls().empty());
}

TEST_F(OAuth2Ui, OpenedUrlIsTheAuthUrlPlusOurParameters) {
    FakeBrowser browser;
    browser.reply = false;
    browser.install();
    core::OAuth2Settings s = authorizationCode();
    s.authUrl = "HTTP://127.0.0.1:" + std::to_string(server.port()) + "/auth?tenant=t1";
    s.scope = "openid";
    open(core::noAuth(), oauth2(s));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return browser.urls().size() == 1; },
                        [] { return QString("browser not opened"); }));
    const QUrl opened = browser.urls()[0];
    const QUrlQuery query(opened);
    const std::string redirect =
        query.queryItemValue("redirect_uri", QUrl::FullyDecoded).toStdString();
    const std::string state = query.queryItemValue("state", QUrl::FullyDecoded).toStdString();
    const std::string challenge =
        query.queryItemValue("code_challenge", QUrl::FullyDecoded).toStdString();
    const std::string expected = s.authUrl + "&response_type=code&client_id=app&redirect_uri=" +
                                 core::percentEncode(redirect) + "&scope=openid&state=" + state +
                                 "&code_challenge=" + challenge + "&code_challenge_method=S256";
    EXPECT_EQ(opened, QUrl::fromEncoded(QByteArray::fromStdString(expected)))
        << opened.toEncoded().toStdString() << "\n"
        << expected;
    EXPECT_EQ(QUrlQuery(opened).queryItems().size(), 8);
}

TEST_F(OAuth2Ui, CallbackPortZeroUsesTheRealPort) {
    FakeBrowser browser;
    browser.install();
    core::OAuth2Settings s = authorizationCode();
    s.callbackUrl = " http://127.0.0.1:0/cb ";
    open(core::noAuth(), oauth2(s));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    ASSERT_TRUE(statusBecomes("Expires in 60 min", 10000));
    const std::vector<QUrl> urls = browser.urls();
    ASSERT_EQ(urls.size(), 1U);
    const QString redirect = QUrlQuery(urls[0]).queryItemValue("redirect_uri", QUrl::FullyDecoded);
    const QRegularExpressionMatch match =
        QRegularExpression("^http://127\\.0\\.0\\.1:(\\d+)/cb$").match(redirect);
    ASSERT_TRUE(match.hasMatch()) << redirect.toStdString();
    EXPECT_NE(match.captured(1).toInt(), 0);
    EXPECT_EQ(formValue(endpoint.body(), "redirect_uri"), redirect.toStdString());
    EXPECT_EQ(browser.replies.load(), 1);
}

TEST_F(OAuth2Ui, FunctionsAreRefused) {
    core::OAuth2Settings s = clientCredentials();
    s.clientId = "{{Uuidv4}}";
    open(core::noAuth(), oauth2(s));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("OAuth 2.0 fields cannot use functions: {{Uuidv4}}"));
    EXPECT_EQ(endpoint.hits.load(), 0);
}

TEST_F(OAuth2Ui, FunctionsAreMarkedAsErrors) {
    core::OAuth2Settings s = clientCredentials();
    s.clientId = "{{Uuidv4}}";
    open(core::noAuth(), oauth2(s));
    for (const char* name : {"oauth2AuthUrl", "oauth2TokenUrl", "oauth2ClientId",
                             "oauth2ClientSecret", "oauth2Scope", "oauth2CallbackUrl"}) {
        FIND(edit, QLineEdit, *editor, name);
        auto* highlighter =
            edit->findChild<mr::ui::UrlVariableHighlighter*>(QString(), Qt::FindDirectChildrenOnly);
        ASSERT_NE(highlighter, nullptr) << name;
        edit->setText("{{Uuidv4}}");
        ASSERT_EQ(highlighter->spans().size(), 1U) << name;
        EXPECT_EQ(highlighter->spans()[0].kind, mr::ui::detail::PlaceholderKind::Unresolved)
            << name;
    }
    // The tooltip is the refusal Send gives, the text cleaned like it.
    const mr::ui::VariableLookup none = [](std::string_view) {
        return std::optional<core::VariableSource>();
    };
    EXPECT_EQ(mr::ui::variableTooltip("{{Uuidv4}}", 2, none, false, mr::ui::FunctionUse::Refused),
              "OAuth 2.0 fields cannot use functions: {{Uuidv4}}");
    EXPECT_EQ(mr::ui::variableTooltip("{{Foo\tbar}}", 2, none, false, mr::ui::FunctionUse::Refused),
              "OAuth 2.0 fields cannot use functions: {{Foo bar}}");
    const QString longName = "{{" + QString(70, QChar('A')) + "}}";
    EXPECT_EQ(mr::ui::variableTooltip(longName, 2, none, false, mr::ui::FunctionUse::Refused),
              "OAuth 2.0 fields cannot use functions: {{" + QString(60, QChar('A')) +
                  QString::fromUtf8("\u2026") + "}}");
    // Other fields still take functions.
    FIND(username, QLineEdit, *editor, "authUsername");
    auto* plain =
        username->findChild<mr::ui::UrlVariableHighlighter*>(QString(), Qt::FindDirectChildrenOnly);
    ASSERT_NE(plain, nullptr);
    username->setText("{{Uuidv4}}");
    ASSERT_EQ(plain->spans().size(), 1U);
    EXPECT_EQ(plain->spans()[0].kind, mr::ui::detail::PlaceholderKind::Function);
}

TEST_F(OAuth2Ui, FunctionInCallbackUrlIsRefused) {
    // The callback URL counts for Get New Access Token.
    core::OAuth2Settings code = authorizationCode();
    code.callbackUrl = "http://127.0.0.1:0/{{ Timestamp(\"unix\") }}";
    open(core::noAuth(), oauth2(code));
    QTest::mouseClick(button("oauth2GetToken"), Qt::LeftButton);
    EXPECT_TRUE(statusBecomes("OAuth 2.0 fields cannot use functions: {{Timestamp(\"unix\")}}"));
    EXPECT_EQ(endpoint.hits.load(), 0);
}

namespace {
/// What a send asks the broker for: Client Credentials against `server`'s `/token`.
mr::ui::detail::TokenBroker::Need clientCredentialsNeed(const TestServer& server) {
    mr::ui::detail::TokenBroker::Need need;
    need.owner = "pets";
    need.ownerLabel = "folder \"Pets\"";
    need.resolved.grant = core::OAuth2Grant::ClientCredentials;
    need.resolved.tokenUrl = server.url("/token");
    need.resolved.clientId = "app";
    need.resolved.clientSecret = "s3cret";
    return need;
}
} // namespace

/// A token fetched on a worker whose broker loses its last reference there, with no event loop
/// left to run the queued save (as at quit), is still written.
TEST(TokenBroker, SaveLandsWhenReleasedAfterTheLoop) {
    TestServer server;
    Endpoint endpoint;
    endpoint.attach(server);
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    auto broker = mr::ui::detail::makeTokenBroker(pathOf(tmp.path()));
    const auto need = clientCredentialsNeed(server);
    QString note;
    std::thread worker([&note, need, owned = std::move(broker)]() mutable {
        const http::CancelToken never;
        note = owned->obtain(need, never).note;
        owned.reset(); // the last reference drops here, on the worker
    });
    worker.join();
    EXPECT_EQ(note, "Fetched a new access token");
    // No event loop ran since: the save cannot have come from the queued write.
    EXPECT_TRUE(readAll(tmp.path() + "/tokens.local.yaml").contains("accessToken: T1"));
}

/// An allocation failure while a fetch lands neither deadlocks that thread nor leaves the flight
/// open: the next send for the same token fetches again.
TEST(TokenBroker, BadAllocDoesNotDeadlock) {
    TestServer server;
    Endpoint endpoint;
    endpoint.attach(server);
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const auto broker = mr::ui::detail::makeTokenBroker(pathOf(tmp.path()));
    const auto need = clientCredentialsNeed(server);
    broker->failNextLandingForTest();
    auto threw = std::make_shared<std::atomic<bool>>(false);
    auto ended = std::make_shared<std::atomic<bool>>(false);
    std::thread([broker, need, threw, ended] {
        const http::CancelToken never;
        try {
            (void)broker->obtain(need, never);
        } catch (const std::bad_alloc&) {
            threw->store(true);
        }
        ended->store(true);
    }).detach(); // a deadlocked thread must not hang the test run
    ASSERT_TRUE(waitFor([&] { return ended->load(); }, [] { return QString("deadlocked"); }));
    EXPECT_TRUE(threw->load());
    const http::CancelToken never;
    const auto again = broker->obtain(need, never);
    ASSERT_TRUE(again.token.has_value()) << again.error.toStdString();
    EXPECT_EQ(again.token->accessToken, "T1");
    EXPECT_EQ(endpoint.hits.load(), 2);
}

/// Run Folder says when a request needed a new token: the row's tooltip carries the note.
TEST_F(OAuth2Ui, RunnerShowsTokenNote) {
    open(core::noAuth(), oauth2(clientCredentials()));
    auto* tree = window->findChild<mr::ui::CollectionTree*>("collectionTree");
    ASSERT_NE(tree, nullptr);
    emit tree->runRequested(session, pets);
    mr::ui::RunnerWindow* runner = nullptr;
    ASSERT_TRUE(waitFor(
        [&] {
            for (QWidget* w : QApplication::topLevelWidgets()) {
                if (auto* r = qobject_cast<mr::ui::RunnerWindow*>(w)) {
                    runner = r;
                }
            }
            return runner != nullptr;
        },
        [] { return QString("no runner"); }));
    ASSERT_TRUE(waitFor([&] { return !runner->isRunning(); },
                        [] { return QString("still running"); }, 15000));
    auto* results = runner->findChild<QTreeWidget*>("runResults");
    ASSERT_NE(results, nullptr);
    ASSERT_EQ(results->topLevelItemCount(), 1);
    EXPECT_EQ(results->topLevelItem(0)->toolTip(0).toStdString(), "Fetched a new access token");
    EXPECT_EQ(endpoint.hits.load(), 1);
}

TEST_F(OAuth2Ui, RunnerTokenNoteStaysOnItsRow) {
    core::ItemPath second;
    open(core::noAuth(), oauth2(clientCredentials()), [&](core::Collection& c) {
        core::Request request;
        request.url = server.url("/api");
        const auto path = core::addRequest(c, pets, "b", request);
        ASSERT_TRUE(path.has_value());
        second = *path;
    });
    endpoint.delayMs = 300; // "b" is removed while "a" fetches its token
    auto* tree = window->findChild<mr::ui::CollectionTree*>("collectionTree");
    ASSERT_NE(tree, nullptr);
    emit tree->runRequested(session, pets);
    mr::ui::RunnerWindow* runner = nullptr;
    ASSERT_TRUE(waitFor(
        [&] {
            for (QWidget* w : QApplication::topLevelWidgets()) {
                if (auto* r = qobject_cast<mr::ui::RunnerWindow*>(w)) {
                    runner = r;
                }
            }
            return runner != nullptr;
        },
        [] { return QString("no runner"); }));
    ASSERT_TRUE(waitFor([&] { return endpoint.hits.load() == 1; },
                        [] { return QString("no token request"); }));
    ASSERT_TRUE(session->removeItem(second));
    ASSERT_TRUE(waitFor([&] { return !runner->isRunning(); },
                        [] { return QString("still running"); }, 15000));
    auto* results = runner->findChild<QTreeWidget*>("runResults");
    ASSERT_NE(results, nullptr);
    ASSERT_EQ(results->topLevelItemCount(), 2);
    EXPECT_EQ(results->topLevelItem(0)->toolTip(0).toStdString(), "Fetched a new access token");
    EXPECT_EQ(results->topLevelItem(1)->text(4).toStdString(), "The request no longer exists");
    EXPECT_EQ(results->topLevelItem(1)->toolTip(0).toStdString(), "");
}
