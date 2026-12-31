#include "mr/core/resource.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "resource_add.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QHash>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>
#include <mr/storage/store.h>
#include <qt_wait.h>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif

namespace {

namespace core = mr::core;
using mr::ui::CollectionSession;
using Tree = mr::ui::CollectionTree;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;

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

QStringList childTexts(const QTreeWidgetItem* item) {
    QStringList texts;
    for (int i = 0; i < item->childCount(); ++i) {
        texts << item->child(i)->text(0);
    }
    return texts;
}

QStringList tabTexts(const RequestTabs* tabs) {
    QStringList texts;
    for (int i = 0; i < tabs->count(); ++i) {
        texts << tabs->tabText(i);
    }
    return texts;
}

/// A window with collection "Petstore" (folder "petstore") holding folder "pets" with
/// "List pets" (GET /list), "Create pet" (POST) and "Delete pet" (DELETE).
class CollectionTree : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/petstore";
        window.show();
        session = window.createCollection(dir, "Petstore");
        ASSERT_NE(session, nullptr);
        tree = window.findChild<Tree*>("collectionTree");
        ASSERT_NE(tree, nullptr);
        tabs = window.findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
        const auto folder = session->addFolder({}, "pets");
        ASSERT_TRUE(folder.has_value());
        listPets = add("List pets", "GET", "http://127.0.0.1/list");
        createPet = add("Create pet", "POST", "http://127.0.0.1/create");
        deletePet = add("Delete pet", "DELETE", "http://127.0.0.1/delete");
        ASSERT_TRUE(session->flush());
        tree->expandAll();
    }

    core::ItemPath add(const QString& name, const std::string& method, const std::string& url) {
        const auto path = session->addRequest({"pets"}, name);
        EXPECT_TRUE(path.has_value());
        if (!path) {
            return {};
        }
        core::RequestItem item = *core::findRequest(session->collection(), *path);
        item.request.method = method;
        item.request.url = url;
        session->updateRequest(*path, item);
        return *path;
    }

    [[nodiscard]] QString file(const QString& rel) const { return dir + "/" + rel; }

    /// Clicks the tree row of `path` in `session`.
    void click(const core::ItemPath& path) {
        QTreeWidgetItem* item = tree->itemFor(session, path);
        ASSERT_NE(item, nullptr);
        tree->scrollToItem(item);
        const QRect rect = tree->visualItemRect(item);
        ASSERT_TRUE(rect.isValid());
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, rect.center());
    }

    static QLineEdit* urlEdit(RequestEditor* editor) {
        return editor == nullptr ? nullptr : editor->findChild<QLineEdit*>("urlEdit");
    }

    QTemporaryDir tmp;
    QString dir;
    MainWindow window;
    CollectionSession* session = nullptr;
    Tree* tree = nullptr;
    RequestTabs* tabs = nullptr;
    core::ItemPath listPets;
    core::ItemPath createPet;
    core::ItemPath deletePet;
};

} // namespace

TEST_F(CollectionTree, ShowsCollectionInDisplayOrder) {
    ASSERT_EQ(tree->topLevelItemCount(), 1);
    const QTreeWidgetItem* root = tree->topLevelItem(0);
    EXPECT_EQ(root->text(0), "Petstore");
    EXPECT_EQ(childTexts(root), QStringList{"pets"});
    EXPECT_EQ(childTexts(root->child(0)),
              (QStringList{"GET List pets", "POST Create pet", "DEL Delete pet"}));
}

TEST_F(CollectionTree, ClickingRequestOpensTab) {
    const int before = tabs->count();
    click(listPets);
    ASSERT_EQ(tabs->count(), before + 1);
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), "GET List pets");
    QLineEdit* url = urlEdit(tabs->currentEditor());
    ASSERT_NE(url, nullptr);
    EXPECT_EQ(url->text(), "http://127.0.0.1/list");
}

TEST_F(CollectionTree, ClickingAgainFocusesSameTab) {
    click(listPets);
    RequestEditor* first = tabs->currentEditor();
    click(createPet);
    EXPECT_NE(tabs->currentEditor(), first);
    const int count = tabs->count();
    click(listPets);
    EXPECT_EQ(tabs->count(), count);
    EXPECT_EQ(tabs->currentEditor(), first);
}

TEST_F(CollectionTree, EditingInTabAutosavesToDisk) {
    click(listPets);
    QLineEdit* url = urlEdit(tabs->currentEditor());
    ASSERT_NE(url, nullptr);
    QTest::keyClicks(url, "/typed");
    EXPECT_TRUE(tabs->isModified(tabs->currentEditor()));
    EXPECT_TRUE(tabs->unsavedReason(tabs->currentEditor()).isEmpty()); // no mark while waiting
    const QString path = file("pets/list-pets.request.yaml");
    ASSERT_TRUE(waitForContains([&] { return readText(path); }, "/list/typed"));
    ASSERT_TRUE(waitFor([&] { return tabs->tabText(tabs->currentIndex()) == "GET List pets"; },
                        [&] { return tabs->tabText(tabs->currentIndex()); }));
}

TEST_F(CollectionTree, RenameUpdatesTreeAndTab) {
    click(listPets);
    RequestEditor* editor = tabs->currentEditor();
    const auto renamed = tree->renameItem(session, listPets, "All pets");
    ASSERT_TRUE(renamed.has_value());
    const core::ItemPath expected{"pets", "all-pets"};
    EXPECT_EQ(*renamed, expected);
    QTreeWidgetItem* item = tree->itemFor(session, expected);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->text(0), "GET All pets");
    EXPECT_EQ(tree->itemFor(session, listPets), nullptr);
    EXPECT_EQ(tabs->editorFor(tabs->collectionDirOf(editor), expected), editor);
    EXPECT_EQ(tabs->tabText(tabs->indexOf(editor)), "GET All pets");

    QTest::keyClicks(urlEdit(editor), "/renamed");
    ASSERT_TRUE(waitForContains([&] { return readText(file("pets/all-pets.request.yaml")); },
                                "/list/renamed"));
    EXPECT_FALSE(QFile::exists(file("pets/list-pets.request.yaml")));
}

TEST_F(CollectionTree, RenameFolderRetargetsOpenTabs) {
    click(listPets);
    RequestEditor* editor = tabs->currentEditor();
    ASSERT_TRUE(tree->renameItem(session, {"pets"}, "Animals").has_value());
    const core::ItemPath expected{"animals", "list-pets"};
    EXPECT_EQ(tabs->pathOf(editor), expected);
    QTest::keyClicks(urlEdit(editor), "/moved");
    ASSERT_TRUE(waitForContains([&] { return readText(file("animals/list-pets.request.yaml")); },
                                "/list/moved"));
}

TEST_F(CollectionTree, DeleteClosesTab) {
    click(listPets);
    click(createPet);
    const QString dirKey = tabs->collectionDirOf(tabs->currentEditor());
    const int count = tabs->count();
    ASSERT_TRUE(tree->deleteItem(session, listPets));
    EXPECT_EQ(tabs->count(), count - 1);
    EXPECT_EQ(tabs->editorFor(dirKey, listPets), nullptr);
    EXPECT_NE(tabs->editorFor(dirKey, createPet), nullptr);
    EXPECT_EQ(tree->itemFor(session, listPets), nullptr);
    EXPECT_FALSE(QFile::exists(file("pets/list-pets.request.yaml")));
}

TEST_F(CollectionTree, ExternalChangeUpdatesUnmodifiedTab) {
    click(listPets);
    QLineEdit* url = urlEdit(tabs->currentEditor());
    ASSERT_NE(url, nullptr);
    const QString path = file("pets/list-pets.request.yaml");
    QString text = readText(path);
    ASSERT_TRUE(text.contains("http://127.0.0.1/list"));
    text.replace("http://127.0.0.1/list", "http://127.0.0.1/external");
    writeText(path, text);
    ASSERT_TRUE(waitFor([&] { return url->text() == "http://127.0.0.1/external"; },
                        [&] { return url->text(); }));
    EXPECT_TRUE(tabs->unsavedReason(tabs->currentEditor()).isEmpty());
}

TEST_F(CollectionTree, TitleAndFileLabelFollowCurrentTab) {
    FIND(fileLabel, QLabel, window, "fileLabel");
    EXPECT_EQ(window.windowTitle(), "Millenium Requester");
    click(listPets);
    EXPECT_EQ(window.windowTitle(), "Millenium Requester - [Petstore]");
    EXPECT_EQ(fileLabel->text(), "petstore/pets/list-pets");
    tabs->setCurrentIndex(0); // the scratch tab
    EXPECT_EQ(window.windowTitle(), "Millenium Requester");
    EXPECT_EQ(fileLabel->text(), "");
}

TEST_F(CollectionTree, CloseCollectionClosesTabsAndFlushes) {
    click(listPets);
    QTest::keyClicks(urlEdit(tabs->currentEditor()), "/flushed");
    window.closeCollection(session);
    session = nullptr;
    EXPECT_EQ(tree->topLevelItemCount(), 0);
    EXPECT_EQ(tabTexts(tabs), QStringList{"GET Untitled"});
    EXPECT_TRUE(readText(file("pets/list-pets.request.yaml")).contains("/list/flushed"));
}

TEST_F(CollectionTree, OpeningSameDirectoryAgainSelectsIt) {
    EXPECT_EQ(window.openCollection(dir + "/"), session);
    EXPECT_EQ(tree->topLevelItemCount(), 1);
}

TEST_F(CollectionTree, ThousandRequestTreeBuildsQuickly) {
    QTemporaryDir bigTmp;
    ASSERT_TRUE(bigTmp.isValid());
    core::Collection c;
    c.name = "Big";
    for (int f = 0; f < 10; ++f) {
        core::Folder folder;
        folder.slug = "folder-" + std::to_string(f);
        folder.name = "Folder " + std::to_string(f);
        for (int r = 0; r < 100; ++r) {
            core::RequestItem item;
            item.slug = "request-" + std::to_string(r);
            item.name = "Request " + std::to_string(r);
            item.request.method = r % 2 == 0 ? "GET" : "DELETE";
            item.request.url = "http://127.0.0.1/" + std::to_string(r);
            folder.requests.push_back(item);
        }
        c.root.folders.push_back(folder);
    }
    const QString bigDir = bigTmp.path() + "/big";
    const std::filesystem::path bigPath = bigDir.toStdU16String();
    ASSERT_TRUE(mr::storage::createCollection(bigPath, "Big").ok);
    ASSERT_TRUE(mr::storage::saveCollection(bigPath, c).ok);
    QString error;
    auto big = CollectionSession::open(bigDir, error);
    ASSERT_NE(big, nullptr) << error.toStdString();

    Tree bigTree;
    QElapsedTimer timer;
    timer.start();
    bigTree.addSession(big.get());
    const qint64 elapsed = timer.elapsed();
#ifdef NDEBUG
    constexpr qint64 kLimitMs = 300;
#else
    constexpr qint64 kLimitMs = 1500;
#endif
    EXPECT_LT(elapsed, kLimitMs);
    ASSERT_EQ(bigTree.topLevelItemCount(), 1);
    int requests = 0;
    for (int i = 0; i < bigTree.topLevelItem(0)->childCount(); ++i) {
        requests += bigTree.topLevelItem(0)->child(i)->childCount();
    }
    EXPECT_EQ(requests, 1000);
}

TEST_F(CollectionTree, RequestRemovedOnDiskKeepsTabOpen) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    ASSERT_TRUE(QFile::remove(file("pets/create-pet.request.yaml")));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Create pet was removed on disk"));
    EXPECT_EQ(tabs->indexOf(editor), tabs->currentIndex());
    EXPECT_TRUE(tabs->isModified(editor));
    EXPECT_EQ(tabs->unsavedReason(editor), "the file was removed");
    EXPECT_EQ(tree->itemFor(session, createPet), nullptr);
    // Left untouched, an orphan is never written back.
    QTest::qWait(static_cast<int>((mr::ui::kReloadDelay + mr::ui::kAutosaveDelay).count()) + 400);
    EXPECT_FALSE(QFile::exists(file("pets/create-pet.request.yaml")));
    EXPECT_TRUE(tabs->isModified(editor));
    EXPECT_EQ(tabs->unsavedReason(editor), "the file was removed");
    // The first edit recreates it.
    QTest::keyClicks(urlEdit(editor), "/still");
    ASSERT_TRUE(waitForContains([&] { return readText(file("pets/create-pet.request.yaml")); },
                                "/create/still"));
    EXPECT_TRUE(waitFor([&] { return tabs->unsavedReason(editor).isEmpty(); },
                        [&] { return tabs->unsavedReason(editor); }));
}

TEST_F(CollectionTree, FolderBackThenTypingShowsNoMark) {
    click(listPets);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    ASSERT_TRUE(QDir().rename(dir, dir + "-away"));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "no longer available"));
    ASSERT_TRUE(QDir().rename(dir + "-away", dir));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "is back"));
    QTest::keyClicks(urlEdit(editor), "/z");
    EXPECT_TRUE(tabs->unsavedReason(editor).isEmpty()) << tabs->unsavedReason(editor).toStdString();
}

#ifndef Q_OS_WIN
TEST_F(CollectionTree, FailedSaveShowsItalicUntilSaved) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    click(listPets);
    RequestEditor* editor = tabs->currentEditor();
    const QString pets = file("pets");
    const QFileDevice::Permissions normal = QFileInfo(pets).permissions();
    ASSERT_TRUE(QFile::setPermissions(pets, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    QTest::keyClicks(urlEdit(editor), "/x");
    const bool marked = waitFor([&] { return !tabs->unsavedReason(editor).isEmpty(); },
                                [] { return QString("no unsaved reason"); });
    if (!marked) {
        QFile::setPermissions(pets, normal);
    }
    ASSERT_TRUE(marked);
    EXPECT_EQ(tabs->unsavedReason(editor), session->lastSaveError());
    EXPECT_EQ(tabs->tabToolTip(tabs->indexOf(editor)), "Not saved: " + session->lastSaveError());
    QTest::keyClicks(urlEdit(editor), "/y");
    EXPECT_FALSE(tabs->unsavedReason(editor).isEmpty()); // still failing: stays marked
    ASSERT_TRUE(QFile::setPermissions(pets, normal));
    EXPECT_TRUE(waitFor([&] { return tabs->unsavedReason(editor).isEmpty(); },
                        [&] { return tabs->unsavedReason(editor); }));
    EXPECT_TRUE(readText(file("pets/list-pets.request.yaml")).contains("/x/y"));
}
#endif

TEST_F(CollectionTree, EditingOrphanRecreatesRequest) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    const QString path = file("pets/create-pet.request.yaml");
    ASSERT_TRUE(QFile::remove(path));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Create pet was removed on disk"));
    QTest::keyClicks(urlEdit(editor), "/again");
    ASSERT_TRUE(waitForContains([&] { return readText(path); }, "/create/again"));
    EXPECT_EQ(message->text(), "Create pet was recreated from your edits");
    ASSERT_TRUE(waitFor([&] { return !tabs->isModified(editor); },
                        [&] { return tabs->tabText(tabs->indexOf(editor)); }));
    EXPECT_NE(tree->itemFor(session, createPet), nullptr);
    EXPECT_EQ(tabs->pathOf(editor), createPet);
}

TEST_F(CollectionTree, EditingOrphanThenQuitKeepsText) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    const QString path = file("pets/create-pet.request.yaml");
    ASSERT_TRUE(QFile::remove(path));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Create pet was removed on disk"));
    QTest::keyClicks(urlEdit(editor), "/quit");
    window.close();
    EXPECT_TRUE(readText(path).contains("/create/quit"));
}

TEST_F(CollectionTree, F2RenamesOnce) {
    tree->setCurrentItem(tree->itemFor(session, listPets));
    tree->setFocus();
    int moves = 0;
    QObject::connect(session, &CollectionSession::itemMoved, [&] { ++moves; });
    int dialogs = 0;
    QTimer acceptor;
    QObject::connect(&acceptor, &QTimer::timeout, [&] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            ++dialogs;
            dialog->setTextValue(QString("Renamed %1").arg(dialogs));
            dialog->accept();
        }
    });
    acceptor.start(20);
    QTest::keyClick(tree, Qt::Key_F2);
    QTest::qWait(300); // a second dialog would show up here
    acceptor.stop();
    EXPECT_EQ(dialogs, 1);
    EXPECT_EQ(moves, 1);
    EXPECT_NE(tree->itemFor(session, {"pets", "renamed-1"}), nullptr);
}

TEST_F(CollectionTree, OrphanReappearingOnDiskKeepsTabEdits) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    const QString path = file("pets/create-pet.request.yaml");
    const QString original = readText(path);
    ASSERT_TRUE(QFile::remove(path));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Create pet was removed on disk"));
    QTest::keyClicks(urlEdit(editor), "/mine");
    writeText(path, original); // the file comes back, e.g. `git checkout`
    ASSERT_TRUE(waitForContains([&] { return readText(path); }, "/create/mine"));
    ASSERT_TRUE(waitFor([&] { return !tabs->isModified(editor); },
                        [&] { return tabs->tabText(tabs->indexOf(editor)); }));
}

TEST_F(CollectionTree, ClosingTabDuringReloadDoesNotOrphanIt) {
    click(createPet);
    RequestEditor* dirty = tabs->currentEditor();
    QTest::keyClicks(urlEdit(dirty), "/dirty"); // the session has pending edits
    click(listPets);
    RequestEditor* closing = tabs->currentEditor();
    // Closing a tab after the current one leaves the current tab (and the status bar) alone.
    tabs->setCurrentWidget(dirty);
    FIND(message, QLabel, window, "statusMessage");
    message->clear();
    ASSERT_TRUE(QFile::remove(file("pets/list-pets.request.yaml")));
    tabs->closeEditor(closing); // flushes, and the flush reloads first: before the watcher fires
    QTest::qWait(static_cast<int>((mr::ui::kReloadDelay + mr::ui::kAutosaveDelay).count()) + 400);
    EXPECT_FALSE(message->text().contains("List pets was removed on disk"))
        << message->text().toStdString();

    click(deletePet);
    RequestEditor* fresh = tabs->currentEditor();
    QTest::keyClicks(urlEdit(fresh), "/new");
    ASSERT_TRUE(waitForContains([&] { return readText(file("pets/delete-pet.request.yaml")); },
                                "/delete/new"));
    ASSERT_TRUE(waitFor([&] { return !tabs->isModified(fresh); },
                        [&] { return tabs->tabText(tabs->indexOf(fresh)); }));
}

TEST_F(CollectionTree, RebuildKeepsExpansion) {
    ASSERT_TRUE(session->addFolder({}, "owners").has_value());
    ASSERT_TRUE(session->addRequest({"owners"}, "List owners").has_value());
    tree->expandAll();
    tree->itemFor(session, {"owners"})->setExpanded(false);
    ASSERT_TRUE(tree->renameItem(session, deletePet, "Remove pet").has_value());
    QTreeWidgetItem* pets = tree->itemFor(session, {"pets"});
    QTreeWidgetItem* owners = tree->itemFor(session, {"owners"});
    ASSERT_NE(pets, nullptr);
    ASSERT_NE(owners, nullptr);
    EXPECT_TRUE(tree->itemFor(session, {})->isExpanded());
    EXPECT_TRUE(pets->isExpanded());
    EXPECT_FALSE(owners->isExpanded());
}

TEST_F(CollectionTree, CollectionMenuActsOnCurrentItem) {
    QMenu* menu = nullptr;
    for (QAction* action : window.menuBar()->actions()) {
        if (action->text() == "&Collection") {
            menu = action->menu();
        }
    }
    ASSERT_NE(menu, nullptr);
    QHash<QString, QAction*> actions;
    for (QAction* action : menu->actions()) {
        if (!action->isSeparator()) {
            actions.insert(action->text(), action);
        }
    }
    const QStringList expected{"New &Request...", "New &Folder...",  "Re&name...\tF2",
                               "D&uplicate",      "&Delete...\tDel", "&Close Collection"};
    for (const auto& text : expected) {
        ASSERT_TRUE(actions.contains(text)) << text.toStdString();
    }

    tree->setCurrentItem(nullptr);
    for (const auto& text : expected) {
        EXPECT_FALSE(actions[text]->isEnabled()) << text.toStdString();
    }
    tree->setCurrentItem(tree->itemFor(session, {}));
    EXPECT_TRUE(actions["New &Request..."]->isEnabled());
    EXPECT_FALSE(actions["Re&name...\tF2"]->isEnabled());
    EXPECT_FALSE(actions["D&uplicate"]->isEnabled());
    EXPECT_FALSE(actions["&Delete...\tDel"]->isEnabled());
    EXPECT_TRUE(actions["&Close Collection"]->isEnabled());
    tree->setCurrentItem(tree->itemFor(session, {"pets"}));
    EXPECT_TRUE(actions["Re&name...\tF2"]->isEnabled());
    EXPECT_TRUE(actions["D&uplicate"]->isEnabled());
    tree->setCurrentItem(tree->itemFor(session, listPets));
    EXPECT_TRUE(actions["D&uplicate"]->isEnabled());
    EXPECT_TRUE(actions["&Delete...\tDel"]->isEnabled());

    actions["D&uplicate"]->trigger();
    EXPECT_TRUE(childTexts(tree->itemFor(session, {"pets"})).contains("GET List pets copy"));
    tree->setCurrentItem(tree->itemFor(session, {}));
    actions["&Close Collection"]->trigger();
    session = nullptr;
    EXPECT_EQ(tree->topLevelItemCount(), 0);
}

TEST_F(CollectionTree, DuplicateFolderSelectsCopy) {
    tree->setCurrentItem(tree->itemFor(session, {"pets"}));
    const auto copy = tree->duplicateItem(session, {"pets"});
    ASSERT_TRUE(copy.has_value());
    EXPECT_EQ(*copy, core::ItemPath{"pets-copy"});
    const QTreeWidgetItem* root = tree->topLevelItem(0);
    EXPECT_EQ(childTexts(root), (QStringList{"pets", "pets copy"}));
    QTreeWidgetItem* item = tree->itemFor(session, *copy);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(tree->currentItem(), item);
    EXPECT_EQ(childTexts(item), childTexts(tree->itemFor(session, {"pets"})));
}

TEST_F(CollectionTree, DuplicateRequestSelectsCopy) {
    const auto copy = tree->duplicateItem(session, listPets);
    ASSERT_TRUE(copy.has_value());
    EXPECT_EQ(tree->currentItem(), tree->itemFor(session, *copy));
}

TEST_F(CollectionTree, EnterOnRequestOpensTab) {
    QTreeWidgetItem* item = tree->itemFor(session, deletePet);
    ASSERT_NE(item, nullptr);
    tree->setCurrentItem(item);
    QTest::keyClick(tree, Qt::Key_Return);
    EXPECT_EQ(tabs->tabText(tabs->currentIndex()), "DELETE Delete pet");
}

TEST_F(CollectionTree, UntouchedOrphanTakesReappearingFile) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    const QString path = file("pets/create-pet.request.yaml");
    ASSERT_TRUE(QFile::remove(path));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Create pet was removed on disk"));
    // Back with other content, e.g. `git checkout` of another branch.
    const QString other = "name: Create pet\nmethod: PUT\nurl: http://127.0.0.1/other-branch\n";
    writeText(path, other);
    ASSERT_TRUE(waitForContains([&] { return urlEdit(editor)->text(); }, "/other-branch"));
    EXPECT_FALSE(tabs->isModified(editor));
    QTest::qWait(static_cast<int>((mr::ui::kReloadDelay + mr::ui::kAutosaveDelay).count()) + 400);
    EXPECT_EQ(readText(path), other);
    EXPECT_FALSE(tabs->isModified(editor));
}

TEST_F(CollectionTree, TouchedOrphanKeepsEditsWhenFileReappears) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    const QString path = file("pets/create-pet.request.yaml");
    const QString original = readText(path);
    const QString folderYaml = readText(file("pets/folder.yaml"));
    ASSERT_TRUE(QDir(file("pets")).removeRecursively());
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Create pet was removed on disk"));
    // A plain directory of the same name: the request cannot be put back there.
    ASSERT_TRUE(QDir(dir).mkdir("pets"));
    writeText(file("pets/notes.txt"), "mine\n");
    QTest::keyClicks(urlEdit(editor), "/touched");
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "could not be put back"));
    EXPECT_TRUE(tabs->isModified(editor));
    EXPECT_FALSE(QFile::exists(file("pets/folder.yaml")));
    EXPECT_EQ(window.unsavedEditsReport(), QStringList{"Create pet"});
    // The folder comes back (e.g. `git checkout`): the tab's edits win and are written.
    writeText(file("pets/folder.yaml"), folderYaml);
    writeText(path, original);
    ASSERT_TRUE(waitForContains([&] { return readText(path); }, "/create/touched"));
    EXPECT_TRUE(waitForContains([&] { return message->text(); }, "your edits were kept"));
    EXPECT_TRUE(waitFor([&] { return !tabs->isModified(editor); },
                        [&] { return tabs->tabText(tabs->indexOf(editor)); }));
    EXPECT_TRUE(window.unsavedEditsReport().isEmpty());
}

TEST_F(CollectionTree, UnsavedEditsReportListsStuckEdits) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    EXPECT_TRUE(window.unsavedEditsReport().isEmpty());
    // The collection goes away by losing collection.yaml (as `git checkout` of a branch without
    // it does). Renaming the directory would fail on Windows: the watcher holds handles on its
    // sub-folder "pets", and a directory with open handles below it cannot be renamed.
    const QString yaml = readText(file("collection.yaml"));
    ASSERT_TRUE(QFile::remove(file("collection.yaml")));
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "no longer available"));
    QTest::keyClicks(urlEdit(editor), "/stuck");
    EXPECT_EQ(window.unsavedEditsReport(), QStringList{"Create pet"});
    EXPECT_EQ(window.unsavedEditsReport(session), QStringList{"Create pet"});
    EXPECT_FALSE(readText(file("pets/create-pet.request.yaml")).contains("/create/stuck"));
    writeText(file("collection.yaml"), yaml);
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "is back; your edits were saved"));
    EXPECT_TRUE(window.unsavedEditsReport().isEmpty());
    EXPECT_TRUE(readText(file("pets/create-pet.request.yaml")).contains("/create/stuck"));
}

TEST_F(CollectionTree, OpeningThroughSymlinkSelectsSameCollection) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    const QString link = tmp.path() + "/link";
    ASSERT_TRUE(QFile::link(dir, link));
    EXPECT_EQ(window.openCollection(link), session);
    EXPECT_EQ(window.openCollection(link + "/"), session);
    EXPECT_EQ(tree->topLevelItemCount(), 1);
#endif
}

TEST_F(CollectionTree, RenameDialogIgnoresItemChangedMeanwhile) {
    tree->setCurrentItem(tree->itemFor(session, listPets));
    tree->setFocus();
    FIND(message, QLabel, window, "statusMessage");
    int dialogs = 0;
    QTimer acceptor;
    QObject::connect(&acceptor, &QTimer::timeout, [&] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            if (++dialogs == 1) {
                // Another change lands while the dialog is open: same slug, other name.
                ASSERT_TRUE(session->renameItem(listPets, "LIST PETS").has_value());
            }
            dialog->setTextValue("Renamed");
            dialog->accept();
        }
    });
    acceptor.start(20);
    QTest::keyClick(tree, Qt::Key_F2);
    QTest::qWait(200);
    acceptor.stop();
    EXPECT_EQ(dialogs, 1);
    EXPECT_EQ(message->text(), "The item changed while the dialog was open");
    ASSERT_NE(core::findRequest(session->collection(), listPets), nullptr);
    EXPECT_EQ(core::findRequest(session->collection(), listPets)->name, "LIST PETS");
    EXPECT_EQ(tree->itemFor(session, {"pets", "renamed"}), nullptr);
}

TEST_F(CollectionTree, DeleteDialogIgnoresItemChangedMeanwhile) {
    tree->setCurrentItem(tree->itemFor(session, listPets));
    tree->setFocus();
    FIND(message, QLabel, window, "statusMessage");
    int dialogs = 0;
    QTimer acceptor;
    QObject::connect(&acceptor, &QTimer::timeout, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (++dialogs == 1) {
                ASSERT_TRUE(session->renameItem(listPets, "LIST PETS").has_value());
            }
            box->button(QMessageBox::Yes)->click();
        }
    });
    acceptor.start(20);
    QTest::keyClick(tree, Qt::Key_Delete);
    QTest::qWait(200);
    acceptor.stop();
    EXPECT_EQ(dialogs, 1);
    EXPECT_EQ(message->text(), "The item changed while the dialog was open");
    EXPECT_NE(core::findRequest(session->collection(), listPets), nullptr);
    EXPECT_TRUE(QFile::exists(file("pets/list-pets.request.yaml")));
}

TEST_F(CollectionTree, TreeShowsOptAbbreviation) {
    const auto path = add("Probe", "OPTIONS", "http://127.0.0.1/probe");
    ASSERT_TRUE(session->flush());
    QTreeWidgetItem* item = tree->itemFor(session, path);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->text(0), "OPT Probe");
    EXPECT_EQ(Tree::requestLabel(*core::findRequest(session->collection(), path)), "OPT Probe");
}

TEST_F(CollectionTree, CollectionActionOnVanishedTargetSaysNothingSelected) {
    QAction* rename = nullptr;
    QAction* del = nullptr;
    for (QAction* action : window.menuBar()->actions()) {
        if (action->text() == "&Collection") {
            for (QAction* entry : action->menu()->actions()) {
                if (entry->text() == "Re&name...\tF2") {
                    rename = entry;
                } else if (entry->text() == "&Delete...\tDel") {
                    del = entry;
                }
            }
        }
    }
    ASSERT_NE(rename, nullptr);
    ASSERT_NE(del, nullptr);
    tree->setCurrentItem(tree->itemFor(session, listPets));
    ASSERT_TRUE(rename->isEnabled());
    // The model loses the request without the tree being told: the row is stale.
    session->blockSignals(true);
    ASSERT_TRUE(session->removeItem(listPets));
    session->blockSignals(false);
    ASSERT_NE(tree->itemFor(session, listPets), nullptr);
    QSignalSpy messages(tree, &Tree::statusMessage);
    rename->trigger();
    del->trigger();
    ASSERT_EQ(messages.count(), 2);
    EXPECT_EQ(messages.at(0).at(0).toString(), "Nothing selected");
    EXPECT_EQ(messages.at(1).at(0).toString(), "Nothing selected");
}

TEST_F(CollectionTree, TitleFollowsCollectionRenameOnDisk) {
    click(listPets);
    ASSERT_EQ(window.windowTitle(), "Millenium Requester - [Petstore]");
    QString yaml = readText(file("collection.yaml"));
    ASSERT_TRUE(yaml.contains("name: Petstore"));
    yaml.replace("name: Petstore", "name: Pet Emporium");
    writeText(file("collection.yaml"), yaml);
    ASSERT_TRUE(
        waitFor([&] { return window.windowTitle() == "Millenium Requester - [Pet Emporium]"; },
                [&] { return window.windowTitle(); }));
    EXPECT_EQ(tree->topLevelItem(0)->text(0), "Pet Emporium");
}

TEST_F(CollectionTree, FailingRestoreIsNotRetriedPerKeystroke) {
    click(createPet);
    RequestEditor* editor = tabs->currentEditor();
    FIND(message, QLabel, window, "statusMessage");
    ASSERT_TRUE(QDir(file("pets")).removeRecursively());
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Create pet was removed on disk"));
    // A plain directory of the same name: the request cannot be put back there.
    ASSERT_TRUE(QDir(dir).mkdir("pets"));
    writeText(file("pets/notes.txt"), "mine\n");
    int problems = 0;
    QObject::connect(session, &CollectionSession::problem, [&](const QString&) { ++problems; });
    QTest::keyClicks(urlEdit(editor), "/12345");
    EXPECT_EQ(problems, 1);
    EXPECT_TRUE(message->text().contains("could not be put back")) << message->text().toStdString();
    EXPECT_TRUE(tabs->isModified(editor));
    EXPECT_EQ(window.unsavedEditsReport(), QStringList{"Create pet"});
}

namespace {

core::GeneratedResource categories() {
    core::ResourceOptions o;
    o.path = "/api/v1/categories";
    o.folderName = "categories";
    o.variable = "categories:last_id";
    return core::makeResource(o);
}

} // namespace

TEST_F(CollectionTree, NewResourceCreatesVersionAndFiles) {
    const auto path = tree->newResource(session, categories());
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (core::ItemPath{"api", "v1", "categories"}));
    for (const char* slug : {"list", "create", "show", "update", "delete"}) {
        EXPECT_TRUE(QFileInfo::exists(file(QString("api/v1/categories/%1.request.yaml").arg(slug))))
            << slug;
    }
    QFile script(file("api/v1/categories/create.test.js"));
    ASSERT_TRUE(script.open(QIODevice::ReadOnly));
    EXPECT_TRUE(script.readAll().contains("folder.set('categories:last_id'"));
    QFile collection(file("collection.yaml"));
    ASSERT_TRUE(collection.open(QIODevice::ReadOnly));
    EXPECT_FALSE(collection.readAll().contains("categories:last_id"));
    const core::Folder* api = core::findFolder(session->collection(), {"api"});
    ASSERT_NE(api, nullptr);
    EXPECT_TRUE(api->variables.empty());
    const core::Folder* v1 = core::findFolder(session->collection(), {"api", "v1"});
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->variables, (std::vector<core::Variable>{{"categories:last_id", "", false}}));
    QFile folderYaml(file("api/v1/folder.yaml"));
    ASSERT_TRUE(folderYaml.open(QIODevice::ReadOnly));
    EXPECT_TRUE(folderYaml.readAll().contains("categories:last_id"));
    EXPECT_EQ(tree->currentItem(), tree->itemFor(session, *path));
}

TEST_F(CollectionTree, ReusesExistingVersionFolder) {
    ASSERT_TRUE(session->addFolder({}, "api").has_value());
    ASSERT_TRUE(session->addFolder({"api"}, "v1").has_value());
    // Where the user clicked does not matter: the path starts at the root.
    tree->setCurrentItem(tree->itemFor(session, {"api", "v1"}));
    const auto path = tree->newResource(session, categories());
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (core::ItemPath{"api", "v1", "categories"}));
    EXPECT_FALSE(QFileInfo::exists(file("api/v1/v1")));
    EXPECT_FALSE(QFileInfo::exists(file("api/v1/api")));
    EXPECT_FALSE(QFileInfo::exists(file("api-2")));
    const core::Folder* api = core::findFolder(session->collection(), {"api"});
    ASSERT_NE(api, nullptr);
    EXPECT_EQ(api->folders.size(), 1U);
    const core::Folder* v1 = core::findFolder(session->collection(), {"api", "v1"});
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->variables, (std::vector<core::Variable>{{"categories:last_id", "", false}}));
    EXPECT_EQ(v1->folders.size(), 1U);
}

TEST_F(CollectionTree, NewResourceKeepsVersionVariablesChangedOnDisk) {
    ASSERT_TRUE(session->addFolder({}, "api").has_value());
    ASSERT_TRUE(session->addFolder({"api"}, "v1").has_value());
    ASSERT_TRUE(session->updateFolderVariables({"api", "v1"}, {{"foo", "", false}}));
    QFile withFoo(file("api/v1/folder.yaml"));
    ASSERT_TRUE(withFoo.open(QIODevice::ReadOnly));
    const QString onDisk = QString::fromUtf8(withFoo.readAll());
    withFoo.close();
    ASSERT_TRUE(session->updateFolderVariables({"api", "v1"}, {}));
    // An outside change (a git pull) the watcher has not reported yet.
    writeText(file("api/v1/folder.yaml"), onDisk);
    ASSERT_TRUE(tree->newResource(session, categories()).has_value());
    const core::Folder* v1 = core::findFolder(session->collection(), {"api", "v1"});
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->variables,
              (std::vector<core::Variable>{{"foo", "", false}, {"categories:last_id", "", false}}));
}

TEST_F(CollectionTree, NewResourceReusesFirstShownOfSameNamedFolders) {
    ASSERT_TRUE(session->addFolder({}, "api").has_value());
    const auto first = session->addFolder({"api"}, "v1");
    const auto second = session->addFolder({"api"}, "v1");
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    ASSERT_NE(*first, *second);
    // Shown first in the tree, though loaded second.
    const auto moved = session->moveItem(*second, {"api"}, 0);
    ASSERT_TRUE(moved.has_value());
    const auto path = tree->newResource(session, categories());
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (core::ItemPath{"api", moved->back(), "categories"}));
}

#ifndef Q_OS_WIN // read-only directories do not stop writes on Windows
TEST_F(CollectionTree, NewResourceFailedSaveSaysSo) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    const QFileDevice::Permissions normal = QFileInfo(dir).permissions();
    ASSERT_TRUE(QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const auto out = mr::ui::detail::addResource(*session, {}, categories());
    ASSERT_TRUE(QFile::setPermissions(dir, normal));
    EXPECT_FALSE(out.path.has_value());
    EXPECT_EQ(out.message, "Could not add the resource: it could not be saved");
}

TEST_F(CollectionTree, NewResourceReportsUndeclaredVariable) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "read-only directories do not stop root";
    }
    ASSERT_TRUE(session->addFolder({}, "api").has_value());
    ASSERT_TRUE(session->addFolder({"api"}, "v1").has_value());
    const QString v1 = file("api/v1");
    const QFileDevice::Permissions normal = QFileInfo(v1).permissions();
    // Lock v1 once the resource is in, so declaring the variable on it fails.
    const auto lock = QObject::connect(session, &CollectionSession::structureChanged, [&] {
        if (QFileInfo::exists(file("api/v1/categories"))) {
            QFile::setPermissions(v1, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
        }
    });
    const auto out = mr::ui::detail::addResource(*session, {}, categories());
    QObject::disconnect(lock);
    ASSERT_TRUE(QFile::setPermissions(v1, normal));
    ASSERT_TRUE(out.path.has_value());
    EXPECT_EQ(*out.path, (core::ItemPath{"api", "v1", "categories"}));
    EXPECT_EQ(out.message,
              R"(Added the resource, but could not declare "categories:last_id" on its folder)");
}
#endif

TEST_F(CollectionTree, NewResourceCreatesMissingLevels) {
    ASSERT_TRUE(session->addFolder({}, "api").has_value());
    const auto path = tree->newResource(session, categories());
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (core::ItemPath{"api", "v1", "categories"}));
    const core::Folder* api = core::findFolder(session->collection(), {"api"});
    ASSERT_NE(api, nullptr);
    EXPECT_TRUE(api->variables.empty());
    const core::Folder* v1 = core::findFolder(session->collection(), {"api", "v1"});
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->variables, (std::vector<core::Variable>{{"categories:last_id", "", false}}));
}

TEST_F(CollectionTree, NewResourceTwiceAddsSecondFolder) {
    const auto first = tree->newResource(session, categories());
    ASSERT_TRUE(first.has_value());
    const auto second = tree->newResource(session, categories());
    ASSERT_TRUE(second.has_value());
    EXPECT_NE(*first, *second);
    EXPECT_EQ(second->size(), 3U);
    const core::Folder* v1 = core::findFolder(session->collection(), {"api", "v1"});
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->folders.size(), 2U);
    EXPECT_EQ(v1->variables.size(), 1U);
    const core::Folder* api = core::findFolder(session->collection(), {"api"});
    ASSERT_NE(api, nullptr);
    EXPECT_EQ(api->folders.size(), 1U);
}

TEST_F(CollectionTree, NewResourceWithoutVersionKeepsPlainFolders) {
    core::ResourceOptions o;
    o.path = "/api/v1/tags";
    o.folderName = "tags";
    o.variable = "tags:last_id";
    o.useVersionFolder = false;
    const auto path = tree->newResource(session, core::makeResource(o));
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (core::ItemPath{"api", "v1", "tags"}));
    const core::Folder* v1 = core::findFolder(session->collection(), {"api", "v1"});
    ASSERT_NE(v1, nullptr);
    EXPECT_TRUE(v1->variables.empty());
}

TEST_F(CollectionTree, NewResourceWithoutVersionDeclaresOnCollection) {
    core::ResourceOptions o;
    o.path = "/api/v1/tags";
    o.folderName = "tags";
    o.variable = "tags:last_id";
    o.useVersionFolder = false;
    ASSERT_TRUE(tree->newResource(session, core::makeResource(o)).has_value());
    QFile collection(file("collection.yaml"));
    ASSERT_TRUE(collection.open(QIODevice::ReadOnly));
    EXPECT_TRUE(collection.readAll().contains("tags:last_id"));
}

TEST_F(CollectionTree, EnvironmentDeclaredVariableIsNotRedeclared) {
    const auto env = session->addEnvironment("dev");
    ASSERT_TRUE(env.has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables(*env, {{"categories:last_id", "", false}}));
    core::ResourceOptions o;
    o.path = "/api/v1/categories";
    o.folderName = "categories";
    o.variable = "categories:last_id";
    o.useVersionFolder = false;
    ASSERT_TRUE(tree->newResource(session, core::makeResource(o)).has_value());
    QFile collection(file("collection.yaml"));
    ASSERT_TRUE(collection.open(QIODevice::ReadOnly));
    EXPECT_FALSE(collection.readAll().contains("categories:last_id"));
}

TEST_F(CollectionTree, NewResourceActionInMenus) {
    FIND(action, QAction, *tree, "newResourceAction");
    tree->setCurrentItem(tree->itemFor(session, {}));
    EXPECT_TRUE(action->isEnabled());
    tree->setCurrentItem(nullptr);
    EXPECT_FALSE(action->isEnabled());
    QMenu* menu = nullptr;
    for (QAction* a : window.menuBar()->actions()) {
        if (a->text() == "&Collection") {
            menu = a->menu();
        }
    }
    ASSERT_NE(menu, nullptr);
    const QList<QAction*> actions = menu->actions();
    const auto folderAt = std::find_if(actions.begin(), actions.end(),
                                       [](QAction* a) { return a->text() == "New &Folder..."; });
    ASSERT_NE(folderAt, actions.end());
    ASSERT_NE(folderAt + 1, actions.end());
    EXPECT_EQ(*(folderAt + 1), action);
}

TEST_F(CollectionTree, NewResourceDialogShowsNoteAndCreates) {
    const auto env = session->addEnvironment("dev");
    ASSERT_TRUE(env.has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables(*env, {{"tags:last_id", "", false}}));
    tree->setCurrentItem(tree->itemFor(session, {}));
    QString note;
    bool noteVisible = false;
    bool versionHidesNote = false;
    int dialogs = 0;
    QTimer driver;
    QObject::connect(&driver, &QTimer::timeout, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr || dialog->objectName() != "newResourceDialog") {
            return;
        }
        ++dialogs;
        auto* path = dialog->findChild<QLineEdit*>("resourcePath");
        auto* version = dialog->findChild<QCheckBox*>("resourceVersion");
        auto* label = dialog->findChild<QLabel*>("resourceNote");
        auto* create = dialog->findChild<QPushButton*>("resourceCreateButton");
        if (path == nullptr || version == nullptr || label == nullptr || create == nullptr) {
            dialog->reject();
            return;
        }
        path->setText("/api/v1/tags");
        versionHidesNote = label->isHidden();
        version->setChecked(false);
        note = label->text();
        noteVisible = !label->isHidden();
        create->click();
    });
    driver.start(20);
    FIND(action, QAction, *tree, "newResourceAction");
    action->trigger();
    driver.stop();
    EXPECT_EQ(dialogs, 1);
    EXPECT_TRUE(versionHidesNote); // the folder variable wins over the environment
    EXPECT_TRUE(noteVisible);
    EXPECT_EQ(note, R"("tags:last_id" is declared by an environment, which wins over the )"
                    "collection; the requests use that one");
    EXPECT_TRUE(QFileInfo::exists(file("api/v1/tags/create.request.yaml")));
    EXPECT_EQ(tree->currentItem(), tree->itemFor(session, {"api", "v1", "tags"}));
}
