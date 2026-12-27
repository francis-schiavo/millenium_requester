// The bundled sample collection and File › Open Sample Collection: the samples load cleanly,
// copy byte for byte into an empty folder only, and every sample passes against the mock server.
#include "collection_wiring.h"
#include "mr/core/collection.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"
#include "mr/http/mock_server.h"
#include "mr/storage/store.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/app_state.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/runner_window.h"
#include "oauth2_login.h"
#include "sample_copy.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <qt_wait.h>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace core = mr::core;
namespace http = mr::http;
namespace storage = mr::storage;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionTree;
using mr::ui::CollectionWiring;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::RunnerWindow;
namespace detail = mr::ui::detail;

constexpr int kAuthTab = 3;
constexpr int kSampleRequests = 25;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

QByteArray readBytes(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// Every file below `dir` (hidden ones too), relative with `/`, with its bytes.
std::map<QString, QByteArray> filesIn(const QString& dir) {
    std::map<QString, QByteArray> files;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        files[QDir(dir).relativeFilePath(path)] = readBytes(path);
    }
    return files;
}

/// The bundled sample files with their bytes.
std::map<QString, QByteArray> bundle() {
    std::map<QString, QByteArray> files;
    for (const QString& file : detail::sampleFiles()) {
        files[file] = readBytes(QString::fromLatin1(detail::kSamplesResourceDir) + "/" + file);
    }
    return files;
}

/// The names of the entries of `dir` (hidden ones too).
QStringList entriesOf(const QString& dir) {
    return QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                               QDir::System);
}

/// The child folder `slug` of `folder`, or nullptr.
const core::Folder* childFolder(const core::Folder& folder, const std::string& slug) {
    for (const core::Folder& f : folder.folders) {
        if (f.slug == slug) {
            return &f;
        }
    }
    return nullptr;
}

/// The request `slug` of `folder`, or nullptr.
const core::RequestItem* childRequest(const core::Folder& folder, const std::string& slug) {
    for (const core::RequestItem& r : folder.requests) {
        if (r.slug == slug) {
            return &r;
        }
    }
    return nullptr;
}

/// Every request of `folder` and below with its path, in display order.
void collectRequests(const core::Folder& folder, const core::ItemPath& path,
                     std::vector<std::pair<core::ItemPath, const core::RequestItem*>>& out) {
    for (const std::string& slug : core::displayOrder(folder)) {
        core::ItemPath child = path;
        child.push_back(slug);
        if (const core::Folder* sub = childFolder(folder, slug)) {
            collectRequests(*sub, child, out);
        } else if (const core::RequestItem* item = childRequest(folder, slug)) {
            out.emplace_back(child, item);
        }
    }
}

std::vector<std::pair<core::ItemPath, const core::RequestItem*>>
allRequests(const core::Collection& c) {
    std::vector<std::pair<core::ItemPath, const core::RequestItem*>> out;
    collectRequests(c.root, {}, out);
    return out;
}

std::vector<RunnerWindow*> runners() {
    std::vector<RunnerWindow*> out;
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* r = qobject_cast<RunnerWindow*>(w)) {
            out.push_back(r);
        }
    }
    return out;
}

/// A port nothing listens on right now: the one the system picks for a throwaway server.
std::uint16_t freePort() {
    http::MockServer probe;
    EXPECT_TRUE(probe.start(0).ok);
    const std::uint16_t port = probe.port();
    probe.stop();
    return port;
}

/// Plays the browser of an Authorization Code login without one: GETs the authorize URL from
/// the mock without following the redirect, then GETs the `Location` it answers (the app's
/// 127.0.0.1 callback listener), from a worker thread.
struct MockBrowser {
    std::mutex mutex;
    std::vector<std::thread> workers;
    std::vector<QUrl> opened;
    std::atomic<int> replies{0};
    std::string failure;

    MockBrowser() = default;
    MockBrowser(const MockBrowser&) = delete;
    MockBrowser& operator=(const MockBrowser&) = delete;
    MockBrowser(MockBrowser&&) = delete;
    MockBrowser& operator=(MockBrowser&&) = delete;

    ~MockBrowser() {
        mr::ui::setUrlOpener({});
        for (std::thread& t : workers) {
            t.join();
        }
    }

    void install() {
        mr::ui::setUrlOpener([this](const QUrl& url) {
            const std::scoped_lock lock(mutex);
            opened.push_back(url);
            workers.emplace_back([this, target = url.toString(QUrl::FullyEncoded).toStdString()] {
                http::SendOptions options;
                options.followRedirects = false;
                options.proxy = http::SendOptions::Proxy::None;
                const http::CancelToken never;
                core::Request authorize;
                authorize.url = target;
                const http::SendResult approved = http::send(authorize, options, never);
                std::string location;
                if (approved.response) {
                    for (const core::Header& h : approved.response->headers) {
                        if (QString::fromStdString(h.name).compare("Location",
                                                                   Qt::CaseInsensitive) == 0) {
                            location = h.value;
                        }
                    }
                }
                if (location.empty()) {
                    const std::scoped_lock failed(mutex);
                    failure = "no Location from " + target + ": " + approved.message;
                    return;
                }
                core::Request callback;
                callback.url = location;
                const http::SendResult reply = http::send(callback, options, never);
                if (reply.response && reply.response->status == 200) {
                    ++replies;
                }
            });
            return true;
        });
    }

    [[nodiscard]] std::string problem() {
        const std::scoped_lock lock(mutex);
        return failure;
    }
};

/// A main window on its own settings and app directories, with a folder chooser for File › Open
/// Sample Collection.
class Samples : public ::testing::Test {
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
        tree = window->findChild<CollectionTree*>();
        ASSERT_NE(tree, nullptr);
        detail::setSampleFolderChooser([this](QWidget*) { return chosen; });
    }

    void TearDown() override {
        detail::setSampleFolderChooser({});
        for (RunnerWindow* r : runners()) {
            r->close();
        }
    }

    /// File › Open Sample Collection with `dir` chosen in the dialog; waits for the copy (off the
    /// UI thread) to end: the menu item is enabled again then.
    void openSamples(const QString& dir) {
        chosen = dir;
        FIND(action, QAction, *window, "actionOpenSampleCollection");
        action->trigger();
        ASSERT_TRUE(waitFor([&] { return action->isEnabled(); },
                            [&] { return QString("still copying: ") + statusText(); }, 30000));
        session = tree->currentSession();
    }

    /// The warning box `name` while it is open, else nullptr.
    [[nodiscard]] QMessageBox* box(const char* name) const {
        auto* found = window->findChild<QMessageBox*>(name);
        return found != nullptr && found->isVisible() ? found : nullptr;
    }

    [[nodiscard]] QString statusText() const {
        auto* label = window->findChild<QLabel*>("statusMessage");
        return label != nullptr ? label->text() : QString();
    }

    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionTree* tree = nullptr;
    CollectionSession* session = nullptr;
    QString chosen;
};

} // namespace

TEST_F(Samples, LoadAndAreValid) {
    const std::map<QString, QByteArray> bundled = bundle();
    ASSERT_FALSE(bundled.empty());
    EXPECT_TRUE(bundled.contains("collection.yaml"));
    EXPECT_TRUE(bundled.contains(".gitignore"));
    EXPECT_TRUE(bundled.contains("environments/mock-server.yaml"));
    for (const auto& [file, bytes] : bundled) {
        const QString name = QFileInfo(file).fileName();
        EXPECT_TRUE((name.endsWith(".yaml") && !name.endsWith(".local.yaml")) ||
                    name.endsWith(".js") || name == ".gitignore")
            << file.toStdString() << " should not be bundled";
        EXPECT_FALSE(name.endsWith("~") || name.endsWith(".swp") || name == ".DS_Store")
            << file.toStdString();
        EXPECT_FALSE(bytes.contains('\r')) << file.toStdString() << " is not LF";
        EXPECT_FALSE(bytes.contains("\t")) << file.toStdString() << " has a tab";
    }

    const QString dir = tmp.path() + "/samples";
    ASSERT_EQ(detail::copySamples(dir), std::nullopt);
    EXPECT_EQ(filesIn(dir), bundled);
    const storage::LoadResult loaded = storage::loadCollection(pathOf(dir));
    ASSERT_TRUE(loaded.collection.has_value()) << loaded.error;
    EXPECT_TRUE(loaded.warnings.empty()) << loaded.warnings.front();
    EXPECT_TRUE(loaded.unreadable.empty());
    const core::Collection& c = *loaded.collection;
    EXPECT_EQ(c.name, "Sample requests");

    std::vector<std::string> folders;
    for (const std::string& slug : core::displayOrder(c.root)) {
        const core::Folder* f = childFolder(c.root, slug);
        ASSERT_NE(f, nullptr) << slug;
        folders.push_back(f->name);
    }
    EXPECT_EQ(folders, (std::vector<std::string>{"1 Basics", "2 Query params and headers",
                                                 "3 Bodies", "4 Auth", "5 Variables and scripts",
                                                 "6 Cookies and redirects"}));

    // Variables: snake_case everywhere; the environment points at the mock's default port.
    for (const core::Variable& v : c.variables) {
        EXPECT_TRUE(core::isValidVariableName(v.name)) << v.name;
    }
    ASSERT_EQ(c.environments.size(), 1U);
    const core::Environment& env = c.environments.front();
    EXPECT_EQ(env.slug, detail::kSamplesEnvironment);
    EXPECT_EQ(env.name, "Mock server");
    for (const core::Variable& v : env.variables) {
        EXPECT_TRUE(core::isValidVariableName(v.name)) << v.name;
        EXPECT_FALSE(v.secret) << v.name;
    }
    ASSERT_FALSE(env.variables.empty());
    EXPECT_EQ(env.variables.front().name, "base_url");
    EXPECT_EQ(env.variables.front().value, "http://127.0.0.1:8086");

    // Requests: every URL on {{base_url}}, a description and at least one test each.
    const auto requests = allRequests(c);
    EXPECT_EQ(static_cast<int>(requests.size()), kSampleRequests);
    std::map<std::string, const core::RequestItem*> bySlug;
    for (const auto& [path, item] : requests) {
        const std::string where = path.front() + "/" + path.back();
        bySlug[path.back()] = item;
        EXPECT_TRUE(item->request.url.starts_with("{{base_url}}/")) << where;
        EXPECT_TRUE(item->testScript.starts_with("// ")) << where << ": no description";
        EXPECT_NE(item->testScript.find("test(\""), std::string::npos) << where << ": no test";
        EXPECT_NE(item->name, item->slug) << where << ": no display name";
    }

    // Folder 4 has the four auth kinds, both OAuth 2.0 grants against the mock.
    ASSERT_TRUE(bySlug.contains("basic-auth"));
    EXPECT_EQ(bySlug["basic-auth"]->request.auth.kind, core::AuthKind::Basic);
    EXPECT_EQ(bySlug["bearer-token"]->request.auth.kind, core::AuthKind::Bearer);
    EXPECT_EQ(bySlug["api-key"]->request.auth.kind, core::AuthKind::ApiKey);
    EXPECT_EQ(bySlug["api-key"]->request.auth.keyName, "X-API-Key");
    EXPECT_EQ(bySlug["api-key"]->request.auth.keyValue, "mock-key");
    for (const char* slug : {"oauth2-client-credentials", "oauth2-authorization-code"}) {
        ASSERT_TRUE(bySlug.contains(slug)) << slug;
        const core::Auth& auth = bySlug[slug]->request.auth;
        EXPECT_EQ(auth.kind, core::AuthKind::OAuth2) << slug;
        EXPECT_EQ(auth.oauth2.tokenUrl, "{{base_url}}/oauth/token") << slug;
        EXPECT_EQ(auth.oauth2.clientId, "mock-client") << slug;
        EXPECT_EQ(auth.oauth2.clientSecret, "mock-secret") << slug;
    }
    const core::OAuth2Settings& code = bySlug["oauth2-authorization-code"]->request.auth.oauth2;
    EXPECT_EQ(code.grant, core::OAuth2Grant::AuthorizationCode);
    EXPECT_EQ(code.authUrl, "{{base_url}}/oauth/authorize");
    EXPECT_EQ(code.callbackUrl, "http://127.0.0.1:0/callback");
    EXPECT_EQ(bySlug["oauth2-client-credentials"]->request.auth.oauth2.grant,
              core::OAuth2Grant::ClientCredentials);
    // Folder 5 chains pet_id from "Create a pet" into "Get the pet".
    EXPECT_NE(bySlug["create-pet"]->testScript.find(R"(env.set("pet_id")"), std::string::npos);
    EXPECT_EQ(bySlug["get-pet"]->request.url, "{{base_url}}/pets/{{pet_id}}");

    // Saving what was loaded writes nothing: the files are in the app's own format.
    const storage::SaveResult saved = storage::saveCollection(pathOf(dir), c);
    EXPECT_TRUE(saved.ok) << saved.error;
    EXPECT_TRUE(saved.written.empty()) << saved.written.front().generic_string();
    // ... and so does writing it from scratch: the same bytes the app would write.
    const QString fresh = tmp.path() + "/fresh";
    ASSERT_TRUE(storage::writeNewCollection(pathOf(fresh), c).ok);
    EXPECT_EQ(filesIn(fresh), bundled);
}

TEST_F(Samples, CopyOpensWithEnvironment) {
    const QString dir = tmp.path() + "/my samples";
    openSamples(dir);
    ASSERT_NE(session, nullptr) << statusText().toStdString();
    EXPECT_EQ(session->collection().name, "Sample requests");
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>("mock-server"));
    EXPECT_EQ(mr::ui::AppState(*settings).activeEnvironment(CollectionWiring::key(dir)),
              QString("mock-server"));
    FIND(combo, QComboBox, *window, "environmentCombo");
    EXPECT_EQ(combo->currentText(), QString("Mock server"));
    RequestEditor* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    EXPECT_EQ(tabs->pathOf(editor), (core::ItemPath{"1-basics", "get-json"}));
    EXPECT_EQ(statusText(),
              QString("Opened the sample collection; start Tools › Mock Server to send its "
                      "requests"));
    EXPECT_EQ(box("sampleCopyError"), nullptr);

    // Opening changed nothing: the folder still holds exactly the bundled bytes.
    session->flush();
    EXPECT_EQ(filesIn(dir), bundle());
    // No temporary directory is left beside it.
    EXPECT_EQ(entriesOf(tmp.path()).filter("samples").size(), 1)
        << entriesOf(tmp.path()).join(", ").toStdString();

    // The choice is remembered: a new window over the same settings opens it with Mock server.
    window.reset();
    window = std::make_unique<MainWindow>(paths, settings.get());
    tree = window->findChild<CollectionTree*>();
    CollectionSession* reopened = window->openCollection(dir);
    ASSERT_NE(reopened, nullptr);
    EXPECT_EQ(reopened->activeEnvironment(), std::optional<std::string>("mock-server"));
}

TEST_F(Samples, RefusesNonEmptyAndCleansUp) {
    const QString parent = tmp.path() + "/targets";
    ASSERT_TRUE(QDir().mkpath(parent + "/full"));
    {
        QFile note(parent + "/full/notes.txt");
        ASSERT_TRUE(note.open(QIODevice::WriteOnly));
        note.write("mine\n");
    }
    const QStringList before = entriesOf(parent);

    // A folder with a file: refused, nothing written, the message on the status bar and in a box.
    EXPECT_EQ(detail::copySamples(parent + "/full"), QString(detail::kSamplesNeedEmptyFolder));
    openSamples(parent + "/full");
    EXPECT_EQ(statusText(), QString("Choose an empty folder for the samples"));
    QMessageBox* warning = box("sampleCopyError");
    ASSERT_NE(warning, nullptr);
    EXPECT_EQ(warning->text(), QString("Choose an empty folder for the samples"));
    warning->close();
    EXPECT_EQ(entriesOf(parent + "/full"), QStringList{"notes.txt"});
    EXPECT_EQ(readBytes(parent + "/full/notes.txt"), QByteArray("mine\n"));
    EXPECT_EQ(entriesOf(parent), before);
    // A file in place of the folder: refused too.
    EXPECT_EQ(detail::copySamples(parent + "/full/notes.txt"),
              QString(detail::kSamplesNeedEmptyFolder));
    // A hidden file counts.
    ASSERT_TRUE(QDir().mkpath(parent + "/hidden"));
    {
        QFile dot(parent + "/hidden/.keep");
        ASSERT_TRUE(dot.open(QIODevice::WriteOnly));
    }
    EXPECT_EQ(detail::copySamples(parent + "/hidden"), QString(detail::kSamplesNeedEmptyFolder));
    EXPECT_EQ(entriesOf(parent + "/hidden"), QStringList{".keep"});

    // A parent that cannot be written: a new folder there is an error and nothing is left; an
    // existing empty folder there works (the copy never touches anything outside it).
    const QString locked = tmp.path() + "/locked";
    ASSERT_TRUE(QDir().mkpath(locked + "/empty"));
    const auto writable = QFile::permissions(locked);
    ASSERT_TRUE(QFile::setPermissions(locked, QFile::ReadOwner | QFile::ExeOwner));
    bool enforced = false;
    {
        QFile probe(locked + "/probe");
        enforced = !probe.open(QIODevice::WriteOnly);
    }
    if (enforced) {
        const std::optional<QString> error = detail::copySamples(locked + "/new");
        ASSERT_TRUE(error.has_value());
        EXPECT_TRUE(error->startsWith("Could not copy the samples: ")) << error->toStdString();
        EXPECT_EQ(entriesOf(locked), QStringList{"empty"});
        EXPECT_EQ(detail::copySamples(locked + "/empty"), std::nullopt);
        EXPECT_EQ(filesIn(locked + "/empty"), bundle());
        EXPECT_EQ(entriesOf(locked), QStringList{"empty"});
    } else {
        QFile::remove(locked + "/probe"); // running as root, or on a file system without modes
    }
    QFile::setPermissions(locked, writable);

    // An existing empty folder, and a new one whose path has spaces and non-ASCII letters: copied.
    ASSERT_TRUE(QDir().mkpath(parent + "/empty"));
    EXPECT_EQ(detail::copySamples(parent + "/empty"), std::nullopt);
    EXPECT_EQ(filesIn(parent + "/empty"), bundle());
    EXPECT_EQ(entriesOf(parent + "/empty").size(), 9)
        << entriesOf(parent + "/empty").join(", ").toStdString();
    const QString unicode = tmp.path() + QString::fromUtf8("/My Sämples ü/new folder ü");
    ASSERT_TRUE(QDir().mkpath(QFileInfo(unicode).absolutePath()));
    openSamples(unicode);
    ASSERT_NE(session, nullptr) << statusText().toStdString();
    EXPECT_EQ(QFileInfo(unicode).isDir(), true);
    session->flush();
    EXPECT_EQ(filesIn(unicode), bundle());
    const QStringList names = entriesOf(QFileInfo(unicode).absolutePath());
    ASSERT_EQ(names.size(), 1);
    // Compared in NFC: HFS+ returns decomposed names.
    EXPECT_EQ(names.front().normalized(QString::NormalizationForm_C),
              QString::fromUtf8("new folder ü").normalized(QString::NormalizationForm_C));
}

TEST_F(Samples, FailedMoveLeavesTheFolderAsItWas) {
    struct Reset {
        Reset() = default;
        Reset(const Reset&) = delete;
        Reset& operator=(const Reset&) = delete;
        Reset(Reset&&) = delete;
        Reset& operator=(Reset&&) = delete;
        ~Reset() { detail::setSampleMoveFailureForTesting(0); }
    } reset;
    const QString parent = tmp.path() + "/targets";
    ASSERT_TRUE(QDir().mkpath(parent + "/empty"));
    const QStringList before = entriesOf(parent);

    // An existing empty folder: the third entry fails to move in; the two moved ones and the
    // staging directory go, the user's folder stays, empty.
    detail::setSampleMoveFailureForTesting(3);
    const std::optional<QString> error = detail::copySamples(parent + "/empty");
    ASSERT_TRUE(error.has_value());
    EXPECT_EQ(*error, "Could not copy the samples: " + QDir::toNativeSeparators(parent + "/empty") +
                          ": cannot move the samples into place");
    EXPECT_TRUE(QFileInfo(parent + "/empty").isDir());
    EXPECT_TRUE(entriesOf(parent + "/empty").isEmpty())
        << entriesOf(parent + "/empty").join(", ").toStdString();
    EXPECT_EQ(entriesOf(parent), before);

    // A file someone else put into a moved-in folder before the failure is kept, and so is that
    // folder; only the copy's own files go. (Moves in name order: .gitignore, 1-basics, ...)
    ASSERT_TRUE(QDir().mkpath(parent + "/busy"));
    detail::setSampleMoveFailureForTesting(3, [&] {
        QFile stray(parent + "/busy/1-basics/notes.txt");
        ASSERT_TRUE(stray.open(QIODevice::WriteOnly));
        stray.write("mine\n");
    });
    EXPECT_TRUE(detail::copySamples(parent + "/busy").has_value());
    EXPECT_EQ(filesIn(parent + "/busy"),
              (std::map<QString, QByteArray>{{"1-basics/notes.txt", QByteArray("mine\n")}}));
    EXPECT_EQ(entriesOf(parent + "/busy"), QStringList{"1-basics"});
    ASSERT_TRUE(QDir(parent + "/busy").removeRecursively());

    // A new folder: the rename of the staging directory fails; nothing is left.
    detail::setSampleMoveFailureForTesting(1);
    EXPECT_TRUE(detail::copySamples(parent + "/new").has_value());
    EXPECT_EQ(entriesOf(parent), before);

    // The menu shows the error; once moves work again the same folder takes the samples.
    detail::setSampleMoveFailureForTesting(2);
    openSamples(parent + "/empty");
    EXPECT_TRUE(statusText().startsWith("Could not copy the samples: "))
        << statusText().toStdString();
    QMessageBox* warning = box("sampleCopyError");
    ASSERT_NE(warning, nullptr);
    warning->close();
    EXPECT_TRUE(entriesOf(parent + "/empty").isEmpty());
    detail::setSampleMoveFailureForTesting(0);
    EXPECT_EQ(detail::copySamples(parent + "/empty"), std::nullopt);
    EXPECT_EQ(filesIn(parent + "/empty"), bundle());
}

TEST_F(Samples, LeftoverStagingIsNamed) {
    const QString target = tmp.path() + "/again";
    ASSERT_TRUE(QDir().mkpath(target + "/.samples-abc123/1-basics"));
    EXPECT_EQ(detail::copySamples(target),
              QString("Choose an empty folder for the samples (it holds .samples-abc123 from an "
                      "earlier attempt; delete it first)"));
    EXPECT_EQ(entriesOf(target), QStringList{".samples-abc123"});
    // Anything else beside it: the plain refusal.
    {
        QFile other(target + "/notes.txt");
        ASSERT_TRUE(other.open(QIODevice::WriteOnly));
    }
    EXPECT_EQ(detail::copySamples(target), QString(detail::kSamplesNeedEmptyFolder));
    // Once deleted, the folder takes the samples.
    ASSERT_TRUE(QDir(target + "/.samples-abc123").removeRecursively());
    ASSERT_TRUE(QFile::remove(target + "/notes.txt"));
    EXPECT_EQ(detail::copySamples(target), std::nullopt);
}

#ifndef Q_OS_WIN
TEST_F(Samples, CopyHasNormalPermissions) {
    const QString parent = tmp.path() + "/perms";
    ASSERT_TRUE(QDir().mkpath(parent + "/reference"));
    const auto normal = QFile::permissions(parent + "/reference");
    ASSERT_EQ(detail::copySamples(parent + "/new"), std::nullopt);
    EXPECT_EQ(QFile::permissions(parent + "/new"), normal);
    EXPECT_EQ(QFile::permissions(parent + "/new/1-basics"), normal);
}
#endif

TEST_F(Samples, AllPassAgainstTheMock) {
    http::MockServer mock;
    const auto started = mock.start(0);
    ASSERT_TRUE(started.ok) << started.error;
    const std::string baseUrl = "http://127.0.0.1:" + std::to_string(mock.port());
    const QString dir = tmp.path() + "/samples";
    openSamples(dir);
    ASSERT_NE(session, nullptr) << statusText().toStdString();
    ASSERT_TRUE(session->setCurrentValue(std::string("mock-server"), "base_url", baseUrl));

    // Authorization Code needs a token from the login first; the mock approves at once.
    const core::ItemPath codePath{"4-auth", "oauth2-authorization-code"};
    const core::RequestItem* item = core::findRequest(session->collection(), codePath);
    ASSERT_NE(item, nullptr);
    RequestEditor* editor = tabs->openItem(CollectionWiring::key(dir), codePath, *item);
    ASSERT_NE(editor, nullptr);
    auto* parts = editor->findChild<QTabWidget*>("requestPartTabs");
    ASSERT_NE(parts, nullptr);
    parts->setCurrentIndex(kAuthTab);
    FIND(get, QPushButton, *editor, "oauth2GetToken");
    FIND(tokenStatus, QLabel, *editor, "oauth2TokenStatus");
    EXPECT_EQ(tokenStatus->text(), QString("No token"));
    {
        MockBrowser browser;
        browser.install();
        QTest::mouseClick(get, Qt::LeftButton);
        ASSERT_TRUE(waitFor(
            [&] { return tokenStatus->text() == "Expires in 60 min"; },
            [&] { return tokenStatus->text() + " / " + QString::fromStdString(browser.problem()); },
            10000));
        EXPECT_EQ(browser.replies.load(), 1);
        EXPECT_EQ(browser.problem(), "");
    }

    // Run Collection, as the tree's menu does.
    emit tree->runRequested(session, {});
    ASSERT_TRUE(waitFor([] { return !runners().empty(); }, [] { return QString("no runner"); }));
    RunnerWindow* runner = runners().front();
    ASSERT_TRUE(waitFor([&] { return !runner->isRunning(); },
                        [] { return QString("still running"); }, 30000));
    FIND(results, QTreeWidget, *runner, "runResults");
    ASSERT_EQ(results->topLevelItemCount(), kSampleRequests);
    for (int i = 0; i < results->topLevelItemCount(); ++i) {
        const QTreeWidgetItem* row = results->topLevelItem(i);
        const QStringList tests = row->text(3).split('/');
        ASSERT_EQ(tests.size(), 2)
            << row->text(0).toStdString() << ": " << row->text(4).toStdString();
        EXPECT_GE(tests[1].toInt(), 1) << row->text(0).toStdString();
        EXPECT_EQ(tests[0], tests[1])
            << row->text(0).toStdString() << " " << row->text(1).toStdString() << " "
            << row->text(4).toStdString();
        for (int t = 0; t < row->childCount(); ++t) {
            EXPECT_TRUE(row->child(t)->text(4).isEmpty())
                << row->text(0).toStdString() << " › " << row->child(t)->text(0).toStdString()
                << ": " << row->child(t)->text(4).toStdString();
        }
    }
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_TRUE(
        QRegularExpression(
            QString("^%1 requests, (\\d+)/\\1 tests passed, 0 errors$").arg(kSampleRequests))
            .match(summary->text())
            .hasMatch())
        << summary->text().toStdString();
    // The chained id came from the mock.
    EXPECT_EQ(session->localState().environments.at("mock-server").at("pet_id"), "1");
}

TEST_F(Samples, MockStoppedIsAConnectionError) {
    const QString dir = tmp.path() + "/samples";
    openSamples(dir);
    ASSERT_NE(session, nullptr) << statusText().toStdString();
    const std::uint16_t port = freePort(); // nothing listens there: the mock is stopped
    ASSERT_TRUE(session->setCurrentValue(std::string("mock-server"), "base_url",
                                         "http://127.0.0.1:" + std::to_string(port)));
    RequestEditor* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    FIND(send, QPushButton, *editor, "sendButton");
    FIND(response, mr::ui::CodeEditor, *editor, "responseEditor");
    QElapsedTimer timer;
    timer.start();
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(
        waitForContains([&] { return statusText(); }, "Could not connect to 127.0.0.1", 10000));
    EXPECT_LT(timer.elapsed(), 10000);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
    EXPECT_TRUE(response->toPlainText().startsWith("Could not connect to 127.0.0.1"))
        << response->toPlainText().toStdString();
}

TEST_F(Samples, NoEnvironmentUsesTheCollectionBaseUrl) {
    const QString dir = tmp.path() + "/samples";
    openSamples(dir);
    ASSERT_NE(session, nullptr) << statusText().toStdString();
    ASSERT_TRUE(session->setActiveEnvironment(std::nullopt));
    FIND(combo, QComboBox, *window, "environmentCombo");
    EXPECT_EQ(combo->currentText(), QString("No environment"));
    // The collection's base_url (here its current value: a port nothing listens on) resolves.
    const std::uint16_t port = freePort();
    ASSERT_TRUE(session->setCurrentValue(std::nullopt, "base_url",
                                         "http://127.0.0.1:" + std::to_string(port)));
    RequestEditor* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    FIND(send, QPushButton, *editor, "sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitForContains([&] { return statusText(); },
                                QString("Could not connect to 127.0.0.1"), 10000));
    ASSERT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
}

namespace {
/// Slows each file of the sample copy down for the life of the object.
struct SlowCopy {
    explicit SlowCopy(int ms) { detail::setSampleCopyDelayForTesting(ms); }
    SlowCopy(const SlowCopy&) = delete;
    SlowCopy& operator=(const SlowCopy&) = delete;
    SlowCopy(SlowCopy&&) = delete;
    SlowCopy& operator=(SlowCopy&&) = delete;
    ~SlowCopy() { detail::setSampleCopyDelayForTesting(0); }
};
} // namespace

/// The copy runs off the UI thread: the window keeps working (a 10 ms timer keeps ticking) while a
/// slowed-down copy runs, the menu item is off meanwhile, and the collection opens at the end.
TEST_F(Samples, WindowRepaintsDuringASlowCopy) {
    const SlowCopy slow(50);
    const QString dir = tmp.path() + "/slow samples";
    int ticks = 0;
    QTimer timer;
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [&ticks] { ++ticks; });
    timer.start();
    chosen = dir;
    FIND(action, QAction, *window, "actionOpenSampleCollection");
    action->trigger();
    const int ticksAfterTrigger = ticks;
    EXPECT_FALSE(action->isEnabled());
    ASSERT_TRUE(waitFor([&] { return tree->currentSession() != nullptr; },
                        [&] { return statusText(); }, 30000));
    EXPECT_EQ(ticksAfterTrigger, 0); // the trigger returned at once
    EXPECT_GE(ticks, 5);
    EXPECT_TRUE(action->isEnabled());
    session = tree->currentSession();
    EXPECT_EQ(session->collection().name, "Sample requests");
    session->flush();
    EXPECT_EQ(filesIn(dir), bundle());
}

/// Quitting while the copy runs stops it: the new folder is not left half copied (the copy goes to
/// a staging folder beside it first), the staging folder goes too, and nothing throws.
TEST_F(Samples, QuitDuringCopyLeavesNoHalfTarget) {
    const SlowCopy slow(50);
    const QString parent = tmp.path() + "/targets";
    ASSERT_TRUE(QDir().mkpath(parent));
    const QString dir = parent + "/new";
    chosen = dir;
    FIND(action, QAction, *window, "actionOpenSampleCollection");
    action->trigger();
    // Under way: the staging folder beside the target holds some files already.
    ASSERT_TRUE(waitFor(
        [&] {
            const QStringList staging = entriesOf(parent).filter("-samples-");
            return !staging.isEmpty() && !filesIn(parent + "/" + staging.front()).empty();
        },
        [&] { return entriesOf(parent).join(", "); }, 10000));
    tabs = nullptr;
    tree = nullptr;
    EXPECT_NO_THROW(window.reset());
    EXPECT_FALSE(QFileInfo::exists(dir));
    EXPECT_TRUE(entriesOf(parent).isEmpty()) << entriesOf(parent).join(", ").toStdString();
}
