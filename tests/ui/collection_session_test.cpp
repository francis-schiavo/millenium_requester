#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "tree_watch_reports.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <memory>
#include <mr/storage/store.h>
#include <qt_wait.h>
#include <thread>
#include <vector>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

namespace core = mr::core;
using Session = mr::ui::CollectionSession;

QString readText(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.readAll());
}

void writeText(const QString& path, const QString& text) {
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate)) << path.toStdString();
    f.write(text.toUtf8());
}

QString describePath(const core::ItemPath& path) {
    QStringList parts;
    for (const auto& s : path) {
        parts << QString::fromStdString(s);
    }
    return parts.join('/');
}

/// A new collection "Pets" in a temp dir with one request "List pets" (GET /old).
class CollectionSession : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        QString error;
        session = Session::create(dir, "Pets", error);
        ASSERT_NE(session, nullptr) << error.toStdString();
        connectSignals();
        const auto path = session->addRequest({}, "List pets");
        ASSERT_TRUE(path.has_value()) << problems.join('\n').toStdString();
        listPets = *path;
        core::RequestItem item = *core::findRequest(session->collection(), listPets);
        item.request.url = "http://127.0.0.1/old";
        session->updateRequest(listPets, item);
        ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
        ASSERT_TRUE(readText(file("list-pets.request.yaml")).contains("/old"));
        ASSERT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
        saves = 0;
        structureChanges = 0;
    }

    /// Records the session's signals in the members below.
    void connectSignals() {
        QObject::connect(session.get(), &Session::problem,
                         [this](const QString& m) { problems << m; });
        QObject::connect(session.get(), &Session::saved, [this] { ++saves; });
        QObject::connect(session.get(), &Session::structureChanged, [this] { ++structureChanges; });
        QObject::connect(session.get(), &Session::requestChangedOnDisk,
                         [this](const core::ItemPath& p) { changedOnDisk.push_back(p); });
    }

    [[nodiscard]] QString file(const QString& rel) const { return dir + "/" + rel; }

    void editUrl(const core::ItemPath& path, const std::string& url) {
        core::RequestItem item = *core::findRequest(session->collection(), path);
        item.request.url = url;
        session->updateRequest(path, item);
    }

    [[nodiscard]] std::string urlOf(const core::ItemPath& path) const {
        const auto* r = core::findRequest(session->collection(), path);
        return r == nullptr ? "<missing>" : r->request.url;
    }

    QTemporaryDir tmp;
    QString dir;
    std::unique_ptr<Session> session;
    core::ItemPath listPets;
    QStringList problems;
    int saves = 0;
    int structureChanges = 0;
    std::vector<core::ItemPath> changedOnDisk;
};

} // namespace

TEST_F(CollectionSession, CreateOpenAndWarnings) {
    QTemporaryDir scratch;
    ASSERT_TRUE(scratch.isValid());
    const QString where = scratch.path() + "/créé";
    QString err;
    {
        auto created = Session::create(where, "Pet store", err);
        ASSERT_NE(created, nullptr) << err.toStdString();
        EXPECT_EQ(created->collection().name, "Pet store");
        EXPECT_EQ(created->directory(), where);
        EXPECT_TRUE(created->warnings().isEmpty());
    }
    writeText(where + "/broken.request.yaml", "name: [unclosed\n");
    auto opened = Session::open(where, err);
    ASSERT_NE(opened, nullptr) << err.toStdString();
    EXPECT_EQ(opened->collection().name, "Pet store");
    ASSERT_FALSE(opened->warnings().isEmpty());
    EXPECT_TRUE(opened->warnings().join('\n').contains("broken.request.yaml"));

    auto missing = Session::open(scratch.path() + "/nope", err);
    EXPECT_EQ(missing, nullptr);
    EXPECT_FALSE(err.isEmpty());
}

TEST_F(CollectionSession, AutosaveAfterDelay) {
    editUrl(listPets, "http://127.0.0.1/new");
    EXPECT_TRUE(session->hasPendingSave());
    EXPECT_FALSE(readText(file("list-pets.request.yaml")).contains("/new"));
    EXPECT_TRUE(
        waitForContains([this] { return readText(file("list-pets.request.yaml")); }, "/new", 2000));
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(CollectionSession, EditsCoalesceIntoOneSave) {
    for (int i = 0; i < 5; ++i) {
        editUrl(listPets, "http://127.0.0.1/v" + std::to_string(i));
        QTest::qWait(50);
    }
    EXPECT_TRUE(waitFor([this] { return saves > 0; }, [this] { return QString::number(saves); }));
    QTest::qWait(700);
    EXPECT_EQ(saves, 1);
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/v4"));
}

TEST_F(CollectionSession, FlushSavesImmediately) {
    editUrl(listPets, "http://127.0.0.1/flushed");
    EXPECT_TRUE(session->flush());
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/flushed"));
    EXPECT_FALSE(session->hasPendingSave());
    EXPECT_EQ(saves, 1);
}

TEST_F(CollectionSession, RenameMovesFilesAndEmitsItemMoved) {
    core::ItemPath from;
    core::ItemPath to;
    QObject::connect(session.get(), &Session::itemMoved,
                     [&](const core::ItemPath& f, const core::ItemPath& t) {
                         from = f;
                         to = t;
                     });
    const auto renamed = session->renameItem(listPets, "All pets");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_EQ(*renamed, core::ItemPath{"all-pets"});
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.request.yaml")));
    EXPECT_TRUE(readText(file("all-pets.request.yaml")).contains("/old"));
    EXPECT_EQ(from, listPets);
    EXPECT_EQ(to, *renamed);
    EXPECT_EQ(core::findRequest(session->collection(), *renamed)->name, "All pets");
}

TEST_F(CollectionSession, RenameFolderKeepsPendingEditsOfItsRequests) {
    const auto folder = session->addFolder({}, "Old folder");
    ASSERT_TRUE(folder.has_value());
    const auto req = session->addRequest(*folder, "Inner");
    ASSERT_TRUE(req.has_value());
    editUrl(*req, "http://127.0.0.1/inner");
    const auto renamed = session->renameItem(*folder, "New folder");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_FALSE(QFileInfo::exists(file("old-folder")));
    EXPECT_TRUE(readText(file("new-folder/inner.request.yaml")).contains("/inner"));
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(CollectionSession, RemoveDeletesFilesAndEmits) {
    core::ItemPath removed;
    QObject::connect(session.get(), &Session::itemRemoved,
                     [&](const core::ItemPath& p) { removed = p; });
    writeText(file("list-pets.test.js"), "test();\n");
    ASSERT_TRUE(waitFor(
        [this] {
            return core::findRequest(session->collection(), listPets)->testScript == "test();\n";
        },
        [] { return QString("test script not reloaded"); }));
    EXPECT_TRUE(session->removeItem(listPets));
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.request.yaml")));
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.test.js")));
    EXPECT_EQ(removed, listPets);
    EXPECT_EQ(core::findRequest(session->collection(), listPets), nullptr);
    EXPECT_FALSE(readText(file("collection.yaml")).contains("list-pets"));
    EXPECT_FALSE(session->removeItem({"nope"}));
}

TEST_F(CollectionSession, RemoveFolderReportsKeptFiles) {
    const auto folder = session->addFolder({}, "Notes");
    ASSERT_TRUE(folder.has_value());
    writeText(file("notes/readme.txt"), "mine\n");
    EXPECT_TRUE(session->removeItem(*folder));
    EXPECT_TRUE(QFileInfo::exists(file("notes/readme.txt")));
    EXPECT_FALSE(QFileInfo::exists(file("notes/folder.yaml")));
    EXPECT_TRUE(
        problems.join('\n').contains("Kept files the app could not read or did not create: "))
        << problems.join('\n').toStdString();
    EXPECT_TRUE(problems.join('\n').contains("readme.txt"));
}

TEST_F(CollectionSession, DuplicateWritesCopy) {
    const auto copy = session->duplicateRequest(listPets);
    ASSERT_TRUE(copy.has_value());
    EXPECT_EQ(*copy, core::ItemPath{"list-pets-copy"});
    EXPECT_TRUE(readText(file("list-pets-copy.request.yaml")).contains("/old"));
}

namespace {

/// Adds folder "Dogs" with a request "Rex" (GET /rex), folder scripts and Bearer auth; saved.
core::ItemPath addDogs(Session& session) {
    const auto dogs = session.addFolder({}, "Dogs");
    EXPECT_TRUE(dogs.has_value());
    const auto rex = session.addRequest(*dogs, "Rex");
    EXPECT_TRUE(rex.has_value());
    core::RequestItem item = *core::findRequest(session.collection(), *rex);
    item.request.url = "http://127.0.0.1/rex";
    session.updateRequest(*rex, item);
    EXPECT_TRUE(session.updateFolderScripts(*dogs, "pre();\n", "test();\n"));
    core::Auth auth;
    auth.kind = core::AuthKind::Bearer;
    auth.token = "{{token}}";
    EXPECT_TRUE(session.updateFolderSettings(*dogs, auth, {}));
    EXPECT_TRUE(session.flush());
    return *dogs;
}

} // namespace

TEST_F(CollectionSession, DuplicateFolderWritesTree) {
    const auto dogs = addDogs(*session);
    const QString folderYaml = readText(file("dogs/folder.yaml"));
    const QString rexYaml = readText(file("dogs/rex.request.yaml"));
    const auto copy = session->duplicateFolder(dogs);
    ASSERT_TRUE(copy.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*copy, core::ItemPath{"dogs-copy"});
    ASSERT_TRUE(session->flush());
    EXPECT_TRUE(readText(file("dogs-copy/folder.yaml")).contains("Dogs copy"));
    EXPECT_TRUE(readText(file("dogs-copy/folder.yaml")).contains("{{token}}"));
    EXPECT_EQ(readText(file("dogs-copy/rex.request.yaml")), rexYaml);
    EXPECT_EQ(readText(file("dogs-copy/_folder.pre.js")), "pre();\n");
    EXPECT_EQ(readText(file("dogs-copy/_folder.test.js")), "test();\n");
    EXPECT_EQ(readText(file("dogs/folder.yaml")), folderYaml);
    EXPECT_EQ(readText(file("dogs/rex.request.yaml")), rexYaml);
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

TEST_F(CollectionSession, DuplicateFolderSkipsStrayFilesAndNames) {
    const auto dogs = addDogs(*session);
    writeText(file("dogs/notes.txt"), "mine\n");
    QDir(dir).mkpath("dogs-copy");
    const auto copy = session->duplicateFolder(dogs);
    ASSERT_TRUE(copy.has_value()) << problems.join('\n').toStdString();
    ASSERT_TRUE(session->flush());
    EXPECT_NE(copy->back(), "dogs-copy");
    const QString copyDir = file(QString::fromStdString(copy->back()));
    EXPECT_TRUE(QFileInfo::exists(copyDir + "/rex.request.yaml"));
    EXPECT_FALSE(QFileInfo::exists(copyDir + "/notes.txt"));
    EXPECT_TRUE(QDir(file("dogs-copy")).isEmpty());
    EXPECT_EQ(readText(file("dogs/notes.txt")), "mine\n");
}

TEST_F(CollectionSession, DuplicateFolderRootRefused) {
    const QString collectionYaml = readText(file("collection.yaml"));
    EXPECT_FALSE(session->duplicateFolder({}).has_value());
    EXPECT_FALSE(session->duplicateFolder(listPets).has_value()); // a request
    ASSERT_TRUE(session->flush());
    EXPECT_EQ(readText(file("collection.yaml")), collectionYaml);
}

TEST_F(CollectionSession, OwnSaveDoesNotTriggerReload) {
    editUrl(listPets, "http://127.0.0.1/own");
    ASSERT_TRUE(waitFor([this] { return saves == 1; }, [this] { return QString::number(saves); }));
    // Keep typing right after the save: the watcher's reload must neither report a change nor
    // take these keystrokes away.
    editUrl(listPets, "http://127.0.0.1/own-typing");
    QTest::qWait(150);
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/own-typing");
    QTest::qWait(1000);
    EXPECT_EQ(structureChanges, 0);
    EXPECT_TRUE(changedOnDisk.empty());
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/own-typing");
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/own-typing"));
}

TEST_F(CollectionSession, ExternalEditReloads) {
    writeText(file("list-pets.request.yaml"),
              "name: List pets\nmethod: GET\nurl: http://127.0.0.1/external\n");
    EXPECT_TRUE(waitFor([this] { return !changedOnDisk.empty(); },
                        [this] { return QString::fromStdString(urlOf(listPets)); }));
    ASSERT_FALSE(changedOnDisk.empty());
    EXPECT_EQ(changedOnDisk.front(), listPets);
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/external");
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(CollectionSession, ExternalReplaceByRenameIsSeenTwice) {
    // Editors save by writing a temp file and renaming it over the original.
    for (const char* url : {"http://127.0.0.1/first", "http://127.0.0.1/second"}) {
        const QString tmpFile = file(".list-pets.swp");
        writeText(tmpFile, QString("name: List pets\nurl: %1\n").arg(url));
        QFile::remove(file("list-pets.request.yaml"));
        ASSERT_TRUE(QFile::rename(tmpFile, file("list-pets.request.yaml")));
        EXPECT_TRUE(waitFor([&] { return urlOf(listPets) == url; },
                            [this] { return QString::fromStdString(urlOf(listPets)); }));
    }
}

TEST_F(CollectionSession, ExternalNewFileAppearsInTree) {
    writeText(file("x.request.yaml"), "name: X\nmethod: POST\nurl: http://127.0.0.1/x\n");
    EXPECT_TRUE(waitFor(
        [this] {
            return structureChanges > 0 &&
                   core::findRequest(session->collection(), {"x"}) != nullptr;
        },
        [this] { return QString::number(structureChanges); }));
    EXPECT_EQ(urlOf({"x"}), "http://127.0.0.1/x");
}

TEST_F(CollectionSession, LocalEditWinsOverConcurrentExternalChange) {
    editUrl(listPets, "http://127.0.0.1/local");
    writeText(file("list-pets.request.yaml"),
              "name: List pets\nmethod: GET\nurl: http://127.0.0.1/external\n");
    EXPECT_TRUE(waitForContains([this] { return problems.join('\n'); }, "your edits were kept"));
    EXPECT_TRUE(problems.join('\n').contains("List pets changed on disk"));
    EXPECT_TRUE(
        waitForContains([this] { return readText(file("list-pets.request.yaml")); }, "/local"));
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/local");
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(CollectionSession, ExternalChangeOfOtherFileKeepsLocalEdit) {
    const auto other = session->addRequest({}, "Other");
    ASSERT_TRUE(other.has_value());
    editUrl(listPets, "http://127.0.0.1/local");
    writeText(file("other.request.yaml"), "name: Other\nurl: http://127.0.0.1/ext-other\n");
    EXPECT_TRUE(waitFor([this, &other] { return urlOf(*other) == "http://127.0.0.1/ext-other"; },
                        [this, &other] { return QString::fromStdString(urlOf(*other)); }));
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/local");
    EXPECT_TRUE(
        waitForContains([this] { return readText(file("list-pets.request.yaml")); }, "/local"));
    EXPECT_TRUE(readText(file("other.request.yaml")).contains("/ext-other"));
    EXPECT_FALSE(problems.join('\n').contains("your edits were kept"));
}

TEST_F(CollectionSession, ExternalDeleteOfEditedRequestKeepsEdits) {
    editUrl(listPets, "http://127.0.0.1/local");
    ASSERT_TRUE(QFile::remove(file("list-pets.request.yaml")));
    EXPECT_TRUE(waitForContains([this] { return problems.join('\n'); },
                                "List pets was deleted on disk; your edits were kept"));
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/local");
    EXPECT_TRUE(
        waitForContains([this] { return readText(file("list-pets.request.yaml")); }, "/local"));
}

TEST_F(CollectionSession, ExternalDeleteWithoutEditsRemovesFromModel) {
    ASSERT_TRUE(QFile::remove(file("list-pets.request.yaml")));
    EXPECT_TRUE(
        waitFor([this] { return core::findRequest(session->collection(), listPets) == nullptr; },
                [this] { return QString::fromStdString(urlOf(listPets)); }));
    EXPECT_GT(structureChanges, 0);
}

TEST_F(CollectionSession, ReportsCollectionRemovedOnDisk) {
    ASSERT_TRUE(QDir(dir).removeRecursively());
    EXPECT_TRUE(waitForContains([this] { return problems.join('\n'); }, "no longer available"));
    EXPECT_NE(core::findRequest(session->collection(), listPets), nullptr);
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/old");
    // Edits stay in memory; nothing is written and the folder is not recreated.
    editUrl(listPets, "http://127.0.0.1/after");
    EXPECT_TRUE(session->hasPendingSave());
    EXPECT_FALSE(session->flush());
    EXPECT_EQ(session->addRequest({}, "Later").has_value(), true);
    QTest::qWait(800);
    EXPECT_FALSE(QFileInfo::exists(dir));
    EXPECT_TRUE(session->hasPendingSave());
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/after");
}

TEST_F(CollectionSession, NewRequestDoesNotReuseUnreadableSlug) {
    const QString broken = "name: [unclosed\n";
    writeText(file("new-request.request.yaml"), broken);
    writeText(file("new-request-2.request.yaml"), broken);
    session.reset();
    QString error;
    session = Session::open(dir, error);
    ASSERT_NE(session, nullptr) << error.toStdString();
    const auto added = session->addRequest({}, "New request");
    ASSERT_TRUE(added.has_value());
    EXPECT_EQ(*added, core::ItemPath{"new-request-3"});
    const auto renamed = session->renameItem(*added, "NEW REQUEST");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_NE(renamed->back(), "new-request");
    EXPECT_NE(renamed->back(), "new-request-2");
    EXPECT_EQ(readText(file("new-request.request.yaml")), broken);
    EXPECT_EQ(readText(file("new-request-2.request.yaml")), broken);
    EXPECT_TRUE(QFileInfo::exists(file(QString::fromStdString(renamed->back()) + ".request.yaml")));
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(CollectionSession, ExternalEditReportedForNestedPath) {
    const auto folder = session->addFolder({}, "Sub");
    ASSERT_TRUE(folder.has_value());
    const auto req = session->addRequest(*folder, "Deep");
    ASSERT_TRUE(req.has_value());
    writeText(file("sub/deep.request.yaml"), "name: Deep\nurl: http://127.0.0.1/deep\n");
    EXPECT_TRUE(waitFor([&] { return urlOf(*req) == "http://127.0.0.1/deep"; },
                        [&] { return QString::fromStdString(urlOf(*req)); }));
    ASSERT_FALSE(changedOnDisk.empty());
    EXPECT_EQ(describePath(changedOnDisk.back()), "sub/deep");
}

TEST_F(CollectionSession, StructuralOpKeepsPendingExternalEdit) {
    const auto other = session->addRequest({}, "Other");
    ASSERT_TRUE(other.has_value());
    QTest::qWait(400);
    writeText(file("other.request.yaml"), "name: Other\nurl: http://127.0.0.1/ext-other\n");
    QTest::qWait(50); // the watcher event arrives; the reload is still being coalesced
    ASSERT_TRUE(session->addRequest({}, "Third").has_value());
    EXPECT_TRUE(readText(file("other.request.yaml")).contains("/ext-other"))
        << readText(file("other.request.yaml")).toStdString();
    EXPECT_EQ(urlOf(*other), "http://127.0.0.1/ext-other");
    EXPECT_EQ(std::ranges::count(changedOnDisk, *other), 1);
    QTest::qWait(1000);
    EXPECT_TRUE(readText(file("other.request.yaml")).contains("/ext-other"));
    EXPECT_EQ(urlOf(*other), "http://127.0.0.1/ext-other");
}

TEST_F(CollectionSession, FlushKeepsPendingExternalEdit) {
    const auto other = session->addRequest({}, "Other");
    ASSERT_TRUE(other.has_value());
    QTest::qWait(400);
    editUrl(listPets, "http://127.0.0.1/local");
    writeText(file("other.request.yaml"), "name: Other\nurl: http://127.0.0.1/ext-other\n");
    QTest::qWait(50);
    EXPECT_TRUE(session->flush()); // tab close
    EXPECT_TRUE(readText(file("other.request.yaml")).contains("/ext-other"))
        << readText(file("other.request.yaml")).toStdString();
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/local"));
    EXPECT_EQ(urlOf(*other), "http://127.0.0.1/ext-other");
    EXPECT_EQ(std::ranges::count(changedOnDisk, *other), 1);
    QTest::qWait(1000);
    EXPECT_TRUE(readText(file("other.request.yaml")).contains("/ext-other"));
}

TEST_F(CollectionSession, AutosaveAfterLateExternalEditOfEditedRequestReports) {
    editUrl(listPets, "http://127.0.0.1/local");
    writeText(file("list-pets.request.yaml"),
              "name: List pets\nmethod: GET\nurl: http://127.0.0.1/external\n");
    // Block the event loop past the autosave delay: the autosave may run before the watcher's
    // event has been looked at.
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    EXPECT_TRUE(waitFor([this] { return saves > 0; }, [this] { return QString::number(saves); }));
    EXPECT_TRUE(problems.join('\n').contains("List pets changed on disk; your edits were kept"))
        << problems.join('\n').toStdString();
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/local"));
}

TEST_F(CollectionSession, FlushAfterLateExternalEditOfEditedRequestReports) {
    editUrl(listPets, "http://127.0.0.1/local");
    writeText(file("list-pets.request.yaml"),
              "name: List pets\nmethod: GET\nurl: http://127.0.0.1/external\n");
    EXPECT_TRUE(session->flush()); // no event processed in between: the watcher has not run
    EXPECT_TRUE(problems.join('\n').contains("List pets changed on disk; your edits were kept"))
        << problems.join('\n').toStdString();
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/local"));
}

TEST_F(CollectionSession, UnrelatedAutosaveKeepsHandFormatting) {
    const QString hand = "# my notes\nurl: http://127.0.0.1/hand   # keep\nname: Hand\n";
    writeText(file("hand.request.yaml"), hand);
    ASSERT_TRUE(
        waitFor([this] { return core::findRequest(session->collection(), {"hand"}) != nullptr; },
                [] { return QString("hand.request.yaml not loaded"); }));
    editUrl(listPets, "http://127.0.0.1/x");
    ASSERT_TRUE(waitFor([this] { return saves >= 1; }, [this] { return QString::number(saves); }));
    QTest::qWait(500);
    EXPECT_EQ(readText(file("hand.request.yaml")), hand);
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/x"));
}

TEST_F(CollectionSession, EditedRequestBrokenOnDiskKeepsEdits) {
    editUrl(listPets, "http://127.0.0.1/local");
    const QString broken = "name: [unclosed\n";
    writeText(file("list-pets.request.yaml"), broken);
    EXPECT_TRUE(waitForContains([this] { return problems.join('\n'); },
                                "List pets could not be read on disk; your edits were kept"));
    EXPECT_FALSE(problems.join('\n').contains("deleted on disk"));
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/local");
    QTest::qWait(800);
    EXPECT_EQ(readText(file("list-pets.request.yaml")), broken);
    EXPECT_TRUE(session->hasPendingSave());
}

TEST_F(CollectionSession, OddContentDoesNotCauseSpuriousReload) {
    core::RequestItem item = *core::findRequest(session->collection(), listPets);
    item.request.body.kind = core::BodyKind::Raw;
    item.request.body.text = "line1\r\nline2  \n\tx\n\n";
    item.request.headers.push_back({"X-A", " spaced ", false});
    item.preRequestScript = "a\r\nb";
    session->updateRequest(listPets, item);
    ASSERT_TRUE(waitFor([this] { return saves == 1; }, [this] { return QString::number(saves); }));
    QTest::qWait(1000);
    EXPECT_EQ(structureChanges, 0);
    EXPECT_TRUE(changedOnDisk.empty());
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
    EXPECT_EQ(*core::findRequest(session->collection(), listPets), item);
}

TEST_F(CollectionSession, RenameWithPendingEditThenEditAgain) {
    editUrl(listPets, "http://127.0.0.1/pending");
    const auto renamed = session->renameItem(listPets, "All pets");
    ASSERT_TRUE(renamed.has_value());
    editUrl(*renamed, "http://127.0.0.1/after-rename");
    QTest::qWait(1200);
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.request.yaml")));
    EXPECT_TRUE(readText(file("all-pets.request.yaml")).contains("/after-rename"));
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
    EXPECT_EQ(structureChanges, 1);
}

TEST_F(CollectionSession, ExternalRenameOfEditedRequestKeepsEdits) {
    editUrl(listPets, "http://127.0.0.1/local");
    ASSERT_TRUE(QFile::rename(file("list-pets.request.yaml"), file("renamed.request.yaml")));
    EXPECT_TRUE(waitForContains([this] { return problems.join('\n'); }, "deleted on disk"));
    EXPECT_TRUE(
        waitForContains([this] { return readText(file("list-pets.request.yaml")); }, "/local"));
    EXPECT_NE(core::findRequest(session->collection(), {"renamed"}), nullptr);
}

TEST_F(CollectionSession, DestroyWithPendingEditSaves) {
    editUrl(listPets, "http://127.0.0.1/destroyed");
    session.reset();
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/destroyed"));
}

TEST_F(CollectionSession, NewSubdirectoryIsWatched) {
    QDir(dir).mkdir("ext");
    writeText(file("ext/folder.yaml"), "name: Ext\n");
    ASSERT_TRUE(
        waitFor([this] { return core::findFolder(session->collection(), {"ext"}) != nullptr; },
                [] { return QString("folder ext not loaded"); }));
    writeText(file("ext/a.request.yaml"), "name: A\nurl: http://127.0.0.1/a\n");
    EXPECT_TRUE(waitFor(
        [this] { return core::findRequest(session->collection(), {"ext", "a"}) != nullptr; },
        [] { return QString("ext/a not loaded"); }));
}

TEST_F(CollectionSession, ReportsCollectionRenamedAway) {
    ASSERT_TRUE(QDir().rename(dir, dir + "-moved"));
    EXPECT_TRUE(waitForContains([this] { return problems.join('\n'); }, "no longer available"));
    editUrl(listPets, "http://127.0.0.1/z");
    EXPECT_FALSE(session->flush());
    QTest::qWait(800);
    EXPECT_FALSE(QFileInfo::exists(dir));
}

TEST_F(CollectionSession, RestoreRequestRecreatesFolders) {
    const auto folder = session->addFolder({}, "Dogs");
    ASSERT_TRUE(folder.has_value());
    const auto rex = session->addRequest(*folder, "Rex");
    ASSERT_TRUE(rex.has_value());
    ASSERT_TRUE(session->flush());
    core::RequestItem item = *core::findRequest(session->collection(), *rex);
    ASSERT_TRUE(QDir(file("dogs")).removeRecursively());

    item.request.url = "http://127.0.0.1/rex";
    const auto restored = session->restoreRequest(*rex, item);
    ASSERT_TRUE(restored.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*restored, *rex);
    EXPECT_TRUE(QFile::exists(file("dogs/folder.yaml")));
    EXPECT_TRUE(readText(file("dogs/rex.request.yaml")).contains("http://127.0.0.1/rex"));
    const auto* found = core::findRequest(session->collection(), *rex);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->name, "Rex");
    EXPECT_FALSE(session->hasPendingSave());
}

TEST_F(CollectionSession, RestoreRequestPicksFreshSlugOnClash) {
    std::vector<std::pair<core::ItemPath, core::ItemPath>> moves;
    QObject::connect(session.get(), &Session::itemMoved,
                     [&](const core::ItemPath& from, const core::ItemPath& to) {
                         moves.emplace_back(from, to);
                     });
    core::RequestItem item = *core::findRequest(session->collection(), listPets);
    item.request.url = "http://127.0.0.1/restored";
    const core::ItemPath wanted{"List-Pets"}; // clashes with list-pets, ignoring ASCII case
    const auto restored = session->restoreRequest(wanted, item);
    ASSERT_TRUE(restored.has_value()) << problems.join('\n').toStdString();
    EXPECT_NE(*restored, wanted);
    EXPECT_NE(*restored, listPets);
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/old");
    EXPECT_EQ(urlOf(*restored), "http://127.0.0.1/restored");
    EXPECT_TRUE(readText(file(describePath(*restored) + ".request.yaml")).contains("/restored"));
    ASSERT_EQ(moves.size(), 1U);
    EXPECT_EQ(moves[0].first, wanted);
    EXPECT_EQ(moves[0].second, *restored);
}

TEST_F(CollectionSession, RenameFolderKeepsUnreadableAndUnknownFiles) {
    const auto folder = session->addFolder({}, "Pets");
    ASSERT_TRUE(folder.has_value());
    const auto inner = session->addRequest(*folder, "List");
    ASSERT_TRUE(inner.has_value());
    QDir(dir).mkpath("pets/sub");
    writeText(file("pets/bad.request.yaml"), "name: [oops\n");
    writeText(file("pets/sub/folder.yaml"), "name: [broken\n");
    writeText(file("pets/sub/x.request.yaml"), "name: X\n");
    writeText(file("pets/x.local.yaml"), "secret: 1\n");
    writeText(file("pets/notes.md"), "notes\n");
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "bad.request.yaml"));
    editUrl(*inner, "http://127.0.0.1/pending");
    const auto renamed = session->renameItem(*folder, "Animals");
    ASSERT_TRUE(renamed.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*renamed, core::ItemPath{"animals"});
    EXPECT_FALSE(QFileInfo::exists(file("pets")));
    EXPECT_EQ(readText(file("animals/bad.request.yaml")), "name: [oops\n");
    EXPECT_EQ(readText(file("animals/sub/folder.yaml")), "name: [broken\n");
    EXPECT_EQ(readText(file("animals/sub/x.request.yaml")), "name: X\n");
    EXPECT_EQ(readText(file("animals/x.local.yaml")), "secret: 1\n");
    EXPECT_EQ(readText(file("animals/notes.md")), "notes\n");
    EXPECT_TRUE(readText(file("animals/folder.yaml")).contains("name: Animals"));
    EXPECT_TRUE(readText(file("animals/list.request.yaml")).contains("/pending"));
    EXPECT_TRUE(readText(file("collection.yaml")).contains("animals"));
    EXPECT_FALSE(session->hasPendingSave());
    // A case-only rename of a hand-named folder keeps everything too. (Renaming the watched
    // "animals" from here works on Windows: "sub" is not loaded, so nothing below it is watched.)
    ASSERT_TRUE(QDir(dir).rename("animals", "Zoo"));
    ASSERT_TRUE(
        waitFor([this] { return core::findFolder(session->collection(), {"Zoo"}) != nullptr; },
                [] { return QString("Zoo not loaded"); }));
    const auto lower = session->renameItem({"Zoo"}, "zoo");
    ASSERT_TRUE(lower.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*lower, core::ItemPath{"zoo"});
    EXPECT_EQ(readText(file("zoo/bad.request.yaml")), "name: [oops\n");
    EXPECT_TRUE(readText(file("zoo/list.request.yaml")).contains("/pending"));
}

TEST_F(CollectionSession, RenameRequestMovesItsScripts) {
    core::RequestItem item = *core::findRequest(session->collection(), listPets);
    item.preRequestScript = "pre();\n";
    item.testScript = "test();\n";
    session->updateRequest(listPets, item);
    ASSERT_TRUE(session->flush());
    const auto renamed = session->renameItem(listPets, "All pets");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_EQ(readText(file("all-pets.pre.js")), "pre();\n");
    EXPECT_EQ(readText(file("all-pets.test.js")), "test();\n");
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.pre.js")));
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.test.js")));
}

TEST_F(CollectionSession, AddRequestKeepsStrayScript) {
    writeText(file("login.test.js"), "test('my jest test', () => {});\n");
    const auto added = session->addRequest({}, "Login");
    ASSERT_TRUE(added.has_value());
    EXPECT_NE(added->back(), "login");
    EXPECT_EQ(readText(file("login.test.js")), "test('my jest test', () => {});\n");
    const auto* request = core::findRequest(session->collection(), *added);
    ASSERT_NE(request, nullptr);
    EXPECT_TRUE(request->testScript.empty());
}

TEST_F(CollectionSession, AddFolderDoesNotAdoptPlainDirectory) {
    QDir(dir).mkpath("tests");
    writeText(file("tests/api.test.js"), "// mine\n");
    writeText(file("tests/helper.pre.js"), "// mine too\n");
    const auto added = session->addFolder({}, "Tests");
    ASSERT_TRUE(added.has_value());
    EXPECT_NE(added->back(), "tests");
    EXPECT_FALSE(QFileInfo::exists(file("tests/folder.yaml")));
    EXPECT_TRUE(QFileInfo::exists(file(QString::fromStdString(added->back()) + "/folder.yaml")));
    EXPECT_TRUE(session->removeItem(*added));
    EXPECT_EQ(readText(file("tests/api.test.js")), "// mine\n");
    EXPECT_EQ(readText(file("tests/helper.pre.js")), "// mine too\n");
}

TEST_F(CollectionSession, RenameAvoidsNamesOnDisk) {
    writeText(file("other.pre.js"), "// stray\n");
    QDir(dir).mkpath("docs");
    writeText(file("list-pets-copy.test.js"), "// stray copy\n");
    auto renamed = session->renameItem(listPets, "Other");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_NE(renamed->back(), "other");
    renamed = session->renameItem(*renamed, "Docs");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_NE(renamed->back(), "docs");
    renamed = session->renameItem(*renamed, "List pets");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_EQ(*renamed, listPets);
    const auto copy = session->duplicateRequest(listPets);
    ASSERT_TRUE(copy.has_value());
    EXPECT_NE(copy->back(), "list-pets-copy");
    EXPECT_EQ(readText(file("other.pre.js")), "// stray\n");
    EXPECT_EQ(readText(file("list-pets-copy.test.js")), "// stray copy\n");
    EXPECT_TRUE(QDir(file("docs")).isEmpty());
}

TEST_F(CollectionSession, RestoreRequestExactPathReappearedUpdates) {
    const QString path = file("list-pets.request.yaml");
    const QString original = readText(path);
    core::RequestItem item = *core::findRequest(session->collection(), listPets);
    ASSERT_TRUE(QFile::remove(path));
    ASSERT_TRUE(
        waitFor([this] { return core::findRequest(session->collection(), listPets) == nullptr; },
                [] { return QString("list-pets still in the model"); }));
    writeText(path, original); // back, e.g. `git checkout`; the watcher has not reported it yet
    item.request.url = "http://127.0.0.1/mine";
    const auto restored = session->restoreRequest(listPets, item);
    ASSERT_TRUE(restored.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*restored, listPets);
    ASSERT_TRUE(session->flush());
    EXPECT_TRUE(readText(path).contains("/mine"));
    EXPECT_FALSE(QFileInfo::exists(file("list-pets-2.request.yaml")));
}

TEST_F(CollectionSession, GoneWithoutEditsThenBackClearsSaveError) {
    ASSERT_TRUE(QDir().rename(dir, dir + "-away"));
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "no longer available"));
    EXPECT_FALSE(session->lastSaveError().isEmpty());
    ASSERT_TRUE(QDir().rename(dir + "-away", dir));
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "is back"));
    EXPECT_TRUE(session->lastSaveError().isEmpty()) << session->lastSaveError().toStdString();
}

TEST_F(CollectionSession, GoneSessionResumesWhenFolderReturns) {
    // Renaming the watched directory works on Windows too: no sub-directory of it is watched
    // (a handle open below a directory would make the rename fail).
    ASSERT_TRUE(QDir().rename(dir, dir + "-away"));
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "no longer available"));
    editUrl(listPets, "http://127.0.0.1/while-gone");
    EXPECT_FALSE(session->flush());
    ASSERT_TRUE(QDir().rename(dir + "-away", dir)); // e.g. `git checkout` back
    EXPECT_TRUE(
        waitForContains([this] { return problems.join('\n'); }, "is back; your edits were saved"));
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/while-gone"));
    EXPECT_FALSE(session->hasPendingSave());
    // Watching and saving work again.
    editUrl(listPets, "http://127.0.0.1/after");
    EXPECT_TRUE(session->flush());
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/after"));
    writeText(file("list-pets.request.yaml"), "name: List pets\nurl: http://127.0.0.1/ext\n");
    EXPECT_TRUE(waitFor([this] { return urlOf(listPets) == "http://127.0.0.1/ext"; },
                        [this] { return QString::fromStdString(urlOf(listPets)); }));
}

TEST_F(CollectionSession, GoneSessionResumesOnFlush) {
    const QString yaml = readText(file("collection.yaml"));
    ASSERT_TRUE(QFile::remove(file("collection.yaml")));
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "no longer available"));
    editUrl(listPets, "http://127.0.0.1/while-gone");
    writeText(file("collection.yaml"), yaml);
    EXPECT_TRUE(session->flush()); // no event processed: the flush notices by itself
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/while-gone"));
    EXPECT_TRUE(problems.join('\n').contains("is back; your edits were saved"));
    EXPECT_TRUE(session->unsavedRequestNames().isEmpty());
}

TEST_F(CollectionSession, UnsavedRequestNamesListsStuckEdits) {
    // Renaming the watched directory works on Windows too: no sub-directory of it is watched
    // (a handle open below a directory would make the rename fail).
    ASSERT_TRUE(QDir().rename(dir, dir + "-away"));
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "no longer available"));
    editUrl(listPets, "http://127.0.0.1/stuck");
    EXPECT_FALSE(session->flush());
    EXPECT_EQ(session->unsavedRequestNames(), QStringList{"List pets"});
}

TEST_F(CollectionSession, DeleteRequestNeverRemovesSameNamedFolder) {
    const auto folder = session->addFolder({}, "Auth");
    ASSERT_TRUE(folder.has_value());
    const auto login = session->addRequest(*folder, "Login");
    ASSERT_TRUE(login.has_value());
    writeText(file("auth.request.yaml"), "name: Auth\nurl: http://127.0.0.1/auth\n"); // a merge
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); },
                                "Skipped auth.request.yaml: name clash with folder auth"));
    EXPECT_EQ(core::findRequest(session->collection(), {"auth"}), nullptr);
    ASSERT_NE(core::findFolder(session->collection(), {"auth"}), nullptr);
    // A new request named like the folder gets another slug and leaves both alone.
    const auto added = session->addRequest({}, "Auth");
    ASSERT_TRUE(added.has_value());
    EXPECT_NE(added->back(), "auth");
    EXPECT_TRUE(session->removeItem(*added));
    EXPECT_TRUE(QFileInfo::exists(file("auth/login.request.yaml")));
    EXPECT_TRUE(readText(file("auth.request.yaml")).contains("/auth"));
}

TEST_F(CollectionSession, MissingFolderYamlReportedOnce) {
    const auto folder = session->addFolder({}, "Dogs");
    ASSERT_TRUE(folder.has_value());
    const auto rex = session->addRequest(*folder, "Rex");
    ASSERT_TRUE(rex.has_value());
    ASSERT_TRUE(session->flush());
    problems.clear();
    editUrl(*rex, "http://127.0.0.1/rex1");
    ASSERT_TRUE(QFile::remove(file("dogs/folder.yaml")));
    const QString expected = "dogs is not a folder of this collection any more; restore its "
                             "folder.yaml to save its requests";
    ASSERT_TRUE(waitFor([this, &expected] { return problems.contains(expected); },
                        [this] { return problems.join('\n'); }));
    for (int i = 2; i < 6; ++i) {
        editUrl(*rex, "http://127.0.0.1/rex" + std::to_string(i));
        EXPECT_FALSE(session->flush());
    }
    EXPECT_EQ(problems.count(expected), 1) << problems.join('\n').toStdString();
    EXPECT_FALSE(QFile::exists(file("dogs/folder.yaml"))); // never adopted
    // Restoring the file lets the edits through (a later loss: the next test).
    writeText(file("dogs/folder.yaml"), "name: Dogs\n");
    ASSERT_TRUE(waitFor([this] { return !session->hasPendingSave(); },
                        [this] { return problems.join('\n'); }));
    EXPECT_TRUE(readText(file("dogs/rex.request.yaml")).contains("/rex5"));
}

TEST_F(CollectionSession, MissingFolderYamlReportedAgainAfterARestore) {
    const auto folder = session->addFolder({}, "Dogs");
    ASSERT_TRUE(folder.has_value());
    const auto rex = session->addRequest(*folder, "Rex");
    ASSERT_TRUE(rex.has_value());
    ASSERT_TRUE(session->flush());
    problems.clear();
    const QString expected = "dogs is not a folder of this collection any more; restore its "
                             "folder.yaml to save its requests";
    for (int loss = 1; loss <= 2; ++loss) {
        editUrl(*rex, "http://127.0.0.1/lost" + std::to_string(loss));
        ASSERT_TRUE(QFile::remove(file("dogs/folder.yaml")));
        ASSERT_TRUE(waitFor([this, &expected, loss] { return problems.count(expected) == loss; },
                            [this] { return problems.join('\n'); }));
        EXPECT_FALSE(session->flush());
        EXPECT_EQ(problems.count(expected), loss) << problems.join('\n').toStdString();
        writeText(file("dogs/folder.yaml"), "name: Dogs\n");
        ASSERT_TRUE(waitFor([this] { return !session->hasPendingSave(); },
                            [this] { return problems.join('\n'); }));
        EXPECT_TRUE(readText(file("dogs/rex.request.yaml")).contains(QString("/lost%1").arg(loss)));
    }
}

TEST_F(CollectionSession, UnreadableFileIsReportedByName) {
#ifndef __linux__
    GTEST_SKIP() << "relies on inotify refusing to watch a file the user cannot read";
#else
    const QString locked = file("locked.request.yaml");
    writeText(locked, "name: Locked\n");
    ASSERT_TRUE(QFile::setPermissions(locked, QFileDevice::Permissions{}));
    if (QFile probe(locked); probe.open(QIODevice::ReadOnly)) {
        QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        GTEST_SKIP() << "the file stays readable (running as root?)";
    }
    // The new file is an outside change: the reload keeps it as unreadable and watches it, which
    // inotify refuses while the file exists. That is no watch limit: the file is named.
    const QString expected =
        "Cannot watch locked.request.yaml; changes made outside the app may be missed";
    const QString limit = "Too many files to watch; changes made outside the app may be missed";
    const bool reported =
        static_cast<bool>(waitFor([this, &expected] { return problems.contains(expected); },
                                  [this] { return problems.join('\n'); }));
    // Removing a request re-arms the watcher at once, which fails again: not reported twice.
    const auto spare = session->addRequest({}, "Spare");
    const bool saved = spare.has_value() && session->flush();
    const bool removed = saved && session->removeItem(*spare);
    QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    ASSERT_TRUE(reported);
    EXPECT_TRUE(removed) << problems.join('\n').toStdString();
    EXPECT_EQ(problems.count(expected), 1) << problems.join('\n').toStdString();
    EXPECT_FALSE(problems.contains(limit)) << problems.join('\n').toStdString();
#endif
}

/// A readable file the watcher refuses is the watch limit (inotify's `max_user_watches`), worded
/// as such, once.
TEST_F(CollectionSession, RefusedReadableFileReportsTheWatchLimit) {
#ifdef _WIN32
    GTEST_SKIP() << "the tree watch on the collection folder adds no per-file watches";
#else
    const QString added = file("added.request.yaml");
    session->refuseWatchForTest(added);
    // An outside change: the reload re-arms the watcher, which refuses the new, readable file.
    writeText(added, "name: Added\nurl: http://127.0.0.1/a\n");
    const QString expected = "Too many files to watch; changes made outside the app may be missed";
    ASSERT_TRUE(waitFor([this, &expected] { return problems.contains(expected); },
                        [this] { return problems.join('\n'); }));
    const auto spare = session->addRequest({}, "Spare");
    ASSERT_TRUE(spare.has_value());
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(session->removeItem(*spare));
    EXPECT_EQ(problems.count(expected), 1) << problems.join('\n').toStdString();
    EXPECT_FALSE(problems.join('\n').contains("Cannot watch")) << problems.join('\n').toStdString();
#endif
}

TEST_F(CollectionSession, RestoreRequestKeepsFolderNames) {
    const auto folder = session->addFolder({}, "My Dogs");
    ASSERT_TRUE(folder.has_value());
    ASSERT_EQ(folder->back(), "my-dogs");
    const auto rex = session->addRequest(*folder, "Rex");
    ASSERT_TRUE(rex.has_value());
    ASSERT_TRUE(session->flush());
    core::RequestItem item = *core::findRequest(session->collection(), *rex);
    ASSERT_TRUE(QDir(file("my-dogs")).removeRecursively());

    const auto restored = session->restoreRequest(*rex, item);
    ASSERT_TRUE(restored.has_value()) << problems.join('\n').toStdString();
    const auto* recreated = core::findFolder(session->collection(), *folder);
    ASSERT_NE(recreated, nullptr);
    EXPECT_EQ(recreated->name, "My Dogs");
    EXPECT_TRUE(readText(file("my-dogs/folder.yaml")).contains("My Dogs"));
}

TEST_F(CollectionSession, GoneMessageShownOnce) {
    const QString yaml = readText(file("collection.yaml"));
    ASSERT_TRUE(QFile::remove(file("collection.yaml")));
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "no longer available"));
    editUrl(listPets, "http://127.0.0.1/gone");
    for (int i = 0; i < 3; ++i) {
        EXPECT_FALSE(session->flush());
    }
    const auto gone = [this] {
        return static_cast<int>(std::ranges::count_if(
            problems, [](const QString& m) { return m.contains("no longer available"); }));
    };
    EXPECT_EQ(gone(), 1) << problems.join('\n').toStdString();
    // Back and away again: reported again.
    writeText(file("collection.yaml"), yaml);
    ASSERT_TRUE(waitForContains([this] { return problems.join('\n'); }, "is back"));
    ASSERT_TRUE(QFile::remove(file("collection.yaml")));
    ASSERT_TRUE(waitFor([&] { return gone() == 2; }, [this] { return problems.join('\n'); }));
}

#ifndef Q_OS_WIN
TEST_F(CollectionSession, PendingEditFoundOnDiskCountsAsSaved) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    editUrl(listPets, "http://127.0.0.1/wanted");
    ASSERT_TRUE(session->flush());
    const QString wanted = readText(file("list-pets.request.yaml"));
    editUrl(listPets, "http://127.0.0.1/old");
    ASSERT_TRUE(session->flush());
    const QFileDevice::Permissions normal = QFileInfo(dir).permissions();
    ASSERT_TRUE(QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const auto restore = qScopeGuard([&] { QFile::setPermissions(dir, normal); });
    editUrl(listPets, "http://127.0.0.1/wanted");
    ASSERT_TRUE(
        waitFor([this] { return !problems.isEmpty(); }, [this] { return problems.join('\n'); }));
    ASSERT_FALSE(session->lastSaveError().isEmpty());
    const int before = saves;
    // Another program writes exactly the pending edit (the file itself is writable).
    writeText(file("list-pets.request.yaml"), wanted);
    ASSERT_TRUE(waitFor([this] { return !session->hasPendingSave(); },
                        [] { return QString("still pending"); }));
    EXPECT_TRUE(session->lastSaveError().isEmpty()) << session->lastSaveError().toStdString();
    EXPECT_GT(saves, before); // `saved` tells the tabs nothing is pending
}

TEST_F(CollectionSession, FailedSaveRetriesPendingEdits) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    const QFileDevice::Permissions normal = QFileInfo(dir).permissions();
    ASSERT_TRUE(QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    editUrl(listPets, "http://127.0.0.1/retried");
    // The autosave fails: the problem is reported once and the edit stays pending.
    ASSERT_TRUE(
        waitFor([this] { return !problems.isEmpty(); }, [this] { return problems.join('\n'); }));
    EXPECT_TRUE(session->hasPendingSave());
    QTest::qWait(1200); // two more retries, still failing: not reported again
    EXPECT_EQ(problems.size(), 1) << problems.join('\n').toStdString();
    EXPECT_TRUE(session->hasPendingSave());
    // The folder is writable again: the timer saves without any new edit.
    ASSERT_TRUE(QFile::setPermissions(dir, normal));
    ASSERT_TRUE(waitFor([this] { return !session->hasPendingSave(); },
                        [] { return QString("still pending"); }));
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/retried"));
}
#endif

namespace {

core::Folder importedFolder(int requests) {
    core::Folder f;
    f.name = "Imported";
    f.auth.kind = core::AuthKind::Bearer;
    f.auth.token = "{{bearer_token}}";
    for (int i = 0; i < requests; ++i) {
        core::RequestItem item;
        item.slug = "op-" + std::to_string(i);
        item.name = "Op " + std::to_string(i);
        item.request.url = "{{base_url}}/op/" + std::to_string(i);
        f.requests.push_back(std::move(item));
        f.order.push_back(f.requests.back().slug);
    }
    return f;
}

} // namespace

TEST_F(CollectionSession, ImportFolderKeepsExistingVariables) {
    ASSERT_TRUE(session->updateCollectionVariables({{.name = "base_url", .value = "http://mine"}}));
    const auto path =
        session->importFolder({}, importedFolder(2),
                              {{.name = "base_url", .value = "http://spec"},
                               {.name = "bearer_token", .value = "oops", .secret = true},
                               {.name = "other", .value = "1"}});
    ASSERT_TRUE(path.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*path, (core::ItemPath{"imported"}));
    const auto& vars = session->collection().variables;
    ASSERT_EQ(vars.size(), 3U);
    EXPECT_EQ(vars[0].value, "http://mine");
    EXPECT_TRUE(vars[1].secret);
    EXPECT_TRUE(vars[1].value.empty());
    EXPECT_FALSE(QFile::exists(file("collection.local.yaml")));
    const auto* folder = core::findFolder(session->collection(), *path);
    ASSERT_NE(folder, nullptr);
    EXPECT_EQ(folder->auth.token, "{{bearer_token}}");
    EXPECT_EQ(session->collection().root.order.back(), "imported");
    // A second import gets a fresh slug.
    const auto again = session->importFolder({}, importedFolder(1), {});
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(*again, (core::ItemPath{"imported-2"}));
}

TEST_F(CollectionSession, ImportFolderAvoidsNamesOnDisk) {
    ASSERT_TRUE(QDir().mkpath(file("imported")));
    writeText(file("imported/keep.txt"), "mine");
    const auto path = session->importFolder({}, importedFolder(1), {});
    ASSERT_TRUE(path.has_value());
    EXPECT_NE(path->back(), "imported");
    EXPECT_EQ(readText(file("imported/keep.txt")), "mine");
    EXPECT_FALSE(session->importFolder({"nope"}, importedFolder(1), {}).has_value());
}

TEST_F(CollectionSession, ImportFolderSavesOnce) {
    saves = 0;
    const auto start = std::chrono::steady_clock::now();
    const auto path = session->importFolder({}, importedFolder(1000), {});
    const auto elapsed = std::chrono::steady_clock::now() - start;
    ASSERT_TRUE(path.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(saves, 1);
    EXPECT_LT(elapsed, std::chrono::seconds(5));
    EXPECT_FALSE(session->hasPendingSave());
    QString error;
    const auto reopened = Session::open(dir, error);
    ASSERT_NE(reopened, nullptr) << error.toStdString();
    const auto* a = core::findFolder(reopened->collection(), *path);
    const auto* b = core::findFolder(session->collection(), *path);
    ASSERT_TRUE(a != nullptr && b != nullptr);
    EXPECT_EQ(a->requests.size(), b->requests.size());
    EXPECT_EQ(a->order, b->order);
    EXPECT_EQ(a->auth, b->auth);
    auto left = a->requests; // the load order of requests is by slug; `order` carries the display
    auto right = b->requests;
    const auto bySlug = [](const core::RequestItem& x, const core::RequestItem& y) {
        return x.slug < y.slug;
    };
    std::ranges::sort(left, bySlug);
    std::ranges::sort(right, bySlug);
    EXPECT_EQ(left, right);
    EXPECT_EQ(reopened->collection().root.order, session->collection().root.order);
    EXPECT_EQ(reopened->collection().variables, session->collection().variables);
    EXPECT_EQ(core::findFolder(reopened->collection(), *path)->requests.size(), 1000U);
}

#ifndef Q_OS_WIN
TEST_F(CollectionSession, ImportFolderRollsBackOnFailure) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    const core::Collection before = session->collection();
    const QFileDevice::Permissions normal = QFileInfo(dir).permissions();
    ASSERT_TRUE(QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const auto path = session->importFolder({}, importedFolder(2), {{.name = "x", .value = "1"}});
    ASSERT_TRUE(QFile::setPermissions(dir, normal));
    EXPECT_FALSE(path.has_value());
    EXPECT_FALSE(problems.isEmpty());
    EXPECT_EQ(session->collection(), before);
    EXPECT_FALSE(session->hasPendingSave());
}
#endif

// ---- moving items ------------------------------------------------------------------------------

namespace {

/// Bytes and modification time of every file below `root`, keyed by relative path.
std::map<QString, std::pair<QByteArray, QDateTime>> snapshotFiles(const QString& root) {
    std::map<QString, std::pair<QByteArray, QDateTime>> files;
    QDirIterator it(root, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        EXPECT_TRUE(f.open(QIODevice::ReadOnly)) << path.toStdString();
        files[QDir(root).relativeFilePath(path)] = {f.readAll(), QFileInfo(path).lastModified()};
    }
    return files;
}

/// The collection in `dir` as loaded from disk now.
core::Collection loadFromDisk(const QString& dir) {
    auto loaded = mr::storage::loadCollection(dir.toStdString());
    EXPECT_TRUE(loaded.collection.has_value()) << loaded.error;
    return loaded.collection ? *loaded.collection : core::Collection{};
}

} // namespace

TEST_F(CollectionSession, MoveWithinFolderSavesOrder) {
    const auto folder = session->addFolder({}, "F");
    ASSERT_TRUE(folder.has_value());
    for (const char* name : {"A", "B", "C"}) {
        ASSERT_TRUE(session->addRequest(*folder, name).has_value());
    }
    ASSERT_TRUE(session->flush());
    auto before = snapshotFiles(dir);
    QTest::qWait(20);
    const auto moved = session->moveItem({"f", "c"}, {"f"}, 0);
    ASSERT_TRUE(moved.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*moved, (core::ItemPath{"f", "c"}));
    const auto after = snapshotFiles(dir);
    ASSERT_EQ(after.size(), before.size());
    for (const auto& [name, data] : after) {
        if (name == "f/folder.yaml") {
            EXPECT_NE(data.first, before[name].first);
        } else {
            EXPECT_EQ(data, before[name]) << name.toStdString();
        }
    }
    const core::Collection disk = loadFromDisk(dir);
    EXPECT_EQ(core::findFolder(disk, {"f"})->order, (std::vector<std::string>{"c", "a", "b"}));
    EXPECT_EQ(core::displayOrder(*core::findFolder(session->collection(), {"f"})),
              (std::vector<std::string>{"c", "a", "b"}));
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

TEST_F(CollectionSession, MoveToSamePlaceWritesNothing) {
    ASSERT_TRUE(session->addFolder({}, "F").has_value());
    ASSERT_TRUE(session->addRequest({"f"}, "Inner").has_value());
    ASSERT_TRUE(session->flush());
    int moves = 0;
    QObject::connect(session.get(), &Session::itemMoved, [&] { ++moves; });
    const auto before = snapshotFiles(dir);
    const core::Collection model = session->collection();
    saves = 0;
    structureChanges = 0;
    QTest::qWait(20);
    const auto order = core::displayOrder(session->collection().root);
    const auto place =
        static_cast<std::size_t>(std::ranges::find(order, listPets.back()) - order.begin());
    EXPECT_EQ(session->moveItem(listPets, {}, place), listPets);
    EXPECT_EQ(session->moveItem({"f", "inner"}, {"f"}, 0), (core::ItemPath{"f", "inner"}));
    EXPECT_EQ(session->moveItem({"f", "inner"}, {"f"}, 7), (core::ItemPath{"f", "inner"}));
    EXPECT_FALSE(session->moveItem({"f"}, {"f"}, 0).has_value());
    EXPECT_FALSE(session->moveItem({"nope"}, {}, 0).has_value());
    EXPECT_EQ(snapshotFiles(dir), before);
    EXPECT_EQ(session->collection(), model);
    EXPECT_EQ(moves, 0);
    EXPECT_EQ(saves, 0);
    EXPECT_EQ(structureChanges, 0);
    EXPECT_FALSE(session->canMoveInto({"f"}, {"f"}));
    EXPECT_TRUE(session->canMoveInto(listPets, {"f"}));
}

TEST_F(CollectionSession, MoveRequestToFolder) {
    ASSERT_TRUE(session->addFolder({}, "F").has_value());
    ASSERT_TRUE(session->addRequest({"f"}, "Inner").has_value());
    core::RequestItem item = *core::findRequest(session->collection(), listPets);
    item.preRequestScript = "pre();\n";
    item.testScript = "test();\n";
    session->updateRequest(listPets, item);
    ASSERT_TRUE(session->flush());
    core::ItemPath from;
    core::ItemPath to;
    QObject::connect(session.get(), &Session::itemMoved,
                     [&](const core::ItemPath& f, const core::ItemPath& t) {
                         from = f;
                         to = t;
                     });
    const auto moved = session->moveItem(listPets, {"f"}, 0);
    ASSERT_TRUE(moved.has_value()) << problems.join('\n').toStdString();
    const core::ItemPath expected{"f", "list-pets"};
    EXPECT_EQ(*moved, expected);
    EXPECT_EQ(from, listPets);
    EXPECT_EQ(to, expected);
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.request.yaml")));
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.pre.js")));
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.test.js")));
    EXPECT_TRUE(readText(file("f/list-pets.request.yaml")).contains("/old"));
    EXPECT_EQ(readText(file("f/list-pets.pre.js")), "pre();\n");
    EXPECT_EQ(readText(file("f/list-pets.test.js")), "test();\n");
    const core::Collection disk = loadFromDisk(dir);
    EXPECT_EQ(disk.root.order, (std::vector<std::string>{"f"}));
    EXPECT_EQ(core::findFolder(disk, {"f"})->order,
              (std::vector<std::string>{"list-pets", "inner"}));
    ASSERT_NE(core::findRequest(disk, expected), nullptr);
    EXPECT_EQ(core::findRequest(disk, expected)->name, "List pets");
    EXPECT_EQ(core::findRequest(disk, expected)->testScript, "test();\n");
    EXPECT_EQ(disk, session->collection());
    EXPECT_FALSE(session->hasPendingSave());
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

TEST_F(CollectionSession, MoveFolderMovesItsRequests) {
    ASSERT_TRUE(session->addFolder({}, "A").has_value());
    ASSERT_TRUE(session->addFolder({}, "B").has_value());
    const auto inner = session->addRequest({"a"}, "Inner");
    ASSERT_TRUE(inner.has_value());
    writeText(file("a/notes.md"), "mine\n");
    editUrl(*inner, "http://127.0.0.1/pending");
    const auto moved = session->moveItem({"a"}, {"b"}, 0);
    ASSERT_TRUE(moved.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*moved, (core::ItemPath{"b", "a"}));
    EXPECT_FALSE(QFileInfo::exists(file("a")));
    EXPECT_EQ(readText(file("b/a/notes.md")), "mine\n");
    EXPECT_TRUE(readText(file("b/a/inner.request.yaml")).contains("/pending"));
    EXPECT_FALSE(session->hasPendingSave());
    const core::Collection disk = loadFromDisk(dir);
    const auto* request = core::findRequest(disk, {"b", "a", "inner"});
    ASSERT_NE(request, nullptr);
    EXPECT_EQ(request->request.url, "http://127.0.0.1/pending");
    EXPECT_EQ(core::findFolder(disk, {"a"}), nullptr);
    EXPECT_EQ(core::findFolder(disk, {"b"})->order, (std::vector<std::string>{"a"}));
}

TEST_F(CollectionSession, MoveAvoidsStrayNames) {
    ASSERT_TRUE(session->addFolder({}, "F").has_value());
    writeText(file("f/list-pets.request.yaml"), "name: [oops\n");
    const auto moved = session->moveItem(listPets, {"f"}, 0);
    ASSERT_TRUE(moved.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*moved, (core::ItemPath{"f", "list-pets-2"}));
    EXPECT_EQ(readText(file("f/list-pets.request.yaml")), "name: [oops\n");
    EXPECT_TRUE(readText(file("f/list-pets-2.request.yaml")).contains("/old"));
    EXPECT_FALSE(QFileInfo::exists(file("list-pets.request.yaml")));
    EXPECT_EQ(core::findRequest(session->collection(), *moved)->name, "List pets");
    EXPECT_EQ(core::findFolder(loadFromDisk(dir), {"f"})->order,
              (std::vector<std::string>{"list-pets-2"}));
}

#ifndef Q_OS_WIN
TEST_F(CollectionSession, MoveUnsavedRequest) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    ASSERT_TRUE(session->addFolder({}, "F").has_value());
    const QFileDevice::Permissions normal = QFileInfo(file("f")).permissions();
    ASSERT_TRUE(QFile::setPermissions(file("f"), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const auto added = session->addRequest({"f"}, "New");
    ASSERT_TRUE(QFile::setPermissions(file("f"), normal));
    ASSERT_TRUE(added.has_value());
    ASSERT_TRUE(session->hasPendingSave());
    ASSERT_FALSE(QFileInfo::exists(file("f/new.request.yaml")));
    problems.clear();
    // No event is processed in between: the autosave retry has not run.
    const auto moved = session->moveItem(*added, {}, 0);
    ASSERT_TRUE(moved.has_value()) << problems.join('\n').toStdString();
    EXPECT_EQ(*moved, core::ItemPath{"new"});
    EXPECT_TRUE(readText(file("new.request.yaml")).contains("name: New"));
    EXPECT_FALSE(QFileInfo::exists(file("f/new.request.yaml")));
    EXPECT_FALSE(session->hasPendingSave());
    const core::Collection disk = loadFromDisk(dir);
    EXPECT_EQ(disk.root.order.front(), "new");
    EXPECT_TRUE(core::findFolder(disk, {"f"})->requests.empty());
}

TEST_F(CollectionSession, MoveFailureKeepsItem) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    ASSERT_TRUE(session->addFolder({}, "F").has_value());
    int moves = 0;
    QObject::connect(session.get(), &Session::itemMoved, [&] { ++moves; });
    const core::Collection before = session->collection();
    const auto files = snapshotFiles(dir);
    const QFileDevice::Permissions normal = QFileInfo(file("f")).permissions();
    ASSERT_TRUE(QFile::setPermissions(file("f"), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const auto moved = session->moveItem(listPets, {"f"}, 0);
    ASSERT_TRUE(QFile::setPermissions(file("f"), normal));
    EXPECT_FALSE(moved.has_value());
    EXPECT_FALSE(problems.isEmpty());
    EXPECT_EQ(session->collection(), before);
    EXPECT_EQ(snapshotFiles(dir), files);
    EXPECT_EQ(moves, 0);
    EXPECT_FALSE(session->hasPendingSave());
}
#endif

TEST_F(CollectionSession, MovedTabKeepsEdits) {
    mr::ui::MainWindow window;
    window.show();
    const QString where = tmp.path() + "/tabs";
    Session* s = window.createCollection(where, "Tabs");
    ASSERT_NE(s, nullptr);
    ASSERT_TRUE(s->addFolder({}, "Pets").has_value());
    ASSERT_TRUE(s->addFolder({}, "Archive").has_value());
    const auto list = s->addRequest({"pets"}, "List");
    ASSERT_TRUE(list.has_value());
    ASSERT_TRUE(s->flush());
    auto* tree = window.findChild<mr::ui::CollectionTree*>("collectionTree");
    auto* tabs = window.findChild<mr::ui::RequestTabs*>("requestTabs");
    ASSERT_NE(tree, nullptr);
    ASSERT_NE(tabs, nullptr);
    emit tree->requestActivated(s, *list);
    mr::ui::RequestEditor* editor = tabs->currentEditor();
    ASSERT_NE(editor, nullptr);
    auto* url = editor->findChild<QLineEdit*>("urlEdit");
    ASSERT_NE(url, nullptr);
    QTest::keyClicks(url, "http://127.0.0.1/edited");
    ASSERT_TRUE(s->hasPendingSave());
    const auto moved = s->moveItem({"pets"}, {"archive"}, 0);
    ASSERT_TRUE(moved.has_value());
    EXPECT_EQ(*moved, (core::ItemPath{"archive", "pets"}));
    EXPECT_EQ(tabs->pathOf(editor), (core::ItemPath{"archive", "pets", "list"}));
    EXPECT_EQ(url->text(), "http://127.0.0.1/edited");
    EXPECT_TRUE(readText(where + "/archive/pets/list.request.yaml").contains("/edited"));
    EXPECT_FALSE(QFileInfo::exists(where + "/pets"));
    QTest::keyClicks(url, "/again");
    EXPECT_TRUE(waitForContains([&] { return readText(where + "/archive/pets/list.request.yaml"); },
                                "/edited/again"));
    EXPECT_FALSE(QFileInfo::exists(where + "/pets"));
}

TEST_F(CollectionSession, WatcherEventClearsSaveCache) {
    // A second request, so a save has something to write while list-pets stays unchanged.
    const auto other = session->addRequest({}, "Other");
    ASSERT_TRUE(other.has_value()) << problems.join('\n').toStdString();
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    // An outside edit of the same size whose time is put back: only the watcher can tell.
    const QString path = file("list-pets.request.yaml");
    const QString before = readText(path);
    ASSERT_TRUE(before.contains("/old"));
    const auto stamp = std::filesystem::last_write_time(path.toStdU16String());
    QString after = before;
    after.replace("/old", "/new");
    ASSERT_EQ(after.size(), before.size());
    writeText(path, after);
    std::filesystem::last_write_time(path.toStdU16String(), stamp);
    ASSERT_TRUE(waitFor([this] { return !changedOnDisk.empty(); },
                        [this] { return QString::fromStdString(urlOf(listPets)); }));
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/new");
    editUrl(*other, "http://127.0.0.1/other");
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    EXPECT_GE(session->lastSaveFilesRead(), 1U);
    EXPECT_TRUE(readText(path).contains("/new"));
}

namespace {
/// Waits until the watcher's report of the session's own last save has been handled (found to be
/// its own writes, or reloaded), so the disk is quiet and known again.
bool waitForOwnWrites(const Session& session, int absorbedBefore, int loadsBefore) {
    return static_cast<bool>(waitFor(
        [&] {
            return session.ownWritesAbsorbed() > absorbedBefore ||
                   session.fullLoads() > loadsBefore;
        },
        [&] {
            return QString("absorbed %1, loads %2")
                .arg(session.ownWritesAbsorbed())
                .arg(session.fullLoads());
        }));
}
} // namespace

TEST_F(CollectionSession, OwnSaveIsNotFollowedByAFullLoad) {
    // Settle the writes of SetUp first.
    editUrl(listPets, "http://127.0.0.1/zero");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    const int loads = session->fullLoads();
    const int absorbed = session->ownWritesAbsorbed();
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitFor([&] { return session->ownWritesAbsorbed() > absorbed; },
                        [&] { return QString("loads %1").arg(session->fullLoads()); }));
    EXPECT_EQ(session->fullLoads(), loads);
    EXPECT_TRUE(changedOnDisk.empty());
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/one");
}

TEST_F(CollectionSession, SameSizeOutsideEditRightAfterOwnSaveIsLoaded) {
    editUrl(listPets, "http://127.0.0.1/aaaa");
    ASSERT_TRUE(session->flush());
    // Before the watcher reports the save: same size, and the time put back.
    const QString path = file("list-pets.request.yaml");
    const QString ours = readText(path);
    const auto stamp = std::filesystem::last_write_time(path.toStdU16String());
    QString theirs = ours;
    theirs.replace("/aaaa", "/bbbb");
    ASSERT_EQ(theirs.size(), ours.size());
    writeText(path, theirs);
    std::filesystem::last_write_time(path.toStdU16String(), stamp);
    ASSERT_TRUE(waitFor([this] { return urlOf(listPets) == "http://127.0.0.1/bbbb"; },
                        [this] { return QString::fromStdString(urlOf(listPets)); }));
    EXPECT_TRUE(readText(path).contains("/bbbb"));
}

TEST_F(CollectionSession, OutsideNewFileRightAfterOwnSaveIsLoaded) {
    const auto folder = session->addFolder({}, "Pets");
    ASSERT_TRUE(folder.has_value());
    // Before the watcher reports the save.
    writeText(dir + "/pets/extra.request.yaml", "name: Extra\nmethod: GET\nurl: http://x/\n");
    ASSERT_TRUE(waitFor(
        [this] { return core::findRequest(session->collection(), {"pets", "extra"}) != nullptr; },
        [] { return QString("pets/extra not loaded"); }));
}

TEST_F(CollectionSession, UnchangedDiskSkipsTheReloadBeforeASave) {
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    const int loads = session->fullLoads();
    editUrl(listPets, "http://127.0.0.1/two");
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    EXPECT_EQ(session->fullLoads(), loads);
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/two"));
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

TEST_F(CollectionSession, UnreportedOutsideEditIsSeenBeforeASave) {
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    const int loads = session->fullLoads();
    // No event loop runs between the write and the save: the watcher's signal is not delivered.
    writeText(file("list-pets.request.yaml"),
              "name: List pets\nmethod: GET\nurl: http://127.0.0.1/outside-edit\n");
    const auto added = session->addRequest({}, "Other");
    ASSERT_TRUE(added.has_value()) << problems.join('\n').toStdString();
    EXPECT_GT(session->fullLoads(), loads);
    EXPECT_EQ(urlOf(listPets), "http://127.0.0.1/outside-edit");
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/outside-edit"));
}

TEST_F(CollectionSession, NewFileInAFolderIsSeenBeforeASave) {
    const auto folder = session->addFolder({}, "Pets");
    ASSERT_TRUE(folder.has_value());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    const int loads = session->fullLoads();
    writeText(dir + "/pets/extra.request.yaml", "name: Extra\nmethod: GET\nurl: http://x/\n");
    const auto added = session->addRequest({}, "Other");
    ASSERT_TRUE(added.has_value()) << problems.join('\n').toStdString();
    EXPECT_GT(session->fullLoads(), loads);
    EXPECT_NE(core::findRequest(session->collection(), {"pets", "extra"}), nullptr);
}

TEST_F(CollectionSession, LargeCollectionSaveSkipsTheReload) {
    QTemporaryDir big;
    ASSERT_TRUE(big.isValid());
    const QString where = big.path() + "/big";
    core::Collection c;
    c.name = "Big";
    for (int f = 0; f < 10; ++f) {
        core::Folder folder;
        folder.slug = "folder-" + std::to_string(f);
        folder.name = "Folder " + std::to_string(f);
        for (int i = 0; i < 100; ++i) {
            core::RequestItem item;
            item.slug = "request-" + std::to_string(i);
            item.name = "Request " + std::to_string(i);
            item.request.method = "POST";
            item.request.url = "https://example.com/" + std::to_string(i);
            item.request.body = {core::BodyKind::Json,
                                 "{\n  \"n\": " + std::to_string(i) + "\n}",
                                 "application/json",
                                 {},
                                 {}};
            folder.requests.push_back(item);
            folder.order.push_back(item.slug);
        }
        c.root.order.push_back(folder.slug);
        c.root.folders.push_back(std::move(folder));
    }
    ASSERT_TRUE(mr::storage::writeNewCollection(where.toStdU16String(), c).ok);
    QString error;
    auto large = Session::open(where, error);
    ASSERT_NE(large, nullptr) << error.toStdString();
    const core::ItemPath path{"folder-3", "request-7"};
    const auto edit = [&](const std::string& url) {
        core::RequestItem item = *core::findRequest(large->collection(), path);
        item.request.url = url;
        large->updateRequest(path, item);
    };
    // The first save after opening loads and reads everything.
    edit("https://example.com/first");
    ASSERT_TRUE(large->flush());
    ASSERT_TRUE(waitForOwnWrites(*large, large->ownWritesAbsorbed(), large->fullLoads()));
    const int loads = large->fullLoads();
    const int absorbed = large->ownWritesAbsorbed();
    edit("https://example.com/second");
    QElapsedTimer timer;
    timer.start();
    ASSERT_TRUE(large->flush());
    const auto elapsedMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    EXPECT_EQ(large->fullLoads(), loads);
    EXPECT_LT(elapsedMs, 2000.0); // wide margin: a regression to a full reload is far slower
    RecordProperty("save_ms", std::to_string(elapsedMs));
    RecordProperty("save_files_read", std::to_string(large->lastSaveFilesRead()));
    // The watcher's report of that save: the app's own write, so no reload follows.
    QElapsedTimer follow;
    follow.start();
    ASSERT_TRUE(waitFor([&] { return large->ownWritesAbsorbed() > absorbed; },
                        [&] { return QString("loads %1").arg(large->fullLoads()); }));
    EXPECT_EQ(large->fullLoads(), loads);
    RecordProperty("follow_up_ms",
                   std::to_string(static_cast<double>(follow.nsecsElapsed()) / 1e6));
}

TEST_F(CollectionSession, SameStampReplaceReportedOnlyByItsDirectoryIsLoaded) {
    editUrl(listPets, "http://127.0.0.1/aaaa");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    // An outside tool replaces the file by rename, keeping its size and time; only the directory
    // is reported (as the Windows watcher does).
    session->blockWatcherForTest(true);
    const QString path = file("list-pets.request.yaml");
    const QString ours = readText(path);
    const auto stamp = std::filesystem::last_write_time(path.toStdU16String());
    QString theirs = ours;
    theirs.replace("/aaaa", "/bbbb");
    ASSERT_EQ(theirs.size(), ours.size());
    writeText(dir + "/list-pets.tmp", theirs);
    std::filesystem::last_write_time((dir + "/list-pets.tmp").toStdU16String(), stamp);
    std::filesystem::rename((dir + "/list-pets.tmp").toStdU16String(), path.toStdU16String());
    QTest::qWait(300); // let the real watcher's reports arrive and be dropped
    session->blockWatcherForTest(false);
    session->reportForTest(dir, true);
    ASSERT_TRUE(waitFor([this] { return urlOf(listPets) == "http://127.0.0.1/bbbb"; },
                        [this] { return QString::fromStdString(urlOf(listPets)); }));
    editUrl(listPets, "http://127.0.0.1/cccc");
    ASSERT_TRUE(session->flush());
    EXPECT_TRUE(readText(path).contains("/cccc"));
}

/// A directory reported with a trailing separator and doubled separators (on Windows, a path
/// spelled with `/` against keys built with `\\`) still matches the session's keys, so the
/// app's own write is recognised and no reload runs.
TEST_F(CollectionSession, ReportedPathSpellingDoesNotMatter) {
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    session->blockWatcherForTest(true);
    editUrl(listPets, "http://127.0.0.1/two");
    ASSERT_TRUE(session->flush());
    QTest::qWait(300); // drop the real watcher's reports of that save
    session->blockWatcherForTest(false);
    const int loads = session->fullLoads();
    const int absorbed = session->ownWritesAbsorbed();
    const QString native = QDir::toNativeSeparators(dir);
    QString spelled = native.mid(1); // keep the root as it is
    spelled.replace(QDir::separator(), QString(QDir::separator()) + QDir::separator());
    spelled.prepend(native.left(1));
    session->reportForTest(spelled + QDir::separator(), true);
    session->reportForTest(QDir::toNativeSeparators(file("list-pets.request.yaml")), false);
    ASSERT_TRUE(waitFor([&] { return session->ownWritesAbsorbed() > absorbed; },
                        [&] { return QString("loads %1").arg(session->fullLoads()); }));
    EXPECT_EQ(session->fullLoads(), loads);
}

namespace {
/// Makes `<dir>/later` a plain directory (no folder.yaml) that a load has seen, then, within what
/// is one tick of the file system's clock for that load (its time put back), turns it into a
/// folder with a request. The watcher's own reports are dropped throughout.
void makePlainDirectoryAFolderWithinOneTick(Session& session, const QString& dir) {
    session.blockWatcherForTest(true);
    ASSERT_TRUE(QDir(dir).mkdir("later"));
    writeText(dir + "/later/notes.txt", "mine\n");
    QTest::qWait(300); // drop the real watcher's reports
    session.blockWatcherForTest(false);
    const int loads = session.fullLoads();
    session.reportForTest(dir, true);
    ASSERT_TRUE(waitFor([&] { return session.fullLoads() > loads; },
                        [&] { return QString::number(session.fullLoads()); }));
    const auto later = (dir + "/later").toStdU16String();
    const auto stamp = std::filesystem::last_write_time(later);
    session.blockWatcherForTest(true);
    writeText(dir + "/later/folder.yaml", "name: Later\n");
    writeText(dir + "/later/extra.request.yaml", "name: Extra\nurl: http://127.0.0.1/extra\n");
    std::filesystem::last_write_time(later, stamp);
    QTest::qWait(300);
    session.blockWatcherForTest(false);
}
} // namespace

TEST_F(CollectionSession, SameTickChangeInAPlainDirectoryIsNotTakenForOwnWrites) {
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    makePlainDirectoryAFolderWithinOneTick(*session, dir);
    session->reportForTest(dir, true); // the root's report, late, as under load
    EXPECT_TRUE(waitFor(
        [this] { return core::findRequest(session->collection(), {"later", "extra"}) != nullptr; },
        [] { return QString("later/extra not loaded"); }));
}

TEST_F(CollectionSession, SameTickChangeInAPlainDirectoryIsSeenBeforeASave) {
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    makePlainDirectoryAFolderWithinOneTick(*session, dir);
    // Nothing reported: the save's own check of the stamps must not trust that time.
    const auto added = session->addRequest({}, "Other");
    ASSERT_TRUE(added.has_value()) << problems.join('\n').toStdString();
    EXPECT_NE(core::findRequest(session->collection(), {"later", "extra"}), nullptr);
}

TEST_F(CollectionSession, OwnSaveBesideLocalFilesIsNotFollowedByAFullLoad) {
    // A root-level request beside collection.local.yaml (current values) and tokens.local.yaml:
    // saves never read those, so only their stamps can show they did not change.
    session->blockWatcherForTest(true);
    writeText(file("collection.local.yaml"), "version: 1\nvalues:\n  base: x\n");
    writeText(file("tokens.local.yaml"), "version: 1\n");
    // Older than the racy window: their stamps alone are proof.
    const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::seconds(10);
    std::filesystem::last_write_time(file("collection.local.yaml").toStdU16String(), old);
    std::filesystem::last_write_time(file("tokens.local.yaml").toStdU16String(), old);
    QTest::qWait(300); // drop the real watcher's reports
    session->blockWatcherForTest(false);
    const int reloads = session->fullLoads();
    session->reportForTest(dir, true);
    ASSERT_TRUE(waitFor([&] { return session->fullLoads() > reloads; },
                        [&] { return QString::number(session->fullLoads()); }));
    ASSERT_TRUE(session->localState().collection.contains("base"));
    editUrl(listPets, "http://127.0.0.1/zero");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));

    const int loads = session->fullLoads();
    const int absorbed = session->ownWritesAbsorbed();
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitFor([&] { return session->ownWritesAbsorbed() > absorbed; },
                        [&] { return QString("loads %1").arg(session->fullLoads()); }));
    EXPECT_EQ(session->fullLoads(), loads);

    // An edit of collection.local.yaml made outside the app is still taken in.
    writeText(file("collection.local.yaml"), "version: 1\nvalues:\n  base: y\n  other: z\n");
    EXPECT_TRUE(waitFor([&] { return session->localState().collection.contains("other"); },
                        [&] { return QString("other missing"); }));
}

TEST_F(CollectionSession, SameTickBrokenEditIsNotOverwrittenByTheNextSave) {
    editUrl(listPets, "http://127.0.0.1/aaaa");
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    // By hand, in the clock tick of our write (same size, its time put back), before the watcher
    // reports it: the file no longer parses.
    session->blockWatcherForTest(true);
    const QString path = file("list-pets.request.yaml");
    const QString ours = readText(path);
    QString broken = ours;
    broken.replace("name: L", "name: [");
    ASSERT_NE(broken, ours);
    ASSERT_EQ(broken.size(), ours.size());
    const auto stamp = std::filesystem::last_write_time(path.toStdU16String());
    writeText(path, broken);
    std::filesystem::last_write_time(path.toStdU16String(), stamp);
    // Pending edits of that request, then a save.
    editUrl(listPets, "http://127.0.0.1/bbbb");
    session->flush();
    session->blockWatcherForTest(false);
    EXPECT_EQ(readText(path).toStdString(), broken.toStdString());
}

/// Each watched file and directory has one spelling (`/` separators, nothing doubled), whatever
/// path built it: a re-watch after a save (`root / "f/x.request.yaml"`) and a full re-arm
/// (`root / "f" / "x.request.yaml"`) differ on Windows. Two spellings of one file there leave a
/// stale entry, and the next re-arm reported "Too many files to watch".
TEST_F(CollectionSession, WatchedPathsHaveOneSpellingAfterSavesAndMoves) {
    const auto folder = session->addFolder({}, "F");
    ASSERT_TRUE(folder.has_value());
    for (const char* name : {"A", "B"}) {
        ASSERT_TRUE(session->addRequest(*folder, name).has_value());
    }
    ASSERT_TRUE(session->flush());
    ASSERT_TRUE(session->moveItem({"f", "b"}, {"f"}, 0).has_value());
    ASSERT_TRUE(session->moveItem(listPets, {"f"}, 0).has_value());
    // A reload re-arms every watch twice.
    const int loads = session->fullLoads();
    writeText(dir + "/outside.request.yaml", "name: Outside\nurl: http://127.0.0.1/o\n");
    ASSERT_TRUE(waitFor([&] { return session->fullLoads() > loads; },
                        [&] { return QString::number(session->fullLoads()); }));
    const QStringList watched = session->watchedPathsForTest();
    ASSERT_FALSE(watched.isEmpty());
    QSet<QString> files;
    for (const auto& p : watched) {
        EXPECT_EQ(p.toStdString(), QDir::cleanPath(p).toStdString());
        EXPECT_FALSE(files.contains(QFileInfo(p).absoluteFilePath())) << p.toStdString();
        files.insert(QFileInfo(p).absoluteFilePath());
    }
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

namespace {
/// Gives every file and directory in @p dir (and @p dir itself) the time @p when, as a file
/// server whose clock differs from the client's would.
void setEveryTime(const QString& dir, std::filesystem::file_time_type when) {
    const std::filesystem::path root(dir.toStdU16String());
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::filesystem::last_write_time(it->path(), when, ec);
    }
    std::filesystem::last_write_time(root, when, ec);
}
} // namespace

/// A stamp is racy when it is recent by the client's clock or newer than it, and when it is
/// recent next to the time of the last file the session wrote (the file system's own clock): a
/// file server whose clock runs 10 s behind or ahead of the client's still has its same-tick
/// changes found before a save.
TEST_F(CollectionSession, FutureAndPastStampsAreStillChecked) {
    const auto other = session->addRequest({}, "Other");
    ASSERT_TRUE(other.has_value()) << problems.join('\n').toStdString();
    int round = 0;
    for (const auto shift : {std::chrono::seconds(10), std::chrono::seconds(-10)}) {
        SCOPED_TRACE(shift.count());
        ++round;
        editUrl(*other, "http://127.0.0.1/o" + std::to_string(round));
        ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
        ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
        session->blockWatcherForTest(true);
        // The server's clock: every time is `shift` away from the client's.
        const auto when = std::filesystem::file_time_type::clock::now() + shift;
        setEveryTime(dir, when);
        // The session takes those stamps in (a report of the root, handled as usual).
        const int absorbed = session->ownWritesAbsorbed();
        const int loads = session->fullLoads();
        session->reportForTest(dir, true);
        ASSERT_TRUE(waitForOwnWrites(*session, absorbed, loads));
        // An outside edit in the same tick: same size, same time, nothing reported.
        const QString path = file("list-pets.request.yaml");
        const QString before = readText(path);
        const std::string oldUrl = urlOf(listPets);
        const std::string newUrl = round == 1 ? "http://127.0.0.1/fut" : "http://127.0.0.1/pas";
        QString after = before;
        after.replace(QString::fromStdString(oldUrl), QString::fromStdString(newUrl));
        ASSERT_NE(after, before);
        ASSERT_EQ(after.size(), before.size());
        writeText(path, after);
        std::filesystem::last_write_time(path.toStdU16String(), when);
        // A save of the other request must take it in first.
        editUrl(*other, "http://127.0.0.1/p" + std::to_string(round));
        ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
        session->blockWatcherForTest(false);
        EXPECT_EQ(urlOf(listPets), newUrl);
        EXPECT_TRUE(readText(path).contains(QString::fromStdString(newUrl)));
    }
}

/// Paths the save builds itself (`root / rel`) are normal already: a save normalises only the
/// paths the watcher reported.
TEST_F(CollectionSession, SaveNormalisesOnlyReportedPaths) {
    const auto folder = session->addFolder({}, "F");
    ASSERT_TRUE(folder.has_value());
    for (const char* name : {"A", "B", "C"}) {
        ASSERT_TRUE(session->addRequest(*folder, name).has_value());
    }
    editUrl(listPets, "http://127.0.0.1/one");
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    session->blockWatcherForTest(true);
    // Two reports, then a save (which reloads, as something was reported).
    auto calls = mr::storage::pathKeyCallsForTest();
    session->reportForTest(file("list-pets.request.yaml"), false);
    session->reportForTest(dir + "/f/", true);
    editUrl(listPets, "http://127.0.0.1/two");
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    EXPECT_LE(mr::storage::pathKeyCallsForTest() - calls, 2U);
    // Nothing reported: a save normalises nothing.
    calls = mr::storage::pathKeyCallsForTest();
    editUrl(listPets, "http://127.0.0.1/three");
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    EXPECT_EQ(mr::storage::pathKeyCallsForTest() - calls, 0U);
    session->blockWatcherForTest(false);
    EXPECT_TRUE(readText(file("list-pets.request.yaml")).contains("/three"));
}

/// On Windows the watcher holds no handle on the folders of the collection: another program can
/// rename a watched sub-folder while the collection is open, and the session follows.
TEST_F(CollectionSession, WatchedSubfolderCanBeRenamed) {
#ifdef _WIN32
    const auto folder = session->addFolder({}, "Sub");
    ASSERT_TRUE(folder.has_value());
    ASSERT_TRUE(session->addRequest(*folder, "Inner").has_value());
    ASSERT_TRUE(session->flush()) << problems.join('\n').toStdString();
    ASSERT_TRUE(waitForOwnWrites(*session, session->ownWritesAbsorbed(), session->fullLoads()));
    const std::wstring from = QDir::toNativeSeparators(dir + "/sub").toStdWString();
    const std::wstring to = QDir::toNativeSeparators(dir + "/renamed").toStdWString();
    ASSERT_TRUE(::MoveFileExW(from.c_str(), to.c_str(), 0) != 0) << ::GetLastError();
    EXPECT_TRUE(waitFor(
        [this] {
            return core::findRequest(session->collection(), {"renamed", "inner"}) != nullptr;
        },
        [] { return QString("renamed/inner not loaded"); }));
#else
    GTEST_SKIP() << "Windows only: other systems let a watched directory be renamed";
#endif
}

TEST(TreeWatch, ChangesMapToWatcherReports) {
    using mr::ui::detail::TreeChange;
    using mr::ui::detail::TreeReport;
    using mr::ui::detail::treeReports;
    const QString root = "C:/work/coll";
    // A file written: the file only.
    EXPECT_EQ(
        treeReports(root, "folder\\get.yaml", TreeChange::Modified, false),
        (std::vector<TreeReport>{{.path = "C:/work/coll/folder/get.yaml", .directory = false}}));
    // A directory's own write time: nothing.
    EXPECT_TRUE(treeReports(root, "folder", TreeChange::Modified, true).empty());
    // A file replaced by a rename (an editor's save): its directory and the file itself, so a
    // watched file in a directory that is not watched (left out of the model) is still seen.
    const std::vector<TreeReport> both{
        {.path = "C:/work/coll/broken", .directory = true},
        {.path = "C:/work/coll/broken/folder.yaml", .directory = false}};
    for (const TreeChange change :
         {TreeChange::Added, TreeChange::Removed, TreeChange::RenamedOld, TreeChange::RenamedNew}) {
        EXPECT_EQ(treeReports(root, "broken\\folder.yaml", change, false), both);
    }
    // At the root, with `/` separators.
    EXPECT_EQ(
        treeReports(root, "collection.yaml", TreeChange::RenamedNew, false),
        (std::vector<TreeReport>{{.path = "C:/work/coll", .directory = true},
                                 {.path = "C:/work/coll/collection.yaml", .directory = false}}));
}

TEST(TreeWatch, GitNamesAreSkipped) {
    using mr::ui::detail::TreeChange;
    using mr::ui::detail::treeReports;
    const QString root = "C:/work/coll";
    for (const TreeChange change : {TreeChange::Added, TreeChange::Removed, TreeChange::Modified,
                                    TreeChange::RenamedOld, TreeChange::RenamedNew}) {
        // The repository's own directory, below the root or in a submodule (whose `.git` may be a
        // file), with either separator and as Windows may spell it.
        for (const QString name : {".git", ".git\\HEAD", ".git/objects/ab/cd", "sub\\.git",
                                   "sub\\.git\\x", "sub/.git/x", ".GIT\\index"}) {
            EXPECT_TRUE(treeReports(root, name, change, false).empty())
                << name.toStdString() << " reported";
        }
        // Names that only look like it are the collection's.
        for (const QString name : {".gitignore", "a.git.yaml", "sub\\.gitignore", "x.git"}) {
            EXPECT_FALSE(treeReports(root, name, change, false).empty())
                << name.toStdString() << " not reported";
        }
    }
}

TEST(TreeWatch, RefusedRootIsRetriedOnce) {
    using mr::ui::detail::TreeWatchRetries;
    const std::filesystem::path root = "C:/work/coll";
    // Refused once (a share blip): the next rearm tries the tree watch again; refused a second
    // time, the root is watched per folder until the collection is reopened.
    TreeWatchRetries refused;
    EXPECT_TRUE(refused.mayTry(root));
    EXPECT_FALSE(refused.refused(root)) << "gave up after one refusal";
    EXPECT_TRUE(refused.mayTry(root));
    EXPECT_TRUE(refused.refused(root)) << "did not give up after two refusals";
    for (int rearm = 0; rearm < 3; ++rearm) {
        EXPECT_FALSE(refused.mayTry(root));
    }
    EXPECT_TRUE(refused.mayTry("C:/work/other")) << "another root is not refused";

    // A root whose watch delivered changes and was lost later is retried at every rearm.
    TreeWatchRetries lost;
    for (int rearm = 0; rearm < 5; ++rearm) {
        EXPECT_TRUE(lost.mayTry(root));
        lost.delivered(root);
    }
    // A refusal followed by a watch that worked is forgotten: one more refusal is retried.
    EXPECT_FALSE(lost.refused(root));
    lost.delivered(root);
    EXPECT_FALSE(lost.refused(root));
    EXPECT_TRUE(lost.mayTry(root));
}
