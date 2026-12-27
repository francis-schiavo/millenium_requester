#include "collection_wiring.h"
#include "manual_window.h"
#include "mr/core/collection.h"
#include "mr/storage/store.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/runner_window.h"
#include "run_plan.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <atomic>
#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <string>
#include <test_server.h>
#include <utility>
#include <vector>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionTree;
using mr::ui::MainWindow;
using mr::ui::RunnerWindow;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

/// A request of the collection under test.
struct Spec {
    std::string name;
    std::string url;
    std::string tests{};
    std::string header{}; // "X-T: {{token}}" style, empty for none
};

/// Every tracked file under `dir` (not `*.local.yaml`) with its bytes and modification time.
std::map<QString, std::pair<QByteArray, QDateTime>> trackedFiles(const QString& dir) {
    std::map<QString, std::pair<QByteArray, QDateTime>> files;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(".local.yaml")) {
            continue;
        }
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            files[QDir(dir).relativeFilePath(path)] = {file.readAll(),
                                                       QFileInfo(path).lastModified()};
        }
    }
    return files;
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

/// What the server saw.
struct Seen {
    std::atomic<int> ok{0};
    std::atomic<int> slow{0};
    std::atomic<int> held{0};
    std::atomic<bool> release{false};
    std::mutex mutex;
    std::string token;

    void attach(TestServer& server) {
        server.server().Get("/ok", [this](const httplib::Request& req, httplib::Response& res) {
            {
                const std::scoped_lock lock(mutex);
                token = req.get_header_value("X-T");
            }
            ++ok;
            res.set_content(R"({"token":"abc"})", "application/json");
        });
        server.server().Get("/hold",
                            [this, &server](const httplib::Request&, httplib::Response& res) {
                                ++held;
                                while (!release) {
                                    server.sleepInterruptibly(std::chrono::milliseconds(10));
                                }
                                res.set_content("held", "text/plain");
                            });
        server.server().Get("/slow",
                            [this, &server](const httplib::Request&, httplib::Response& res) {
                                ++slow;
                                server.sleepInterruptibly(std::chrono::milliseconds(4000));
                                res.set_content("late", "text/plain");
                            });
    }

    [[nodiscard]] std::string seenToken() {
        const std::scoped_lock lock(mutex);
        return token;
    }
};

class Runner : public ::testing::Test {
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
        dir = tmp.path() + "/pets";
    }

    /// Writes "Pets API" (environment Dev with variable `token` = "none", folder "Pets" holding
    /// `specs`, collection-level pre-request script `pre`) and opens it with Dev active.
    void open(const std::vector<Spec>& specs, const std::string& pre = {}) {
        core::Collection c;
        c.name = "Pets API";
        c.root.preRequestScript = pre;
        c.environments.push_back(
            {.slug = "dev",
             .name = "Dev",
             .variables = {core::Variable{.name = "token", .value = "none", .secret = false}}});
        const auto folder = core::addFolder(c, {}, "Pets");
        ASSERT_TRUE(folder.has_value());
        pets = *folder;
        for (const Spec& spec : specs) {
            core::Request request;
            request.url = spec.url;
            if (!spec.header.empty()) {
                request.headers.push_back({.name = "X-T", .value = "{{token}}", .enabled = true});
            }
            const auto path = core::addRequest(c, *folder, spec.name, request);
            ASSERT_TRUE(path.has_value());
            core::findRequest(c, *path)->testScript = spec.tests;
        }
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
        ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), c).ok);
        session = window->openCollection(dir);
        ASSERT_NE(session, nullptr);
        ASSERT_TRUE(session->setActiveEnvironment("dev"));
    }

    /// Runs `folder` and returns the runner window once it exists.
    RunnerWindow* run(const core::ItemPath& folder) {
        emit tree->runRequested(session, folder);
        EXPECT_TRUE(
            waitFor([&] { return !runners().empty(); }, [] { return QString("no runner"); }));
        return runners().empty() ? nullptr : runners().front();
    }

    static bool waitDone(RunnerWindow* runner) {
        return static_cast<bool>(waitFor([&] { return !runner->isRunning(); },
                                         [] { return QString("still running"); }, 15000));
    }

    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    CollectionTree* tree = nullptr;
    CollectionSession* session = nullptr;
    QString dir;
    core::ItemPath pets;
};

} // namespace

TEST(RunPlan, RunOrderIsDisplayOrder) {
    const auto folder = [](const char* slug, const char* name) {
        core::Folder f;
        f.slug = slug;
        f.name = name;
        return f;
    };
    const auto request = [](const char* slug, const char* name) {
        core::RequestItem r;
        r.slug = slug;
        r.name = name;
        return r;
    };
    core::Folder root;
    root.folders.push_back(folder("sub", "Sub"));
    root.requests.push_back(request("a", "A"));
    root.requests.push_back(request("b", "B"));
    root.folders[0].requests.push_back(request("x", "X"));
    root.folders[0].requests.push_back(request("y", "Y"));
    root.order = {"a", "sub", "b"};
    const std::vector<core::ItemPath> expected{{"a"}, {"sub", "x"}, {"sub", "y"}, {"b"}};
    EXPECT_EQ(mr::ui::detail::runOrder(root, {}), expected);
    EXPECT_EQ(mr::ui::detail::runOrder(root.folders[0], {"sub"}),
              (std::vector<core::ItemPath>{{"sub", "x"}, {"sub", "y"}}));
}

TEST_F(Runner, RunShowsResultsPerTest) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/ok"), .tests = R"(test("a ok", () => {}))"},
          {.name = "b",
           .url = server.url("/ok"),
           .tests = R"(test("b fails", () => { throw new Error("nope"); }))"},
          {.name = "c", .url = server.url("/ok"), .tests = R"(test("c ok", () => {}))"}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    EXPECT_EQ(runner->windowTitle(), QString::fromUtf8("Run: Pets \xE2\x80\x94 Dev"));
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_EQ(summary->text(), "3 requests, 2/3 tests passed, 0 errors");
    FIND(results, QTreeWidget, *runner, "runResults");
    ASSERT_EQ(results->topLevelItemCount(), 3);
    EXPECT_TRUE(results->topLevelItem(0)->text(0).contains("GET  a"));
    EXPECT_TRUE(results->topLevelItem(0)->text(1).startsWith("200"));
    EXPECT_EQ(results->topLevelItem(1)->text(3), "0/1");
    ASSERT_EQ(results->topLevelItem(1)->childCount(), 1);
    const QString child = results->topLevelItem(1)->child(0)->text(0);
    EXPECT_TRUE(child.contains(QString::fromUtf8("\xE2\x9C\x97")) && child.contains("b fails"))
        << child.toStdString();
    EXPECT_TRUE(results->topLevelItem(1)->child(0)->text(4).contains("nope"));
    EXPECT_EQ(seen.ok.load(), 3);
}

TEST_F(Runner, RunCollectionWindowTitleWithoutFolder) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/ok")}});
    RunnerWindow* runner = run({});
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    EXPECT_EQ(runner->windowTitle(), QString::fromUtf8("Run: Pets API \xE2\x80\x94 Dev"));
}

TEST_F(Runner, TokenFromFirstRequestFlowsToSecond) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a-login",
           .url = server.url("/ok"),
           .tests = R"(env.set("token", res.json().token);)"},
          {.name = "b-use", .url = server.url("/ok"), .header = "X-T"}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    EXPECT_EQ(seen.seenToken(), "abc");
}

TEST_F(Runner, ErrorsDoNotStopTheRun) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/ok")},
          {.name = "b", .url = server.url("/ok?x={{x}}")},
          {.name = "c", .url = server.url("/ok")}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    FIND(results, QTreeWidget, *runner, "runResults");
    ASSERT_EQ(results->topLevelItemCount(), 3);
    EXPECT_EQ(results->topLevelItem(1)->text(4), "Unresolved variable: x");
    EXPECT_EQ(results->topLevelItem(1)->text(2), QString::fromUtf8("\xE2\x80\x94"));
    EXPECT_TRUE(results->topLevelItem(2)->text(1).startsWith("200"));
    EXPECT_EQ(seen.ok.load(), 2);
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_EQ(summary->text(), "3 requests, 0/0 tests passed, 1 error");
}

TEST_F(Runner, RenameDuringRunStillSends) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/hold")},
          {.name = "b", .url = server.url("/ok")},
          {.name = "c", .url = server.url("/ok")}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitFor([&] { return seen.held.load() == 1; },
                        [] { return QString("held request not reached"); }));
    core::ItemPath third = pets;
    third.push_back("c");
    const auto renamed = session->renameItem(third, "gamma");
    seen.release = true;
    ASSERT_TRUE(renamed.has_value());
    ASSERT_TRUE(waitDone(runner));
    FIND(results, QTreeWidget, *runner, "runResults");
    ASSERT_EQ(results->topLevelItemCount(), 3);
    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(results->topLevelItem(i)->text(1).startsWith("200"))
            << i << ": " << results->topLevelItem(i)->text(4).toStdString();
    }
    EXPECT_TRUE(results->topLevelItem(2)->text(0).endsWith("gamma"))
        << results->topLevelItem(2)->text(0).toStdString();
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_EQ(summary->text(), "3 requests, 0/0 tests passed, 0 errors");
}

TEST_F(Runner, FolderRenameDuringRunStillSends) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/hold")},
          {.name = "b", .url = server.url("/ok")},
          {.name = "c", .url = server.url("/ok")}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitFor([&] { return seen.held.load() == 1; },
                        [] { return QString("held request not reached"); }));
    const auto renamed = session->renameItem(pets, "Cats");
    seen.release = true;
    ASSERT_TRUE(renamed.has_value());
    ASSERT_TRUE(waitDone(runner));
    FIND(results, QTreeWidget, *runner, "runResults");
    ASSERT_EQ(results->topLevelItemCount(), 3);
    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(results->topLevelItem(i)->text(1).startsWith("200"))
            << i << ": " << results->topLevelItem(i)->text(4).toStdString();
    }
    EXPECT_TRUE(runner->windowTitle().contains("Cats")) << runner->windowTitle().toStdString();
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_EQ(summary->text(), "3 requests, 0/0 tests passed, 0 errors");

    // Run Again finds the renamed folder.
    FIND(again, QPushButton, *runner, "runAgainButton");
    QTest::mouseClick(again, Qt::LeftButton);
    ASSERT_TRUE(waitDone(runner));
    ASSERT_EQ(results->topLevelItemCount(), 3);
    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(results->topLevelItem(i)->text(1).startsWith("200")) << i;
    }
    EXPECT_EQ(summary->text(), "3 requests, 0/0 tests passed, 0 errors");
}

TEST_F(Runner, StopMarksRestNotRun) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a",
           .url = server.url("/ok"),
           .tests = R"(test("a ok", () => {}); env.set("token", "kept");)"},
          {.name = "b", .url = server.url("/slow"), .tests = R"(test("b ok", () => {}))"},
          {.name = "c", .url = server.url("/ok")},
          {.name = "d", .url = server.url("/ok")}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitFor([&] { return seen.slow.load() == 1; },
                        [] { return QString("slow request not reached"); }));
    FIND(stop, QPushButton, *runner, "stopButton");
    QTest::mouseClick(stop, Qt::LeftButton);
    ASSERT_TRUE(waitDone(runner));
    FIND(results, QTreeWidget, *runner, "runResults");
    EXPECT_TRUE(results->topLevelItem(0)->text(1).startsWith("200"));
    EXPECT_EQ(results->topLevelItem(1)->text(1), "Cancelled");
    EXPECT_EQ(results->topLevelItem(2)->text(1), "Not run");
    EXPECT_EQ(results->topLevelItem(3)->text(1), "Not run");
    EXPECT_EQ(seen.ok.load(), 1);
    EXPECT_EQ(session->localState().environments.at("dev").at("token"), "kept");
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_TRUE(summary->text().startsWith("4 requests, 1/1 tests passed, 0 errors"))
        << summary->text().toStdString();
    FIND(again, QPushButton, *runner, "runAgainButton");
    EXPECT_TRUE(again->isEnabled());
    EXPECT_FALSE(stop->isEnabled());
}

TEST_F(Runner, StopDuringTestsScriptMarksCancelled) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a",
           .url = server.url("/ok"),
           .tests = R"(test("t", () => {}); while (true) {})"},
          {.name = "b", .url = server.url("/ok")}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitFor([&] { return seen.ok.load() == 1; },
                        [] { return QString("first request not reached"); }));
    FIND(stop, QPushButton, *runner, "stopButton");
    QTest::mouseClick(stop, Qt::LeftButton);
    ASSERT_TRUE(waitDone(runner));
    FIND(results, QTreeWidget, *runner, "runResults");
    EXPECT_EQ(results->topLevelItem(0)->text(1), "Cancelled");
    EXPECT_EQ(results->topLevelItem(0)->childCount(), 0);
    EXPECT_EQ(results->topLevelItem(1)->text(1), "Not run");
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_EQ(summary->text(), "2 requests, 0/0 tests passed, 0 errors, 1 not run");
}

TEST_F(Runner, RealScriptFailureIsNotCancelled) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/ok"), .tests = "null.x;"}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    FIND(results, QTreeWidget, *runner, "runResults");
    EXPECT_TRUE(results->topLevelItem(0)->text(1).startsWith("200"));
    EXPECT_EQ(results->topLevelItem(0)->childCount(), 1);
}

TEST_F(Runner, ClosingMainWindowStopsRunAndWritesNothing) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/slow")},
          {.name = "b", .url = server.url("/ok"), .tests = R"(env.set("token", "late");)"}});
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitFor([&] { return seen.slow.load() == 1; },
                        [] { return QString("slow request not reached"); }));
    const QString local = dir + "/environments/dev.local.yaml";
    const QDateTime before = QFileInfo(local).lastModified();
    const bool existed = QFile::exists(local);
    window->close();
    EXPECT_TRUE(runners().empty());
    QTest::qWait(300);
    EXPECT_EQ(QFile::exists(local), existed);
    if (existed) {
        EXPECT_EQ(QFileInfo(local).lastModified(), before);
    }
    EXPECT_EQ(seen.ok.load(), 0);
}

TEST_F(Runner, SecondRunOfIdleRunnerRetargets) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/ok")}});
    // A request outside the folder: the collection runs two requests, the folder one.
    const auto outside = session->addRequest({}, "b");
    ASSERT_TRUE(outside.has_value());
    core::RequestItem item = *core::findRequest(session->collection(), *outside);
    item.request.url = server.url("/ok");
    session->updateRequest(*outside, item);
    RunnerWindow* first = run(pets);
    ASSERT_NE(first, nullptr);
    ASSERT_TRUE(waitDone(first));
    ASSERT_EQ(seen.ok.load(), 1);
    emit tree->runRequested(session, {});
    EXPECT_EQ(runners().size(), 1U);
    EXPECT_EQ(first->windowTitle(), QString::fromUtf8("Run: Pets API \xE2\x80\x94 Dev"));
    // A rerun of the folder would send one more request; the collection sends two.
    ASSERT_TRUE(waitFor([&] { return seen.ok.load() >= 3 && !first->isRunning(); },
                        [&] { return QString("%1 requests").arg(seen.ok.load()); }));
    EXPECT_EQ(seen.ok.load(), 3);
    FIND(results, QTreeWidget, *first, "runResults");
    ASSERT_EQ(results->topLevelItemCount(), 2);
    EXPECT_TRUE(results->topLevelItem(0)->text(0).contains("GET  a"))
        << results->topLevelItem(0)->text(0).toStdString();
    EXPECT_TRUE(results->topLevelItem(1)->text(0).contains("GET  b"))
        << results->topLevelItem(1)->text(0).toStdString();
}

TEST_F(Runner, RunNeverTouchesTrackedFiles) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a",
           .url = server.url("/ok"),
           .tests = R"(env.set("token", "t1"); collection.set("c", "1"); globals.set("g", "1");)"},
          {.name = "b", .url = server.url("/ok"), .header = "X-T"}},
         R"(env.set("pre", "1");)");
    const auto before = trackedFiles(dir);
    ASSERT_FALSE(before.empty());
    RunnerWindow* runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    EXPECT_EQ(seen.seenToken(), "t1");
    EXPECT_EQ(trackedFiles(dir), before);
    EXPECT_TRUE(QFile::exists(dir + "/environments/dev.local.yaml"));
}

TEST_F(Runner, SecondRunFocusesWindow) {
    Seen seen;
    TestServer server;
    seen.attach(server);
    open({{.name = "a", .url = server.url("/ok")}});
    RunnerWindow* first = run(pets);
    ASSERT_NE(first, nullptr);
    emit tree->runRequested(session, {});
    emit tree->runRequested(session, pets);
    EXPECT_EQ(runners().size(), 1U);
    ASSERT_TRUE(waitDone(first));
    EXPECT_EQ(seen.ok.load(), 1);
}

TEST_F(Runner, ManualOpenedFromTheRunnerOutlivesIt) {
    TestServer server;
    open({{.name = "a", .url = server.url("/ok")}});
    QPointer<RunnerWindow> runner = run(pets);
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    QTest::keyClick(runner, Qt::Key_F1);
    ASSERT_TRUE(waitFor([] { return mr::ui::ManualWindow::current() != nullptr; },
                        [] { return QString("no manual"); }));
    QPointer<mr::ui::ManualWindow> manual = mr::ui::ManualWindow::current();
    EXPECT_EQ(manual->parentWidget(), window.get());
    runner->close();
    ASSERT_TRUE(waitFor([&] { return runner.isNull(); }, [] { return QString("runner open"); }));
    ASSERT_FALSE(manual.isNull());
    EXPECT_TRUE(manual->isVisible());
}

TEST_F(Runner, EachRequestHasItsOwnContext) {
    std::mutex mutex;
    std::vector<std::string> sent;
    TestServer server;
    server.server().Get(R"(/dir/(.*))", [&](const httplib::Request& req, httplib::Response& res) {
        {
            const std::scoped_lock lock(mutex);
            sent.push_back(req.matches[1].str());
        }
        res.set_content("ok", "text/plain");
    });
    core::Collection c;
    c.name = "Pets API";
    for (const char* name : {"Pets", "Toys"}) {
        const auto folder = core::addFolder(c, {}, name);
        ASSERT_TRUE(folder.has_value());
        core::Request request;
        request.url = server.url("/dir/") + "{{ParentDir(0)}}";
        ASSERT_TRUE(core::addRequest(c, *folder, "get", request).has_value());
    }
    ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
    ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), c).ok);
    session = window->openCollection(dir);
    ASSERT_NE(session, nullptr);
    RunnerWindow* runner = run({});
    ASSERT_NE(runner, nullptr);
    ASSERT_TRUE(waitDone(runner));
    FIND(summary, QLabel, *runner, "runSummary");
    EXPECT_EQ(summary->text(), "2 requests, 0/0 tests passed, 0 errors");
    const std::scoped_lock lock(mutex);
    EXPECT_EQ(sent, (std::vector<std::string>{"Pets", "Toys"}));
}
