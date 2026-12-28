#include "mr/core/collection.h"
#include "mr/openapi/spec.h"
#include "mr/storage/store.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/export_dialog.h"
#include "mr/ui/import_wizard.h"
#include "mr/ui/main_window.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <qt_wait.h>
#include <string>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionTree;
using mr::ui::ExportDialog;
using mr::ui::ImportWizard;
using mr::ui::MainWindow;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

QString fixture(const char* name) {
    return QString::fromUtf8(MR_OPENAPI_FIXTURES) + "/" + QString::fromUtf8(name);
}

void writeText(const QString& path, const QByteArray& text) {
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate)) << path.toStdString();
    f.write(text);
}

QByteArray readBytes(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QStringList childTexts(const QTreeWidgetItem* item) {
    QStringList texts;
    for (int i = 0; i < item->childCount(); ++i) {
        texts << item->child(i)->text(0);
    }
    return texts;
}

constexpr auto kSecureSpec = R"(openapi: "3.0.3"
info: {title: Secure API, version: "2"}
servers: [{url: "https://secure.example.com"}]
components:
  securitySchemes:
    bearer: {type: http, scheme: bearer}
security: [{bearer: []}]
paths:
  /me:
    get: {tags: [users], summary: Who am I, responses: {"200": {description: ok}}}
  /ping:
    get: {summary: Ping, responses: {"200": {description: ok}}}
)";

/// Points the home folder (`HOME` and `USERPROFILE`) at `dir` and restores both on destruction.
class HomeGuard {
  public:
    explicit HomeGuard(const QString& dir)
        : home_(qgetenv("HOME")), profile_(qgetenv("USERPROFILE")) {
        qputenv("HOME", dir.toUtf8());
        qputenv("USERPROFILE", dir.toUtf8());
    }
    ~HomeGuard() {
        restore("HOME", home_);
        restore("USERPROFILE", profile_);
    }
    HomeGuard(const HomeGuard&) = delete;
    HomeGuard& operator=(const HomeGuard&) = delete;

  private:
    static void restore(const char* name, const QByteArray& value) {
        if (value.isNull()) {
            qunsetenv(name);
        } else {
            qputenv(name, value);
        }
    }
    QByteArray home_;
    QByteArray profile_;
};

class OpenApiUi : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tree = window->findChild<CollectionTree*>();
        ASSERT_NE(tree, nullptr);
    }

    /// Triggers Import OpenAPI… and returns the wizard it shows.
    ImportWizard* startImport() {
        auto* action = window->findChild<QAction*>("importOpenApiAction");
        EXPECT_NE(action, nullptr);
        if (action == nullptr) {
            return nullptr;
        }
        action->trigger();
        auto* wizard = window->findChild<ImportWizard*>("importWizard");
        EXPECT_NE(wizard, nullptr);
        EXPECT_TRUE(wizard == nullptr || wizard->isVisible());
        return wizard;
    }

    /// Sets the file on the Source page and goes on to Preview (waiting for the worker).
    static bool readSpec(ImportWizard* wizard, const QString& file) {
        auto* field = wizard->findChild<QLineEdit*>("importFile");
        if (field == nullptr) {
            return false;
        }
        field->setText(file);
        wizard->next();
        return static_cast<bool>(
            waitFor([&] { return wizard->currentId() == ImportWizard::PreviewPage; },
                    [&] {
                        const auto* error = wizard->findChild<QLabel*>("importError");
                        return QString("page %1, error: %2")
                            .arg(wizard->currentId())
                            .arg(error != nullptr ? error->text() : QString());
                    },
                    15000));
    }

    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    CollectionTree* tree = nullptr;
};

} // namespace

TEST_F(OpenApiUi, ImportIntoNewCollection) {
    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    EXPECT_EQ(wizard->windowTitle(), "Import OpenAPI");
    ASSERT_TRUE(readSpec(wizard, fixture("petstore-30.yaml")));
    FIND(title, QLabel, *wizard, "importTitle");
    EXPECT_EQ(title->text(), "Pet Store (OpenAPI 3.0.3)");
    FIND(summary, QLabel, *wizard, "importSummary");
    EXPECT_EQ(summary->text(), "2 requests in 1 folder");
    FIND(warnings, QListWidget, *wizard, "importWarnings");
    (void)warnings;

    wizard->next();
    ASSERT_EQ(wizard->currentId(), ImportWizard::DestinationPage);
    FIND(newRadio, QRadioButton, *wizard, "importNewCollection");
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    FIND(folder, QLineEdit, *wizard, "importDestination");
    EXPECT_TRUE(newRadio->isChecked());
    EXPECT_FALSE(intoRadio->isEnabled()); // nothing is open
    EXPECT_EQ(folder->text(), QDir::home().filePath("pet-store"));
    const QString dir = tmp.path() + "/pets";
    folder->setText(dir);
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }, 15000));

    ASSERT_TRUE(QFile::exists(dir + "/collection.yaml"));
    CollectionSession* session = tree->currentSession();
    ASSERT_NE(session, nullptr);
    EXPECT_EQ(session->collection().name, "Pet Store");
    const QTreeWidgetItem* root = tree->itemFor(session, {});
    ASSERT_NE(root, nullptr);
    EXPECT_TRUE(childTexts(root).contains("pets")) << childTexts(root).join(", ").toStdString();
    EXPECT_EQ(tree->currentItem(), root);

    const core::Folder* pets = core::findFolder(session->collection(), {"pets"});
    ASSERT_NE(pets, nullptr);
    EXPECT_TRUE(pets->preRequestScript.empty());

    // Its first request is opened, so the environment combo already lists its servers.
    FIND(combo, QComboBox, *window, "environmentCombo");
    EXPECT_TRUE(combo->isEnabled());
    EXPECT_GE(combo->findText("https://pets.example.com/v1"), 0) << combo->count();
    FIND(status, QLabel, *window, "statusMessage");
    EXPECT_EQ(status->text(), "Imported \"Pet Store\"");
}

TEST_F(OpenApiUi, ImportIntoOpenCollection) {
    const QString dir = tmp.path() + "/mine";
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "Mine").ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    const QString spec = tmp.path() + "/secure.yaml";
    writeText(spec, kSecureSpec);
    const QByteArray collectionBefore = readBytes(dir + "/collection.yaml");

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, spec));
    wizard->next();
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    EXPECT_TRUE(intoRadio->isEnabled());
    EXPECT_EQ(intoRadio->text(), "Into the open collection \"Mine\"");
    intoRadio->setChecked(true);
    int saves = 0;
    QObject::connect(session, &CollectionSession::saved, [&] { ++saves; });
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }));
    EXPECT_EQ(saves, 1);

    const core::ItemPath path{"secure-api"};
    const core::Folder* folder = core::findFolder(session->collection(), path);
    ASSERT_NE(folder, nullptr);
    EXPECT_EQ(folder->name, "Secure API");
    // Requests that inherit get the spec's auth.
    EXPECT_EQ(folder->auth.kind, core::AuthKind::Bearer);
    EXPECT_EQ(folder->auth.token, "{{bearer_token}}");
    EXPECT_FALSE(folder->requests.empty());
    EXPECT_FALSE(folder->folders.empty());
    const auto& vars = session->collection().variables;
    const auto token = std::ranges::find(vars, std::string("bearer_token"), &core::Variable::name);
    ASSERT_NE(token, vars.end());
    EXPECT_TRUE(token->secret);
    EXPECT_TRUE(session->collection().environments.empty()); // environments are never touched
    EXPECT_NE(readBytes(dir + "/collection.yaml"), collectionBefore); // the variables were added
    EXPECT_EQ(tree->currentItem(), tree->itemFor(session, path));
}

TEST_F(OpenApiUi, ImportIntoOpenNotesWhatIsLeftOut) {
    const QString dir = tmp.path() + "/mine";
    core::Collection mine;
    mine.name = "Mine";
    mine.variables.push_back(
        {.name = "base_url", .value = "https://mine.example.com", .secret = false});
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), mine).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    const QString spec = tmp.path() + "/secure.yaml";
    writeText(spec, kSecureSpec); // has a server

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, spec));
    wizard->next();
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    FIND(note, QLabel, *wizard, "importIntoOpenNote");
    EXPECT_FALSE(note->isVisible()); // New collection is chosen
    intoRadio->setChecked(true);
    EXPECT_TRUE(note->isVisible());
    const QString kept = "Kept the collection's value for: base_url.";
    const QString servers = "The spec's servers are not added as environments; use Import as a "
                            "new collection to get them.";
    EXPECT_EQ(note->text(), kept + "\n" + servers);
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }));
    FIND(status, QLabel, *window, "statusMessage");
    EXPECT_EQ(status->text(), "Imported \"Secure API\" into \"Mine\". " + kept + " " + servers);
    const auto& vars = session->collection().variables;
    const auto base = std::ranges::find(vars, std::string("base_url"), &core::Variable::name);
    ASSERT_NE(base, vars.end());
    EXPECT_EQ(base->value, "https://mine.example.com");
}

TEST_F(OpenApiUi, ImportIntoOpenRenamesCredentialsTheCollectionUses) {
    const QString dir = tmp.path() + "/mine";
    core::Collection mine;
    mine.name = "Mine";
    mine.environments.push_back(
        {.slug = "prod",
         .name = "Prod",
         .variables = {
             {.name = "bearer_token", .value = "", .secret = true},
             {.name = "base_url", .value = "https://mine.example.com", .secret = false}}});
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), mine).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->setCurrentValue(std::string("prod"), "bearer_token", "A-SECRET"));
    ASSERT_TRUE(session->setCurrentValue(std::nullopt, "bearer_token_2", "local-only"));
    tree->selectSession(session);
    const QString spec = tmp.path() + "/secure.yaml";
    writeText(spec, kSecureSpec);

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, spec));
    wizard->next();
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    FIND(note, QLabel, *wizard, "importIntoOpenNote");
    intoRadio->setChecked(true);
    const QString env = "The environment's value is used for: base_url.";
    const QString renamed = "Renamed auth variables the collection already uses: "
                            "bearer_token to bearer_token_3.";
    const QString servers = "The spec's servers are not added as environments; use Import as a "
                            "new collection to get them.";
    EXPECT_EQ(note->text(), env + "\n" + renamed + "\n" + servers);
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }));

    const core::Folder* folder = core::findFolder(session->collection(), {"secure-api"});
    ASSERT_NE(folder, nullptr);
    EXPECT_EQ(folder->auth.kind, core::AuthKind::Bearer);
    EXPECT_EQ(folder->auth.token, "{{bearer_token_3}}");
    const auto& vars = session->collection().variables;
    const auto token =
        std::ranges::find(vars, std::string("bearer_token_3"), &core::Variable::name);
    ASSERT_NE(token, vars.end());
    EXPECT_TRUE(token->secret);
    EXPECT_TRUE(token->value.empty());
    EXPECT_EQ(std::ranges::find(vars, std::string("bearer_token"), &core::Variable::name),
              vars.end());
    FIND(status, QLabel, *window, "statusMessage");
    EXPECT_EQ(status->text(),
              "Imported \"Secure API\" into \"Mine\". " + env + " " + renamed + " " + servers);
}

TEST_F(OpenApiUi, ImportIntoOpenWithoutClashesHasNoNote) {
    const QString dir = tmp.path() + "/mine";
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "Mine").ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    const QString spec = tmp.path() + "/plain.yaml";
    writeText(spec, R"(openapi: "3.1.0"
info: {title: Plain, version: "1"}
paths:
  /ping:
    get: {summary: Ping, responses: {"200": {description: ok}}}
)");
    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, spec));
    wizard->next();
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    FIND(note, QLabel, *wizard, "importIntoOpenNote");
    intoRadio->setChecked(true);
    EXPECT_FALSE(note->isVisible()) << note->text().toStdString();
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }));
    FIND(status, QLabel, *window, "statusMessage");
    EXPECT_EQ(status->text(), "Imported \"Plain\" into \"Mine\"");
}

TEST_F(OpenApiUi, ImportErrorStaysOnSourcePage) {
    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    FIND(field, QLineEdit, *wizard, "importFile");
    field->setText(fixture("hostile/swagger2.yaml"));
    wizard->next();
    FIND(error, QLabel, *wizard, "importError");
    ASSERT_TRUE(waitFor([&] { return !error->text().isEmpty(); },
                        [] { return QString("no error"); }, 15000));
    EXPECT_EQ(error->text(), "Swagger 2.0 is not supported; convert the file to OpenAPI 3 first");
    EXPECT_EQ(wizard->currentId(), ImportWizard::SourcePage);
    EXPECT_TRUE(wizard->button(QWizard::NextButton)->isEnabled());
}

TEST_F(OpenApiUi, ImportRunsOffTheUiThread) {
    mr::openapi::Json pathsJson = mr::openapi::Json::object();
    for (int i = 0; i < 1000; ++i) {
        pathsJson["/r" + std::to_string(i) + "/{id}"] = {
            {"get",
             {{"summary", "Op " + std::to_string(i)},
              {"tags", {"tag" + std::to_string(i % 50)}},
              {"parameters",
               {{{"name", "id"},
                 {"in", "path"},
                 {"required", true},
                 {"schema", {{"type", "string"}}}},
                {{"name", "q"}, {"in", "query"}, {"schema", {{"type", "string"}}}}}}}}};
    }
    const mr::openapi::Json doc = {{"openapi", "3.0.0"},
                                   {"info", {{"title", "Big"}, {"version", "1"}}},
                                   {"servers", {{{"url", "https://x"}}}},
                                   {"paths", pathsJson}};
    const QString spec = tmp.path() + "/big.json";
    writeText(spec, QByteArray::fromStdString(doc.dump()));

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    FIND(field, QLineEdit, *wizard, "importFile");
    FIND(status, QLabel, *wizard, "importStatus");
    field->setText(spec);
    int ticks = 0;
    qint64 longestGap = 0;
    QElapsedTimer sinceTick;
    sinceTick.start();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        longestGap = std::max(longestGap, sinceTick.restart());
        ++ticks;
    });
    timer.start(20);
    QElapsedTimer clock;
    clock.start();
    wizard->next();
    // `next` returns at once: the spec is read on a worker thread.
    EXPECT_LT(clock.elapsed(), 200);
    EXPECT_EQ(wizard->currentId(), ImportWizard::SourcePage);
    EXPECT_EQ(status->text(), "Reading…");
    EXPECT_FALSE(wizard->button(QWizard::NextButton)->isEnabled());
    ASSERT_TRUE(waitFor([&] { return wizard->currentId() == ImportWizard::PreviewPage; },
                        [] { return QString("still reading"); }, 30000));
    timer.stop();
    EXPECT_GE(ticks, 1);
    EXPECT_LT(longestGap, 1000);
    FIND(summary, QLabel, *wizard, "importSummary");
    EXPECT_EQ(summary->text(), "1000 requests in 50 folders");
}

TEST_F(OpenApiUi, CancelWhileReadingIgnoresTheResult) {
    // Not deleted on close, so a result arriving after Cancel would be seen.
    ImportWizard wizard(nullptr);
    wizard.show();
    FIND(field, QLineEdit, wizard, "importFile");
    FIND(status, QLabel, wizard, "importStatus");
    FIND(title, QLabel, wizard, "importTitle");
    FIND(summary, QLabel, wizard, "importSummary");
    field->setText(fixture("petstore-30.yaml"));
    wizard.next();
    ASSERT_EQ(status->text(), "Reading…");
    wizard.reject();
    EXPECT_FALSE(wizard.isVisible());
    EXPECT_TRUE(status->text().isEmpty());
    QTest::qWait(500); // the worker finishes into nothing
    EXPECT_NE(wizard.currentId(), ImportWizard::PreviewPage);
    EXPECT_TRUE(title->text().isEmpty()) << title->text().toStdString();
    EXPECT_TRUE(summary->text().isEmpty());
    EXPECT_FALSE(wizard.isVisible());
    EXPECT_TRUE(field->isEnabled());

    // Cancel stops the read itself: a spec that takes seconds to parse ends soon after, both
    // on Cancel and when the wizard is deleted while reading.
    QByteArray big = "openapi: 3.0.0\ninfo: {title: T, version: \"1\"}\npaths: {}\nx-list:\n";
    for (int i = 0; i < 600000; ++i) {
        big += "  - {a: 1, b: 2}\n";
    }
    const QString bigFile = tmp.path() + "/big.yaml";
    writeText(bigFile, big);
    ASSERT_TRUE(QThreadPool::globalInstance()->waitForDone(5000));
    for (const bool deleteWizard : {false, true}) {
        auto other = std::make_unique<ImportWizard>(nullptr);
        other->show();
        FIND(otherField, QLineEdit, *other, "importFile");
        otherField->setText(bigFile);
        other->next();
        QTest::qWait(100);
        ASSERT_EQ(QThreadPool::globalInstance()->activeThreadCount(), 1);
        QElapsedTimer clock;
        clock.start();
        if (deleteWizard) {
            other.reset();
        } else {
            other->reject();
        }
        EXPECT_TRUE(QThreadPool::globalInstance()->waitForDone(1000)) << deleteWizard;
        EXPECT_LT(clock.elapsed(), 1000) << deleteWizard;
    }
}

TEST_F(OpenApiUi, NonEmptyFolderIsRefused) {
    const QString dir = tmp.path() + "/full";
    ASSERT_TRUE(QDir().mkpath(dir));
    writeText(dir + "/notes.txt", "mine");
    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, fixture("petstore-30.yaml")));
    wizard->next();
    FIND(folder, QLineEdit, *wizard, "importDestination");
    folder->setText(dir);
    wizard->accept();
    QMessageBox* box = nullptr;
    ASSERT_TRUE(waitFor(
        [&] {
            box = wizard->findChild<QMessageBox*>("importErrorBox");
            return box != nullptr && box->isVisible();
        },
        [] { return QString("no message box"); }, 15000));
    EXPECT_TRUE(box->text().contains("Choose an empty folder for the new collection"))
        << box->text().toStdString();
    EXPECT_FALSE(box->text().contains("partial")) << box->text().toStdString();
    box->accept();
    EXPECT_TRUE(wizard->isVisible());
    EXPECT_EQ(wizard->currentId(), ImportWizard::DestinationPage);
    EXPECT_EQ(readBytes(dir + "/notes.txt"), "mine");
    EXPECT_EQ(QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden),
              QStringList{"notes.txt"});
    EXPECT_EQ(tree->topLevelItemCount(), 0);
}

TEST_F(OpenApiUi, RelativePathsResolveAgainstHome) {
#ifdef Q_OS_WIN
    // Qt on Windows asks the OS for the profile folder and ignores HOME and USERPROFILE, so the
    // home folder cannot be redirected there; never write into the real one. The body is left out
    // rather than skipped over: MSVC warns on unreachable code (C4702).
    GTEST_SKIP() << "the home folder cannot be redirected on Windows";
#else
    const QString fakeHome = tmp.path() + "/home";
    ASSERT_TRUE(QDir().mkpath(fakeHome));
    const HomeGuard guard(fakeHome);
    const QString home = QDir::homePath();
    ASSERT_TRUE(QDir(home).exists());
    // Elsewhere the redirect must take: never write into the real home folder.
    ASSERT_EQ(QFileInfo(home).canonicalFilePath(), QFileInfo(fakeHome).canonicalFilePath());
    ASSERT_TRUE(QFile::copy(fixture("petstore-30.yaml"), home + "/spec.yaml"));

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, "spec.yaml"));
    wizard->next();
    ASSERT_EQ(wizard->currentId(), ImportWizard::DestinationPage);
    FIND(folder, QLineEdit, *wizard, "importDestination");
    folder->setText("relative-coll");
    wizard->accept();
    const bool imported = waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                                  [] { return QString("wizard still open"); }, 15000);
    EXPECT_TRUE(imported);
    EXPECT_TRUE(QFile::exists(home + "/relative-coll/collection.yaml"));

    CollectionSession* session = tree->currentSession();
    ASSERT_NE(session, nullptr);
    tree->setCurrentItem(tree->itemFor(session, {}));
    auto* action = window->findChild<QAction*>("exportAction");
    ASSERT_NE(action, nullptr);
    action->trigger();
    auto* dialog = window->findChild<ExportDialog*>("exportDialog");
    ASSERT_NE(dialog, nullptr);
    dialog->exportTo("out.yaml");
    EXPECT_TRUE(waitFor([&] { return QFile::exists(home + "/out.yaml"); },
                        [] { return QString("export file missing"); }));
    EXPECT_TRUE(waitFor([&] { return window->findChild<ExportDialog*>() == nullptr; },
                        [] { return QString("dialog still open"); }));
#endif
}

TEST_F(OpenApiUi, ExportWritesFile) {
    const QString dir = tmp.path() + "/pets";
    core::Collection c;
    c.name = "Pets API";
    c.variables.push_back(
        {.name = "base_url", .value = "https://pets.example.com", .secret = false});
    const auto folder = core::addFolder(c, {}, "Pets");
    ASSERT_TRUE(folder.has_value());
    core::Request request;
    request.url = "{{base_url}}/pets";
    ASSERT_TRUE(core::addRequest(c, *folder, "List pets", request).has_value());
    const auto owners = core::addFolder(c, {}, "Owners");
    ASSERT_TRUE(owners.has_value());
    core::Request ownersRequest;
    ownersRequest.url = "{{base_url}}/owners";
    ASSERT_TRUE(core::addRequest(c, *owners, "List owners", ownersRequest).has_value());
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), c).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);

    for (const QString& format : QStringList{"YAML", "JSON"}) {
        tree->setCurrentItem(tree->itemFor(session, *folder));
        auto* action = window->findChild<QAction*>("exportAction");
        ASSERT_NE(action, nullptr);
        action->trigger();
        auto* dialog = window->findChild<ExportDialog*>("exportDialog");
        ASSERT_NE(dialog, nullptr);
        EXPECT_EQ(dialog->windowTitle(), "Export");
        FIND(subject, QLabel, *dialog, "exportSubject");
        EXPECT_EQ(subject->text(), "Pets");
        FIND(combo, QComboBox, *dialog, "exportFormat");
        combo->setCurrentText(format);
        const QString ext = format == "YAML" ? "yaml" : "json";
        EXPECT_EQ(dialog->defaultFileName(), "pets.openapi." + ext);
        const QString file = tmp.path() + "/out." + ext;
        dialog->exportTo(file);
        ASSERT_TRUE(waitFor([&] { return window->findChild<ExportDialog*>() == nullptr; },
                            [] { return QString("dialog still open"); }));
        ASSERT_TRUE(QFile::exists(file));
        const auto loaded = mr::openapi::loadSpec(pathOf(file));
        ASSERT_TRUE(loaded.spec.has_value()) << loaded.error;
        EXPECT_EQ(loaded.spec->version.rfind("3.1", 0), 0U) << loaded.spec->version;
        const QByteArray text = readBytes(file);
        EXPECT_EQ(text.trimmed().startsWith('{'), format == "JSON");
        EXPECT_TRUE(text.contains("/pets"));
        EXPECT_FALSE(text.contains("/owners")); // only the folder is exported
    }
}

TEST_F(OpenApiUi, ExportCannotBeCancelledWhileWriting) {
    const QString dir = tmp.path() + "/c";
    core::Collection c;
    c.name = "C";
    core::Request request;
    request.url = "https://x.example.com/a";
    ASSERT_TRUE(core::addRequest(c, {}, "A", request).has_value());
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), c).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    window->findChild<QAction*>("exportAction")->trigger();
    auto* dialog = window->findChild<ExportDialog*>("exportDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(cancel, QPushButton, *dialog, "exportCancel");
    const QString file = tmp.path() + "/c.openapi.yaml";
    dialog->exportTo(file);
    EXPECT_FALSE(cancel->isEnabled());
    dialog->reject(); // Escape and Cancel end here
    EXPECT_TRUE(dialog->isVisible());
    ASSERT_TRUE(waitFor([&] { return window->findChild<ExportDialog*>() == nullptr; },
                        [] { return QString("dialog still open"); }));
    EXPECT_TRUE(QFile::exists(file));
    FIND(status, QLabel, *window, "statusMessage");
    EXPECT_TRUE(status->text().startsWith("Exported to ")) << status->text().toStdString();
}

TEST_F(OpenApiUi, ExportFileDialogAddsTheSuffix) {
    const QString dir = tmp.path() + "/c";
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "C").ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    window->findChild<QAction*>("exportAction")->trigger();
    auto* dialog = window->findChild<ExportDialog*>("exportDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(combo, QComboBox, *dialog, "exportFormat");
    FIND(button, QPushButton, *dialog, "exportButton");
    for (const QString& format : QStringList{"YAML", "JSON"}) {
        combo->setCurrentText(format);
        button->click();
        auto* files = dialog->findChild<QFileDialog*>("exportFileDialog");
        ASSERT_NE(files, nullptr);
        EXPECT_EQ(files->acceptMode(), QFileDialog::AcceptSave);
        EXPECT_FALSE(files->testOption(QFileDialog::DontConfirmOverwrite));
        EXPECT_EQ(files->defaultSuffix(), format == "YAML" ? "yaml" : "json");
        files->reject();
        ASSERT_TRUE(waitFor([&] { return dialog->findChild<QFileDialog*>() == nullptr; },
                            [] { return QString("file dialog still open"); }));
    }
    dialog->reject();
}

TEST_F(OpenApiUi, ToolbarAndMenusHaveActions) {
    FIND(importAction, QAction, *window, "importOpenApiAction");
    FIND(exportAction, QAction, *window, "exportAction");
    EXPECT_EQ(importAction->text(), "&Import OpenAPI…");
    EXPECT_EQ(exportAction->text(), "&Export…");
    auto* toolbar = window->findChild<QToolBar*>();
    ASSERT_NE(toolbar, nullptr);
    const auto actions = toolbar->actions();
    const auto at = [&](const QAction* a) { return actions.indexOf(const_cast<QAction*>(a)); };
    ASSERT_GE(at(importAction), 2);
    EXPECT_TRUE(actions[at(importAction) - 1]->isSeparator());
    EXPECT_EQ(actions[at(importAction) - 2]->text(), "&Send");
    EXPECT_EQ(at(exportAction), at(importAction) + 1);
    QMenu* file = window->menuBar()->actions().front()->menu();
    ASSERT_NE(file, nullptr);
    EXPECT_TRUE(file->actions().contains(importAction));
    EXPECT_TRUE(file->actions().contains(exportAction));

    // The tree's Export… applies to the collection and its folders, not to requests.
    FIND(treeExport, QAction, *tree, "treeExportAction");
    EXPECT_EQ(treeExport->text(), "&Export…");
    const QString dir = tmp.path() + "/c";
    core::Collection c;
    c.name = "C";
    const auto folder = core::addFolder(c, {}, "F");
    ASSERT_TRUE(folder.has_value());
    const auto request = core::addRequest(c, *folder, "R", core::Request{});
    ASSERT_TRUE(request.has_value());
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), c).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->setCurrentItem(tree->itemFor(session, {}));
    EXPECT_TRUE(treeExport->isEnabled());
    tree->setCurrentItem(tree->itemFor(session, *folder));
    EXPECT_TRUE(treeExport->isEnabled());
    tree->setCurrentItem(tree->itemFor(session, *request));
    EXPECT_FALSE(treeExport->isEnabled());
    tree->setCurrentItem(tree->itemFor(session, *folder));
    treeExport->trigger();
    auto* dialog = window->findChild<ExportDialog*>("exportDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(subject, QLabel, *dialog, "exportSubject");
    EXPECT_EQ(subject->text(), "F");
    dialog->reject();
}

TEST_F(OpenApiUi, ExportDialogSavesTheFile) {
    const QString dir = tmp.path() + "/c";
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "C").ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    window->findChild<QAction*>("exportAction")->trigger();
    auto* dialog = window->findChild<ExportDialog*>("exportDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(combo, QComboBox, *dialog, "exportFormat");
    FIND(button, QPushButton, *dialog, "exportButton");
    combo->setCurrentText("JSON");
    button->click();
    auto* files = dialog->findChild<QFileDialog*>("exportFileDialog");
    ASSERT_NE(files, nullptr);
    ASSERT_TRUE(QDir().mkpath(tmp.path() + "/out"));
    files->setDirectory(tmp.path() + "/out");
    files->selectFile("saved");                 // typed without a suffix: the dialog adds `.json`
    QMetaObject::invokeMethod(files, "accept"); // a protected override of a slot
    ASSERT_TRUE(waitFor([&] { return window->findChild<ExportDialog*>() == nullptr; },
                        [] { return QString("dialog still open"); }));
    const QString file = tmp.path() + "/out/saved.json";
    ASSERT_TRUE(QFile::exists(file));
    EXPECT_FALSE(QFile::exists(tmp.path() + "/out/saved"));
    const auto loaded = mr::openapi::loadSpec(pathOf(file));
    ASSERT_TRUE(loaded.spec.has_value()) << loaded.error;
}

TEST_F(OpenApiUi, FailedWriteSaysNothingWasLeft) {
    // The folder chosen cannot be created: its parent is a file.
    writeText(tmp.path() + "/blocker", "mine");
    const QString dir = tmp.path() + "/blocker/new";
    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, fixture("petstore-30.yaml")));
    wizard->next();
    FIND(folder, QLineEdit, *wizard, "importDestination");
    folder->setText(dir);
    wizard->accept();
    QMessageBox* box = nullptr;
    ASSERT_TRUE(waitFor(
        [&] {
            box = wizard->findChild<QMessageBox*>("importErrorBox");
            return box != nullptr && box->isVisible();
        },
        [] { return QString("no message box"); }, 15000));
    // The message only; that nothing is left behind is covered by the storage tests
    // (writeNewCollection cleans up after a failure).
    EXPECT_TRUE(box->text().startsWith("Could not write the collection: "))
        << box->text().toStdString();
    EXPECT_TRUE(box->text().endsWith(". Nothing was left in the folder."))
        << box->text().toStdString();
    EXPECT_FALSE(box->text().contains("partial")) << box->text().toStdString();
    box->accept();
    EXPECT_TRUE(wizard->isVisible());
    EXPECT_EQ(readBytes(tmp.path() + "/blocker"), "mine");
    EXPECT_EQ(tree->topLevelItemCount(), 0);
}

namespace {
constexpr auto kBasicSpec = R"(openapi: "3.0.3"
info: {title: Basic API, version: "1"}
components:
  securitySchemes:
    basic: {type: http, scheme: basic}
security: [{basic: []}]
paths:
  /me:
    get: {summary: Who am I, responses: {"200": {description: ok}}}
)";
} // namespace

TEST_F(OpenApiUi, ImportBasicAuthRenamesClashingUsername) {
    const QString dir = tmp.path() + "/mine";
    core::Collection mine;
    mine.name = "Mine";
    mine.variables.push_back({.name = "username", .value = "me", .secret = false});
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), mine).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    const QString spec = tmp.path() + "/basic.yaml";
    writeText(spec, kBasicSpec);

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, spec));
    wizard->next();
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    FIND(note, QLabel, *wizard, "importIntoOpenNote");
    intoRadio->setChecked(true);
    EXPECT_TRUE(note->text().contains("username to username_2")) << note->text().toStdString();
    EXPECT_FALSE(note->text().contains("Kept")) << note->text().toStdString();
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }));

    const core::Folder* folder = core::findFolder(session->collection(), {"basic-api"});
    ASSERT_NE(folder, nullptr);
    EXPECT_EQ(folder->auth.kind, core::AuthKind::Basic);
    EXPECT_EQ(folder->auth.username, "{{username_2}}");
    EXPECT_EQ(folder->auth.password, "{{password}}");
    const auto& vars = session->collection().variables;
    const auto own = std::ranges::find(vars, std::string("username"), &core::Variable::name);
    ASSERT_NE(own, vars.end());
    EXPECT_EQ(own->value, "me");
    const auto added = std::ranges::find(vars, std::string("username_2"), &core::Variable::name);
    ASSERT_NE(added, vars.end());
    EXPECT_FALSE(added->secret);
    EXPECT_TRUE(added->value.empty());
}

TEST_F(OpenApiUi, SecondImportGivesUsernameThree) {
    const QString dir = tmp.path() + "/mine";
    core::Collection mine;
    mine.name = "Mine";
    mine.variables.push_back({.name = "username", .value = "me", .secret = false});
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), mine).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    const QString spec = tmp.path() + "/basic.yaml";
    writeText(spec, kBasicSpec);
    for (int round = 0; round < 2; ++round) {
        ImportWizard* wizard = startImport();
        ASSERT_NE(wizard, nullptr);
        ASSERT_TRUE(readSpec(wizard, spec));
        wizard->next();
        FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
        intoRadio->setChecked(true);
        wizard->accept();
        ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                            [] { return QString("wizard still open"); }));
    }
    const auto& vars = session->collection().variables;
    for (const char* name : {"username", "username_2", "username_3"}) {
        EXPECT_NE(std::ranges::find(vars, std::string(name), &core::Variable::name), vars.end())
            << name;
    }
    EXPECT_EQ(std::ranges::find(vars, std::string("username_4"), &core::Variable::name),
              vars.end());
    const auto& folders = session->collection().root.folders;
    ASSERT_EQ(folders.size(), 2U);
    EXPECT_EQ(folders[0].auth.username, "{{username_2}}");
    EXPECT_EQ(folders[1].auth.username, "{{username_3}}");
    // The second import's password clashes with the first one's (a secret): renamed too.
    EXPECT_EQ(folders[1].auth.password, "{{password_2}}");
}

namespace {
constexpr auto kOAuth2Spec = R"(openapi: "3.0.3"
info: {title: OAuth API, version: "1"}
components:
  securitySchemes:
    oauth:
      type: oauth2
      flows:
        clientCredentials: {tokenUrl: "https://auth.example.com/token", scopes: {}}
security: [{oauth: []}]
paths:
  /me:
    get: {summary: Who am I, responses: {"200": {description: ok}}}
)";

constexpr auto kApiKeySpec = R"(openapi: "3.0.3"
info: {title: Key API, version: "1"}
components:
  securitySchemes:
    key: {type: apiKey, in: header, name: X-Key}
security: [{key: []}]
paths:
  /me:
    get: {summary: Who am I, responses: {"200": {description: ok}}}
)";
} // namespace

TEST_F(OpenApiUi, ImportRenamesClashingOAuth2ClientId) {
    const QString dir = tmp.path() + "/mine";
    core::Collection mine;
    mine.name = "Mine";
    mine.variables.push_back({.name = "client_id", .value = "my-own-client", .secret = false});
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), mine).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    const QString spec = tmp.path() + "/oauth.yaml";
    writeText(spec, kOAuth2Spec);

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, spec));
    wizard->next();
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    FIND(note, QLabel, *wizard, "importIntoOpenNote");
    intoRadio->setChecked(true);
    EXPECT_TRUE(note->text().contains(
        "Renamed auth variables the collection already uses: client_id to client_id_2."))
        << note->text().toStdString();
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }));

    const core::Folder* folder = core::findFolder(session->collection(), {"oauth-api"});
    ASSERT_NE(folder, nullptr);
    EXPECT_EQ(folder->auth.kind, core::AuthKind::OAuth2);
    EXPECT_EQ(folder->auth.oauth2.clientId, "{{client_id_2}}");
    const auto& vars = session->collection().variables;
    const auto own = std::ranges::find(vars, std::string("client_id"), &core::Variable::name);
    ASSERT_NE(own, vars.end());
    EXPECT_EQ(own->value, "my-own-client");
    EXPECT_NE(std::ranges::find(vars, std::string("client_id_2"), &core::Variable::name),
              vars.end());
}

TEST_F(OpenApiUi, ImportRenamesClashingApiKey) {
    const QString dir = tmp.path() + "/mine";
    core::Collection mine;
    mine.name = "Mine";
    mine.variables.push_back({.name = "api_key", .value = "", .secret = true});
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), mine).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    const QString spec = tmp.path() + "/key.yaml";
    writeText(spec, kApiKeySpec);

    ImportWizard* wizard = startImport();
    ASSERT_NE(wizard, nullptr);
    ASSERT_TRUE(readSpec(wizard, spec));
    wizard->next();
    FIND(intoRadio, QRadioButton, *wizard, "importIntoOpen");
    FIND(note, QLabel, *wizard, "importIntoOpenNote");
    intoRadio->setChecked(true);
    EXPECT_TRUE(note->text().contains(
        "Renamed auth variables the collection already uses: api_key to api_key_2."))
        << note->text().toStdString();
    wizard->accept();
    ASSERT_TRUE(waitFor([&] { return window->findChild<ImportWizard*>() == nullptr; },
                        [] { return QString("wizard still open"); }));

    const core::Folder* folder = core::findFolder(session->collection(), {"key-api"});
    ASSERT_NE(folder, nullptr);
    EXPECT_EQ(folder->auth.kind, core::AuthKind::ApiKey);
    EXPECT_EQ(folder->auth.keyValue, "{{api_key_2}}");
    const auto& vars = session->collection().variables;
    const auto added = std::ranges::find(vars, std::string("api_key_2"), &core::Variable::name);
    ASSERT_NE(added, vars.end());
    EXPECT_TRUE(added->secret);
}

namespace {

/// Every file under `dir`, relative path → bytes.
QMap<QString, QByteArray> snapshot(const QString& dir) {
    QMap<QString, QByteArray> out;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = it.next();
        QFile f(file);
        if (f.open(QIODevice::ReadOnly)) {
            out.insert(QDir(dir).relativeFilePath(file), f.readAll());
        }
    }
    return out;
}

} // namespace

TEST_F(OpenApiUi, ExportZipFormatAndFileName) {
    const QString dir = tmp.path() + "/c";
    core::Collection c;
    c.name = "Pets API";
    const auto folder = core::addFolder(c, {}, "Pets");
    ASSERT_TRUE(folder.has_value());
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), c).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    for (const bool wholeCollection : {true, false}) {
        tree->setCurrentItem(tree->itemFor(session, wholeCollection ? core::ItemPath{} : *folder));
        window->findChild<QAction*>("exportAction")->trigger();
        auto* dialog = window->findChild<ExportDialog*>("exportDialog");
        ASSERT_NE(dialog, nullptr);
        EXPECT_EQ(dialog->windowTitle(), "Export");
        FIND(combo, QComboBox, *dialog, "exportFormat");
        ASSERT_EQ(combo->count(), 3);
        EXPECT_EQ(combo->itemText(0), "YAML");
        EXPECT_EQ(combo->itemText(1), "JSON");
        EXPECT_EQ(combo->itemText(2), "Collection (zip)");
        combo->setCurrentText("Collection (zip)");
        EXPECT_EQ(dialog->defaultFileName(), wholeCollection ? "pets-api.zip" : "pets.zip");
        FIND(button, QPushButton, *dialog, "exportButton");
        button->click();
        auto* files = dialog->findChild<QFileDialog*>("exportFileDialog");
        ASSERT_NE(files, nullptr);
        EXPECT_EQ(files->defaultSuffix(), "zip");
        EXPECT_EQ(files->nameFilters(), QStringList{"Zip archive (*.zip)"});
        files->reject();
        ASSERT_TRUE(waitFor([&] { return dialog->findChild<QFileDialog*>() == nullptr; },
                            [] { return QString("file dialog still open"); }));
        dialog->reject();
        ASSERT_TRUE(waitFor([&] { return window->findChild<ExportDialog*>() == nullptr; },
                            [] { return QString("dialog still open"); }));
    }
}

TEST_F(OpenApiUi, ExportZipWritesArchiveAndLeavesTheFolder) {
    const QString dir = tmp.path() + "/c";
    core::Collection c;
    c.name = "C";
    core::Request request;
    request.url = "https://x.example.com/a";
    request.auth.kind = core::AuthKind::Bearer;
    request.auth.token = "s3cret";
    ASSERT_TRUE(core::addRequest(c, {}, "A", request).has_value());
    ASSERT_TRUE(mr::storage::writeNewCollection(pathOf(dir), c).ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    const auto before = snapshot(dir);
    tree->selectSession(session);
    window->findChild<QAction*>("exportAction")->trigger();
    auto* dialog = window->findChild<ExportDialog*>("exportDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(combo, QComboBox, *dialog, "exportFormat");
    combo->setCurrentText("Collection (zip)");
    const QString file = tmp.path() + "/c.zip";
    dialog->exportTo(file);
    ASSERT_TRUE(waitFor([&] { return window->findChild<ExportDialog*>() == nullptr; },
                        [] { return QString("dialog still open"); }));
    EXPECT_TRUE(readBytes(file).startsWith("PK"));
    EXPECT_EQ(snapshot(dir), before);
    FIND(status, QLabel, *window, "statusMessage");
    EXPECT_TRUE(status->text().startsWith("Exported to ")) << status->text().toStdString();
}

TEST_F(OpenApiUi, ExportZipErrorKeepsDialogOpen) {
    const QString dir = tmp.path() + "/c";
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "C").ok);
    CollectionSession* session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    tree->selectSession(session);
    window->findChild<QAction*>("exportAction")->trigger();
    auto* dialog = window->findChild<ExportDialog*>("exportDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(combo, QComboBox, *dialog, "exportFormat");
    combo->setCurrentText("Collection (zip)");
    dialog->exportTo(tmp.path() + "/missing/c.zip");
    QMessageBox* box = nullptr;
    ASSERT_TRUE(waitFor(
        [&] {
            box = dialog->findChild<QMessageBox*>("exportErrorBox");
            return box != nullptr;
        },
        [] { return QString("no error box"); }));
    EXPECT_TRUE(box->text().startsWith("Could not export: ")) << box->text().toStdString();
    EXPECT_TRUE(dialog->isVisible());
    box->close();
    dialog->reject();
}
