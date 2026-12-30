#include "body_tab.h"
#include "field_table.h"
#include "inherit_info.h"
#include "mr/core/inherit.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "variable_table.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <filesystem>
#include <gtest/gtest.h>
#include <limits>
#include <mutex>
#include <qt_wait.h>
#include <test_server.h>

namespace {

namespace core = mr::core;
using mr::ui::BodyTab;
using mr::ui::CollectionSession;
using mr::ui::FieldTable;
using mr::ui::InheritedSettings;
using mr::ui::MainWindow;
using mr::ui::PropertiesDialog;
using mr::ui::RequestEditor;

core::Auth bearer(const std::string& token) {
    core::Auth auth;
    auth.kind = core::AuthKind::Bearer;
    auth.token = token;
    return auth;
}

core::RequestItem makeItem(core::Auth auth = {}, core::Options options = {}) {
    core::RequestItem item;
    item.slug = "r";
    item.name = "r";
    item.request.url = "http://127.0.0.1/";
    item.request.auth = std::move(auth);
    item.request.options = std::move(options);
    return item;
}

QString readText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

InheritedSettings inheritedBearer(const std::string& token, const QString& source) {
    InheritedSettings inherited;
    inherited.auth = bearer(token);
    inherited.authSource = source;
    return inherited;
}

} // namespace

TEST(AuthTab, TabsAreAddedAfterBody) {
    RequestEditor editor;
    FIND(tabs, QTabWidget, editor, "requestPartTabs");
    ASSERT_EQ(tabs->count(), 7);
    EXPECT_EQ(tabs->tabText(3), "Auth");
    EXPECT_EQ(tabs->tabText(4), "Options");
    EXPECT_EQ(tabs->tabText(5), "Pre-request Script");
    EXPECT_EQ(tabs->tabText(6), "Tests");
}

TEST(AuthTab, AuthTabEditsRoundTrip) {
    core::Auth basic;
    basic.kind = core::AuthKind::Basic;
    basic.username = "ann";
    basic.password = "pw";
    core::Auth apiKey;
    apiKey.kind = core::AuthKind::ApiKey;
    apiKey.keyName = "X-Key";
    apiKey.keyValue = "v";
    apiKey.in = core::ApiKeyIn::Query;
    core::Auth none;
    none.kind = core::AuthKind::None;
    for (const core::Auth& auth : {core::Auth{}, none, basic, bearer("tok"), apiKey}) {
        RequestEditor editor;
        QSignalSpy edited(&editor, &RequestEditor::edited);
        editor.setItem(makeItem(auth));
        EXPECT_EQ(editor.item().request.auth, auth);
        EXPECT_EQ(edited.count(), 0); // loading is not an edit
    }
}

TEST(AuthTab, UserEditsChangeTheAuthAndEmitEdited) {
    RequestEditor editor;
    editor.setItem(makeItem());
    FIND(kind, QComboBox, editor, "authKind");
    FIND(token, QLineEdit, editor, "authToken");
    QSignalSpy edited(&editor, &RequestEditor::edited);
    kind->setCurrentIndex(kind->findText("Bearer token"));
    EXPECT_EQ(edited.count(), 1);
    QTest::keyClicks(token, "abc");
    EXPECT_EQ(edited.count(), 4);
    EXPECT_EQ(editor.item().request.auth, bearer("abc"));
    // Fields of another kind are not kept.
    kind->setCurrentIndex(kind->findText("No auth"));
    EXPECT_EQ(editor.item().request.auth.kind, core::AuthKind::None);
    EXPECT_TRUE(editor.item().request.auth.token.empty());
}

TEST(AuthTab, InheritShowsSource) {
    RequestEditor editor;
    editor.show();
    editor.setItem(makeItem());
    editor.setInheritedSettings(inheritedBearer("t", "Petstore"));
    FIND(line, QLabel, editor, "authInheritLine");
    FIND(kind, QComboBox, editor, "authKind");
    FIND(tabs, QTabWidget, editor, "requestPartTabs");
    tabs->setCurrentIndex(3);
    EXPECT_EQ(line->text(), "Using Bearer token from Petstore");
    EXPECT_TRUE(line->isVisible());
    kind->setCurrentIndex(kind->findText("Basic"));
    EXPECT_FALSE(line->isVisible());
}

TEST(AuthTab, SecretFieldsAreMaskedUntilShown) {
    RequestEditor editor;
    editor.setItem(makeItem(bearer("tok")));
    FIND(password, QLineEdit, editor, "authPassword");
    FIND(token, QLineEdit, editor, "authToken");
    FIND(keyValue, QLineEdit, editor, "authKeyValue");
    FIND(keyName, QLineEdit, editor, "authKeyName");
    FIND(show, QCheckBox, editor, "authShowSecrets");
    for (const QLineEdit* edit : {password, token, keyValue}) {
        EXPECT_EQ(edit->echoMode(), QLineEdit::Password);
    }
    EXPECT_EQ(keyName->echoMode(), QLineEdit::Normal);
    show->setChecked(true);
    for (const QLineEdit* edit : {password, token, keyValue}) {
        EXPECT_EQ(edit->echoMode(), QLineEdit::Normal);
    }
    show->setChecked(false);
    EXPECT_EQ(token->echoMode(), QLineEdit::Password);
}

TEST(OptionsTab, OptionsUseDefaultsUntilOverridden) {
    RequestEditor editor;
    editor.setItem(makeItem());
    InheritedSettings inherited;
    inherited.options.timeoutMs = 5000;
    inherited.optionSources.timeout = "Petstore";
    editor.setInheritedSettings(inherited);
    FIND(useDefault, QCheckBox, editor, "optTimeoutDefault");
    FIND(timeout, QSpinBox, editor, "optTimeout");
    FIND(source, QLabel, editor, "optTimeoutSource");
    FIND(redirectsDefault, QCheckBox, editor, "optFollowRedirectsDefault");
    EXPECT_TRUE(useDefault->isChecked());
    EXPECT_FALSE(timeout->isEnabled());
    EXPECT_EQ(timeout->value(), 5000);
    EXPECT_EQ(source->text(), "(from Petstore)");
    EXPECT_TRUE(redirectsDefault->isChecked());
    EXPECT_EQ(editor.item().request.options, core::Options{});

    QSignalSpy edited(&editor, &RequestEditor::edited);
    useDefault->setChecked(false);
    EXPECT_TRUE(timeout->isEnabled());
    EXPECT_EQ(timeout->value(), 5000); // starts from the default
    timeout->setValue(7000);
    EXPECT_GE(edited.count(), 2);
    core::Options expected;
    expected.timeoutMs = 7000;
    EXPECT_EQ(editor.item().request.options, expected);

    useDefault->setChecked(true);
    EXPECT_EQ(timeout->value(), 5000);
    EXPECT_EQ(editor.item().request.options, core::Options{});
}

TEST(OptionsTab, TimeoutZeroMeansNone) {
    core::Options options;
    options.timeoutMs = 0;
    RequestEditor editor;
    editor.setItem(makeItem({}, options));
    FIND(timeout, QSpinBox, editor, "optTimeout");
    EXPECT_TRUE(timeout->isEnabled());
    EXPECT_EQ(timeout->value(), 0);
    EXPECT_TRUE(timeout->text().contains("no timeout")) << timeout->text().toStdString();
    EXPECT_EQ(editor.item().request.options.timeoutMs, 0);
}

TEST(OptionsTab, EveryOptionRoundTrips) {
    core::Options options;
    options.followRedirects = false;
    options.timeoutMs = 1234;
    options.verifyTls = false;
    options.clientCert = "certs/c.pem";
    options.clientKey = "certs/k.pem";
    options.clientKeyPassphrase = "secret";
    options.proxy = core::ProxyMode::Manual;
    options.proxyUrl = "http://proxy:3128";
    RequestEditor editor;
    editor.setItem(makeItem({}, options));
    EXPECT_EQ(editor.item().request.options, options);
    FIND(mode, QComboBox, editor, "optProxyMode");
    EXPECT_EQ(mode->itemText(0), "System (environment variables)");
    core::Options none;
    none.proxy = core::ProxyMode::None;
    editor.setItem(makeItem({}, none));
    EXPECT_EQ(editor.item().request.options, none);
    FIND(url, QLineEdit, editor, "optProxyUrl");
    EXPECT_FALSE(url->isEnabled());
}

/// A window with collection "Petstore" holding folder "pets" and request "List pets".
class AuthWindow : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/petstore";
        window.show();
        session = window.createCollection(dir, "Petstore");
        ASSERT_NE(session, nullptr);
        tree = window.findChild<mr::ui::CollectionTree*>("collectionTree");
        tabs = window.findChild<mr::ui::RequestTabs*>("requestTabs");
        ASSERT_NE(tree, nullptr);
        ASSERT_NE(tabs, nullptr);
        ASSERT_TRUE(session->addFolder({}, "pets").has_value());
        const auto path = session->addRequest({"pets"}, "List pets");
        ASSERT_TRUE(path.has_value());
        request = *path;
        server.server().Get("/who", [this](const httplib::Request& req, httplib::Response& res) {
            const std::scoped_lock lock(mutex);
            seen = req.get_header_value("Authorization");
            ++hits;
            res.set_content("ok", "text/plain");
        });
        core::RequestItem item = *core::findRequest(session->collection(), request);
        item.request.url = server.url("/who");
        session->updateRequest(request, item);
        ASSERT_TRUE(session->flush());
    }

    RequestEditor* open() {
        emit tree->requestActivated(session, request);
        return tabs->currentEditor();
    }

    std::string seenAuth() {
        const std::scoped_lock lock(mutex);
        return seen;
    }

    bool sendAndWait(RequestEditor* editor) {
        int before = 0;
        {
            const std::scoped_lock lock(mutex);
            before = hits;
        }
        editor->sendOrCancel();
        const auto reached = waitFor(
            [&] {
                const std::scoped_lock lock(mutex);
                return hits > before;
            },
            [] { return QString("no request reached the server"); });
        // A second send while the first is in flight would cancel it.
        return reached &&
               waitFor([&] { return !editor->isBusy(); }, [] { return QString("still busy"); });
    }

    QTemporaryDir tmp;
    QString dir;
    MainWindow window;
    CollectionSession* session = nullptr;
    mr::ui::CollectionTree* tree = nullptr;
    mr::ui::RequestTabs* tabs = nullptr;
    core::ItemPath request;
    std::mutex mutex;
    std::string seen;
    int hits = 0;
    TestServer server;
};

TEST_F(AuthWindow, PropertiesDialogSavesFolderAuth) {
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    FIND(line, QLabel, *editor, "authInheritLine");
    EXPECT_EQ(line->text(), "Using No auth from Petstore");

    PropertiesDialog dialog(session, {"pets"});
    FIND(name, QLineEdit, dialog, "propertiesName");
    EXPECT_TRUE(name->isReadOnly());
    EXPECT_EQ(name->text(), "pets");
    FIND(kind, QComboBox, dialog, "authKind");
    FIND(token, QLineEdit, dialog, "authToken");
    EXPECT_EQ(kind->itemText(0), "Inherit");
    kind->setCurrentIndex(kind->findText("Bearer token"));
    token->setText("folder-token");
    FIND(timeoutDefault, QCheckBox, dialog, "optTimeoutDefault");
    FIND(timeout, QSpinBox, dialog, "optTimeout");
    timeoutDefault->setChecked(false);
    timeout->setValue(1500);
    ASSERT_TRUE(dialog.apply());

    const QString folderYaml = readText(dir + "/pets/folder.yaml");
    EXPECT_TRUE(folderYaml.contains("kind: bearer")) << folderYaml.toStdString();
    EXPECT_TRUE(folderYaml.contains("folder-token"));
    EXPECT_TRUE(folderYaml.contains("timeoutMs: 1500"));
    EXPECT_EQ(line->text(), "Using Bearer token from pets");
    const QString requestYaml = readText(dir + "/pets/list-pets.request.yaml");
    EXPECT_FALSE(requestYaml.contains("auth:")) << requestYaml.toStdString();
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(AuthWindow, PropertiesDialogSavesCollectionAuthWithoutInheritChoice) {
    PropertiesDialog dialog(session, {});
    FIND(kind, QComboBox, dialog, "authKind");
    EXPECT_EQ(kind->findText("Inherit"), -1);
    EXPECT_EQ(kind->currentText(), "No auth");
    FIND(name, QLineEdit, dialog, "propertiesName");
    EXPECT_EQ(name->text(), "Petstore");
    kind->setCurrentIndex(kind->findText("Bearer token"));
    FIND(token, QLineEdit, dialog, "authToken");
    token->setText("col");
    FIND(proxyDefault, QCheckBox, dialog, "optProxyDefault");
    FIND(mode, QComboBox, dialog, "optProxyMode");
    proxyDefault->setChecked(false);
    mode->setCurrentIndex(mode->findText("None"));
    ASSERT_TRUE(dialog.apply());
    const QString yaml = readText(dir + "/collection.yaml");
    EXPECT_TRUE(yaml.contains("kind: bearer")) << yaml.toStdString();
    EXPECT_TRUE(yaml.contains("proxy: none"));
    EXPECT_EQ(session->collection().auth, bearer("col"));
}

TEST_F(AuthWindow, SendUsesInheritedAuth) {
    ASSERT_TRUE(session->updateCollectionSettings(bearer("collection-token"), {}));
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    ASSERT_TRUE(sendAndWait(editor));
    EXPECT_EQ(seenAuth(), "Bearer collection-token");
}

TEST_F(AuthWindow, SendUsesFolderAuthBeforeCollectionAuth) {
    ASSERT_TRUE(session->updateCollectionSettings(bearer("collection"), {}));
    ASSERT_TRUE(session->updateFolderSettings({"pets"}, bearer("folder"), {}));
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    ASSERT_TRUE(sendAndWait(editor));
    EXPECT_EQ(seenAuth(), "Bearer folder");
}

TEST_F(AuthWindow, ExplicitNoneOnAFolderStopsCollectionAuth) {
    ASSERT_TRUE(session->updateCollectionSettings(bearer("collection"), {}));
    ASSERT_TRUE(session->updateFolderSettings({"pets"}, core::noAuth(), {}));
    EXPECT_EQ(core::findFolder(session->collection(), {"pets"})->auth.kind, core::AuthKind::None);
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    ASSERT_TRUE(sendAndWait(editor));
    EXPECT_EQ(seenAuth(), "");
    // The folder's `none` is saved as such, not dropped as if it were "inherit".
    EXPECT_TRUE(readText(dir + "/pets/folder.yaml").contains("kind: none"))
        << readText(dir + "/pets/folder.yaml").toStdString();
}

TEST_F(AuthWindow, SendUsesUnsavedEditsOfTheEditor) {
    ASSERT_TRUE(session->updateCollectionSettings(bearer("collection"), {}));
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    FIND(kind, QComboBox, *editor, "authKind");
    FIND(token, QLineEdit, *editor, "authToken");
    kind->setCurrentIndex(kind->findText("Bearer token"));
    token->setText("typed");
    QTest::keyClicks(token, "!");
    ASSERT_TRUE(session->hasPendingSave()); // not on disk yet
    ASSERT_TRUE(sendAndWait(editor));
    EXPECT_EQ(seenAuth(), "Bearer typed!");
}

TEST_F(AuthWindow, SendOfAnOrphanedTabUsesItsOwnAuth) {
    ASSERT_TRUE(session->updateCollectionSettings(bearer("collection"), {}));
    core::RequestItem item = *core::findRequest(session->collection(), request);
    item.request.auth = bearer("own");
    item.request.options.timeoutMs = 4321;
    session->updateRequest(request, item);
    ASSERT_TRUE(session->flush());
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    std::filesystem::remove(
        std::filesystem::path((dir + "/pets/list-pets.request.yaml").toStdU16String()));
    ASSERT_TRUE(waitFor([&] { return tabs->isModified(editor); },
                        [] { return QString("tab not orphaned"); }));
    ASSERT_EQ(core::findRequest(session->collection(), tabs->pathOf(editor)), nullptr);
    ASSERT_TRUE(sendAndWait(editor));
    EXPECT_EQ(seenAuth(), "Bearer own"); // not the collection's: the tab's own auth counts
}

TEST_F(AuthWindow, SendAfterRenamingTheFolderStillUsesInheritedAuth) {
    ASSERT_TRUE(session->updateCollectionSettings(bearer("collection"), {}));
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    const auto renamed = session->renameItem({"pets"}, "Animals");
    ASSERT_TRUE(renamed.has_value());
    const core::ItemPath moved = tabs->pathOf(editor);
    ASSERT_EQ(moved.front(), renamed->front());
    ASSERT_NE(core::findRequest(session->collection(), moved), nullptr);
    ASSERT_TRUE(sendAndWait(editor));
    EXPECT_EQ(seenAuth(), "Bearer collection");
    // And a folder's own auth follows the new name too.
    ASSERT_TRUE(session->updateFolderSettings(*renamed, bearer("folder"), {}));
    ASSERT_TRUE(sendAndWait(editor));
    EXPECT_EQ(seenAuth(), "Bearer folder");
}

TEST_F(AuthWindow, FailedSettingsSaveLeavesModelUnchanged) {
    ASSERT_TRUE(session->updateFolderSettings({"pets"}, bearer("old"), {}));
    QSignalSpy problems(session, &CollectionSession::problem);
    // Without collection.yaml the session refuses to write anything.
    std::filesystem::remove(std::filesystem::path((dir + "/collection.yaml").toStdU16String()));
    core::Options timeout;
    timeout.timeoutMs = 9;
    EXPECT_FALSE(session->updateFolderSettings({"pets"}, bearer("new"), timeout));
    EXPECT_EQ(core::findFolder(session->collection(), {"pets"})->auth, bearer("old"));
    EXPECT_EQ(core::findFolder(session->collection(), {"pets"})->defaults, core::Options{});
    EXPECT_FALSE(session->updateCollectionSettings(bearer("new"), timeout));
    EXPECT_EQ(session->collection().auth, core::noAuth());
    EXPECT_EQ(session->collection().defaults, core::Options{});
    EXPECT_FALSE(session->hasPendingSave());
    EXPECT_GE(problems.count(), 1);
    // Nothing unsaved is used for sending.
    EXPECT_EQ(core::effectiveAuth(session->collection(), request), bearer("old"));
}

TEST_F(AuthWindow, ExternalCollectionAuthEditIsMerged) {
    RequestEditor* editor = open();
    ASSERT_NE(editor, nullptr);
    FIND(line, QLabel, *editor, "authInheritLine");
    QSignalSpy edited(editor, &RequestEditor::edited);
    const QString path = dir + "/collection.yaml";
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::Append));
    file.write("auth:\n  kind: bearer\n  token: external\n");
    file.close();
    ASSERT_TRUE(waitFor([&] { return line->text() == "Using Bearer token from Petstore"; },
                        [&] { return line->text(); }));
    EXPECT_EQ(session->collection().auth, bearer("external"));
    EXPECT_EQ(edited.count(), 0);
}

TEST_F(AuthWindow, NoOpPropertiesSaveDoesNotRewrite) {
    // A hand-edited collection with auth "inherit" shows as "No auth" and stays as it is.
    QFile file(dir + "/collection.yaml");
    ASSERT_TRUE(file.open(QIODevice::Append));
    file.write("auth:\n  kind: inherit\n");
    file.close();
    ASSERT_TRUE(waitFor([&] { return session->collection().auth.kind == core::AuthKind::Inherit; },
                        [] { return QString("not reloaded"); }));
    const QStringList files = {dir + "/collection.yaml", dir + "/pets/folder.yaml"};
    QList<QByteArray> bytes;
    QList<QDateTime> times;
    for (const QString& path : files) {
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        bytes << f.readAll();
        times << QFileInfo(path).lastModified();
    }
    QTest::qWait(30);
    QSignalSpy saved(session, &CollectionSession::saved);
    for (const core::ItemPath& path : {core::ItemPath{}, core::ItemPath{"pets"}}) {
        PropertiesDialog dialog(session, path);
        EXPECT_TRUE(dialog.apply());
    }
    EXPECT_EQ(saved.count(), 0);
    EXPECT_EQ(session->collection().auth.kind, core::AuthKind::Inherit);
    for (int i = 0; i < files.size(); ++i) {
        QFile f(files[i]);
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        EXPECT_EQ(f.readAll(), bytes[i]) << files[i].toStdString();
        EXPECT_EQ(QFileInfo(files[i]).lastModified(), times[i]) << files[i].toStdString();
    }
}

TEST_F(AuthWindow, ExplicitNoAuthOverInheritIsWritten) {
    QFile file(dir + "/collection.yaml");
    ASSERT_TRUE(file.open(QIODevice::Append));
    file.write("auth:\n  kind: inherit\n");
    file.close();
    ASSERT_TRUE(waitFor([&] { return session->collection().auth.kind == core::AuthKind::Inherit; },
                        [] { return QString("not reloaded"); }));
    PropertiesDialog dialog(session, {});
    FIND(kind, QComboBox, dialog, "authKind");
    EXPECT_EQ(kind->currentText(), "No auth");
    // The user picks "No auth" again from the list: the index does not change, the combo is
    // touched.
    emit kind->activated(kind->currentIndex());
    ASSERT_TRUE(dialog.apply());
    EXPECT_EQ(session->collection().auth.kind, core::AuthKind::None);
    ASSERT_TRUE(session->flush());
    const QString yaml = readText(dir + "/collection.yaml");
    // `none` is the collection default, so the file simply stops saying "inherit".
    EXPECT_FALSE(yaml.contains("inherit")) << yaml.toStdString();
    QString error;
    const auto reopened = CollectionSession::open(dir, error);
    ASSERT_NE(reopened, nullptr) << error.toStdString();
    EXPECT_EQ(reopened->collection().auth.kind, core::AuthKind::None);
}

TEST_F(AuthWindow, CollectionOptionsShowBuiltInDefaultsNotThemselves) {
    core::Options options;
    options.timeoutMs = 9000;
    ASSERT_TRUE(session->updateCollectionSettings(core::noAuth(), options));
    PropertiesDialog dialog(session, {});
    FIND(useDefault, QCheckBox, dialog, "optTimeoutDefault");
    FIND(timeout, QSpinBox, dialog, "optTimeout");
    FIND(source, QLabel, dialog, "optTimeoutSource");
    EXPECT_FALSE(useDefault->isChecked());
    EXPECT_EQ(timeout->value(), 9000);
    EXPECT_EQ(source->text(), "(built-in default)");
    useDefault->setChecked(true);
    EXPECT_EQ(timeout->value(), 30000);
    useDefault->setChecked(false);
    EXPECT_EQ(timeout->value(), 9000); // what was typed comes back
}

TEST(AuthTab, SwitchingAuthKindAndBackKeepsTypedValues) {
    RequestEditor editor;
    editor.setItem(makeItem());
    FIND(kind, QComboBox, editor, "authKind");
    FIND(token, QLineEdit, editor, "authToken");
    kind->setCurrentIndex(kind->findText("Bearer token"));
    QTest::keyClicks(token, "abc");
    kind->setCurrentIndex(kind->findText("Basic"));
    EXPECT_TRUE(editor.item().request.auth.token.empty());
    kind->setCurrentIndex(kind->findText("Bearer token"));
    EXPECT_EQ(token->text(), "abc");
    EXPECT_EQ(editor.item().request.auth, bearer("abc"));
}

TEST(OptionsTab, PartialOptionsRoundTrip) {
    std::vector<core::Options> cases(7);
    cases[0].clientKey = "k.pem";
    cases[1].clientKeyPassphrase = "pw";
    cases[2].clientCert = "";
    cases[3].proxyUrl = "http://p:1";
    cases[4].proxy = core::ProxyMode::System;
    cases[4].proxyUrl = "http://p:1";
    cases[5].timeoutMs = std::numeric_limits<int>::max();
    cases[6].clientCert = "c.pem";
    cases[6].clientKey = "";
    for (const core::Options& options : cases) {
        RequestEditor editor;
        editor.setItem(makeItem({}, options));
        EXPECT_EQ(editor.item().request.options, options);
    }
}

TEST(OptionsTab, UseDefaultOnThenOffRestoresTypedValue) {
    RequestEditor editor;
    editor.setItem(makeItem());
    InheritedSettings inherited;
    inherited.options.timeoutMs = 5000;
    inherited.options.clientCert = "inherited.pem";
    editor.setInheritedSettings(inherited);
    FIND(useDefault, QCheckBox, editor, "optTimeoutDefault");
    FIND(timeout, QSpinBox, editor, "optTimeout");
    FIND(certDefault, QCheckBox, editor, "optClientCertDefault");
    FIND(cert, QLineEdit, editor, "optClientCert");
    useDefault->setChecked(false);
    timeout->setValue(7000);
    certDefault->setChecked(false);
    EXPECT_EQ(cert->text(), "inherited.pem");
    cert->setText("mine.pem");
    useDefault->setChecked(true);
    certDefault->setChecked(true);
    EXPECT_EQ(timeout->value(), 5000);
    EXPECT_EQ(cert->text(), "inherited.pem");
    useDefault->setChecked(false);
    certDefault->setChecked(false);
    EXPECT_EQ(timeout->value(), 7000);
    EXPECT_EQ(cert->text(), "mine.pem");
}

namespace {

/// Records the Authorization header of the last request to /who.
struct WhoServer {
    WhoServer() {
        server.server().Get("/who", [this](const httplib::Request& req, httplib::Response& res) {
            const std::scoped_lock lock(mutex);
            seen = req.get_header_value("Authorization");
            ++hits;
            res.set_content("ok", "text/plain");
        });
    }
    int hitCount() {
        const std::scoped_lock lock(mutex);
        return hits;
    }
    std::string authorization() {
        const std::scoped_lock lock(mutex);
        return seen;
    }
    std::mutex mutex;
    std::string seen;
    int hits = 0;
    TestServer server;
};

bool sendAndWaitFor(RequestEditor* editor, WhoServer& who) {
    editor->sendOrCancel();
    return waitFor([&] { return who.hitCount() > 0 && !editor->isBusy(); },
                   [] { return QString("no request reached the server"); });
}

} // namespace

TEST(ScratchTab, ScratchTabSendsItsOwnBearerAuth) {
    WhoServer who;
    MainWindow window;
    window.show();
    auto* tabs = window.findChild<mr::ui::RequestTabs*>("requestTabs");
    ASSERT_NE(tabs, nullptr);
    RequestEditor* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    core::RequestItem item = makeItem(bearer("scratch-token"));
    item.request.url = who.server.url("/who");
    editor->setItem(item);
    ASSERT_TRUE(sendAndWaitFor(editor, who));
    EXPECT_EQ(who.authorization(), "Bearer scratch-token");

    // An editor without any provider behaves the same.
    WhoServer other;
    RequestEditor bare;
    core::RequestItem bareItem = makeItem(bearer("bare-token"));
    bareItem.request.url = other.server.url("/who");
    bare.setItem(bareItem);
    ASSERT_TRUE(sendAndWaitFor(&bare, other));
    EXPECT_EQ(other.authorization(), "Bearer bare-token");
}

TEST(ScratchTab, CopyAsCurlLeavesOutHeadersWithLineBreaks) {
    core::RequestItem item = makeItem();
    item.request.url = "http://127.0.0.1:1/x";
    item.request.headers.push_back({"X-Ok", "fine", true});
    item.request.headers.push_back({"X-Bad", "a\r\nX-Evil: 1", true});
    RequestEditor editor;
    QString status;
    QObject::connect(&editor, &RequestEditor::statusMessage, &editor,
                     [&status](const QString& message) { status = message; });
    editor.setItem(item);
    editor.copyAsCurl();
    const QString text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.contains("X-Ok: fine")) << text.toStdString();
    EXPECT_FALSE(text.contains("X-Bad")) << text.toStdString();
    EXPECT_FALSE(text.contains("X-Evil")) << text.toStdString();
    EXPECT_TRUE(status.contains("Header \"X-Bad\" contains a line break; left out"))
        << status.toStdString();
}

TEST(ScratchTab, ScratchTabCopyAsCurlUsesOwnOptions) {
    core::Options options;
    options.verifyTls = false;
    const core::RequestItem item = makeItem(bearer("scratch-token"), options);

    MainWindow window;
    window.show();
    auto* tabs = window.findChild<mr::ui::RequestTabs*>("requestTabs");
    ASSERT_NE(tabs, nullptr);
    RequestEditor* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    editor->setItem(item);
    editor->copyAsCurl();
    QString text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.contains("--insecure")) << text.toStdString();
    EXPECT_TRUE(text.contains("Authorization: Bearer scratch-token")) << text.toStdString();

    RequestEditor bare;
    bare.setItem(item);
    QGuiApplication::clipboard()->setText("");
    bare.copyAsCurl();
    text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.contains("--insecure")) << text.toStdString();
    EXPECT_TRUE(text.contains("Authorization: Bearer scratch-token")) << text.toStdString();
}

TEST_F(AuthWindow, FolderPropertiesHasVariablesTab) {
    {
        PropertiesDialog dialog(session, {"pets"});
        FIND(table, mr::ui::VariableTable, dialog, "propertiesVariables");
    }
    PropertiesDialog root(session, {});
    EXPECT_EQ(root.findChild<mr::ui::VariableTable*>("propertiesVariables"), nullptr);
}

TEST_F(AuthWindow, FolderVariablesTabSaves) {
    PropertiesDialog dialog(session, {"pets"});
    FIND(table, mr::ui::VariableTable, dialog, "propertiesVariables");
    table->load({core::Variable{.name = "pets:last_id", .value = "0"}},
                {{"pets:last_id", "7"}, {"made", "here"}});
    ASSERT_TRUE(dialog.apply());
    const QString folderYaml = readText(dir + "/pets/folder.yaml");
    EXPECT_TRUE(folderYaml.contains("name: pets:last_id")) << folderYaml.toStdString();
    EXPECT_FALSE(folderYaml.contains("7"));
    const QString local = readText(dir + "/pets/folder.local.yaml");
    EXPECT_TRUE(local.contains("7")) << local.toStdString();
    EXPECT_TRUE(local.contains("made"));
    EXPECT_EQ(session->localState().folders.at("pets").at("pets:last_id"), "7");
}

TEST_F(AuthWindow, FolderVariablesTabRefusesBadName) {
    PropertiesDialog dialog(session, {"pets"});
    FIND(table, mr::ui::VariableTable, dialog, "propertiesVariables");
    FIND(problem, QLabel, dialog, "propertiesVariablesProblem");
    table->load({core::Variable{.name = "petId", .value = "0"}}, {});
    EXPECT_FALSE(dialog.apply());
    EXPECT_TRUE(problem->text().startsWith("Variable \"petId\": "))
        << problem->text().toStdString();
    EXPECT_FALSE(readText(dir + "/pets/folder.yaml").contains("petId"));
}
