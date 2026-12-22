#include "body_tab.h"
#include "field_table.h"
#include "inherit_info.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <filesystem>
#include <gtest/gtest.h>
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
    ASSERT_EQ(tabs->count(), 5);
    EXPECT_EQ(tabs->tabText(3), "Auth");
    EXPECT_EQ(tabs->tabText(4), "Options");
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
    TestServer server;
    std::mutex mutex;
    std::string seen;
    int hits = 0;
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
