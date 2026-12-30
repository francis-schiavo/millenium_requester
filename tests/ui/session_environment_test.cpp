#include "mr/ui/app_state.h"
#include "mr/ui/collection_session.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using Session = mr::ui::CollectionSession;

QString readText(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

void writeText(const QString& path, const QString& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate)) << path.toStdString();
    f.write(text.toUtf8());
}

core::Variable var(std::string name, std::string value, bool secret = false) {
    return core::Variable{.name = std::move(name), .value = std::move(value), .secret = secret};
}

const core::Environment* findEnv(const Session& s, const std::string& slug) {
    for (const auto& e : s.collection().environments) {
        if (e.slug == slug) {
            return &e;
        }
    }
    return nullptr;
}

/// Bytes of every file below `root` that is not a `*.local.yaml`.
std::map<QString, std::pair<QByteArray, QDateTime>> trackedBytes(const QString& root) {
    std::map<QString, std::pair<QByteArray, QDateTime>> out;
    QDirIterator it(root, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(".local.yaml")) {
            continue;
        }
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            out[path] = {f.readAll(), QFileInfo(path).lastModified()};
        }
    }
    return out;
}

class SessionEnvironment : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        QString error;
        session = Session::create(dir, "Pets", error);
        ASSERT_NE(session, nullptr) << error.toStdString();
        connectSignals();
    }

    void connectSignals() {
        QObject::connect(session.get(), &Session::problem,
                         [this](const QString& m) { problems << m; });
        QObject::connect(session.get(), &Session::environmentsChanged, [this] { ++changes; });
    }

    [[nodiscard]] QString file(const QString& rel) const { return dir + "/" + rel; }

    /// A session with environments dev ("Dev") and prod ("Prod"), `host` declared in dev.
    void seed() {
        ASSERT_TRUE(session->addEnvironment("Dev").has_value());
        ASSERT_TRUE(session->addEnvironment("Prod").has_value());
        ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("host", "dev.example")}));
        ASSERT_TRUE(session->updateCollectionVariables({var("base", "b")}));
        problems.clear();
        changes = 0;
    }

    QTemporaryDir tmp;
    QString dir;
    std::unique_ptr<Session> session;
    QStringList problems;
    int changes = 0;
};

} // namespace

TEST_F(SessionEnvironment, CurrentValuesNeverTouchTrackedFiles) {
    seed();
    const auto before = trackedBytes(dir);
    ASSERT_TRUE(session->setCurrentValue(std::string("dev"), "host", "local.example"));
    ASSERT_TRUE(session->setCurrentValue(std::nullopt, "base", "cur"));
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(session->setActiveEnvironment(i % 2 == 0 ? "dev" : "prod"));
    }
    ASSERT_TRUE(session->setActiveEnvironment(std::nullopt));
    EXPECT_EQ(session->localState().environments.at("dev").at("host"), "local.example");
    EXPECT_EQ(session->localState().collection.at("base"), "cur");
    EXPECT_TRUE(readText(file("collection.local.yaml")).contains("cur"));
    EXPECT_TRUE(readText(file("environments/dev.local.yaml")).contains("local.example"));
    EXPECT_EQ(trackedBytes(dir), before);
    ASSERT_TRUE(session->setCurrentValue(std::string("dev"), "host", std::nullopt));
    ASSERT_TRUE(session->setCurrentValue(std::nullopt, "base", std::nullopt));
    EXPECT_TRUE(session->localState().environments.at("dev").empty());
    EXPECT_FALSE(readText(file("environments/dev.local.yaml")).contains("local.example"));
    EXPECT_FALSE(readText(file("collection.local.yaml")).contains("cur"));
    EXPECT_EQ(trackedBytes(dir), before);
    EXPECT_FALSE(session->setCurrentValue(std::string("nope"), "x", "1"));
    EXPECT_FALSE(session->setActiveEnvironment("nope"));
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

TEST_F(SessionEnvironment, AddRenameDuplicateRemoveEnvironment) {
    writeText(file("environments/notes.txt"), "mine");
    writeText(file("environments/notes/keep.txt"), "a plain directory owns the name");
    writeText(file("environments/staging/keep.txt"), "so does this one");
    const auto dev = session->addEnvironment("Dev");
    ASSERT_EQ(dev, std::optional<std::string>("dev"));
    EXPECT_TRUE(QFileInfo::exists(file("environments/dev.yaml")));
    EXPECT_GE(changes, 1);
    // A name in use on disk is never reused.
    const auto second = session->addEnvironment("Notes");
    ASSERT_TRUE(second.has_value());
    EXPECT_NE(*second, "notes");
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("a", "1"), var("s", "", true)}));
    ASSERT_TRUE(session->setCurrentValue(std::string("dev"), "s", "secret"));
    // Display-name-only rename keeps the files.
    ASSERT_TRUE(session->renameEnvironment("dev", "DEV"));
    EXPECT_TRUE(QFileInfo::exists(file("environments/dev.yaml")));
    EXPECT_TRUE(readText(file("environments/dev.yaml")).contains("DEV"));
    ASSERT_TRUE(session->setActiveEnvironment("dev"));
    // A slug change renames the file and its local file; the active choice follows.
    ASSERT_TRUE(session->renameEnvironment("dev", "Staging"));
    EXPECT_FALSE(QFileInfo::exists(file("environments/dev.yaml")));
    EXPECT_FALSE(QFileInfo::exists(file("environments/dev.local.yaml")));
    EXPECT_TRUE(QFileInfo::exists(file("environments/staging-2.yaml")) ||
                QFileInfo::exists(file("environments/staging.yaml")));
    const auto renamed = findEnv(*session, "staging-2") != nullptr ? "staging-2" : "staging";
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>(renamed));
    EXPECT_EQ(session->localState().environments.at(renamed).at("s"), "secret");
    EXPECT_TRUE(
        readText(file(QString("environments/%1.local.yaml").arg(renamed))).contains("secret"));
    EXPECT_NE(std::string(renamed), "staging"); // the directory staging is in use
    // Duplicate.
    const auto copy = session->duplicateEnvironment(renamed);
    ASSERT_TRUE(copy.has_value());
    EXPECT_EQ(findEnv(*session, *copy)->name, "Staging copy");
    EXPECT_EQ(findEnv(*session, *copy)->variables, findEnv(*session, renamed)->variables);
    EXPECT_TRUE(QFileInfo::exists(file(QString("environments/%1.yaml").arg(copy->c_str()))));
    // Remove keeps what is not ours.
    ASSERT_TRUE(session->removeEnvironment(renamed));
    EXPECT_FALSE(QFileInfo::exists(file(QString("environments/%1.yaml").arg(renamed))));
    EXPECT_FALSE(QFileInfo::exists(file(QString("environments/%1.local.yaml").arg(renamed))));
    EXPECT_TRUE(QFileInfo::exists(file("environments/notes.txt")));
    EXPECT_TRUE(QFileInfo::exists(file("environments/staging/keep.txt")));
    EXPECT_EQ(session->activeEnvironment(), std::nullopt);
    EXPECT_EQ(findEnv(*session, renamed), nullptr);
    EXPECT_FALSE(session->removeEnvironment("nope"));
    EXPECT_FALSE(session->renameEnvironment("nope", "x"));
}

TEST_F(SessionEnvironment, ActiveEnvironmentDeletedOnDisk) {
    seed();
    ASSERT_TRUE(session->setActiveEnvironment("dev"));
    changes = 0;
    ASSERT_TRUE(QFile::remove(file("environments/dev.yaml")));
    ASSERT_TRUE(waitFor([&] { return session->activeEnvironment() == std::nullopt; },
                        [&] { return QString("still active"); }));
    EXPECT_GE(changes, 1);
    ASSERT_TRUE(waitFor([&] { return !problems.isEmpty(); }, [&] { return problems.join('\n'); }));
    const QString message = "Environment \"Dev\" no longer exists; using no environment";
    EXPECT_TRUE(problems.contains(message)) << problems.join('\n').toStdString();
    // Another reload does not repeat it.
    writeText(file("environments/qa.yaml"), "version: 1\nname: QA\n");
    ASSERT_TRUE(waitFor([&] { return findEnv(*session, "qa") != nullptr; },
                        [&] { return QString("qa missing"); }));
    EXPECT_EQ(problems.count(message), 1) << problems.join('\n').toStdString();
    EXPECT_EQ(findEnv(*session, "dev"), nullptr);
}

TEST_F(SessionEnvironment, ExternalEnvironmentEditIsMerged) {
    seed();
    changes = 0;
    writeText(file("environments/dev.yaml"),
              "version: 1\nname: Dev\nvariables:\n  - name: host\n    value: changed.example\n");
    ASSERT_TRUE(waitFor(
        [&] {
            const auto* e = findEnv(*session, "dev");
            return e != nullptr && !e->variables.empty() &&
                   e->variables[0].value == "changed.example";
        },
        [&] { return QString("not merged"); }));
    EXPECT_GE(changes, 1);
    // A new environment and a local file written by another program.
    changes = 0;
    writeText(file("environments/qa.yaml"), "version: 1\nname: QA\n");
    writeText(file("environments/qa.local.yaml"), "version: 1\nvalues:\n  k: v\n");
    ASSERT_TRUE(waitFor([&] { return findEnv(*session, "qa") != nullptr; },
                        [&] { return QString("qa missing"); }));
    ASSERT_TRUE(waitFor(
        [&] {
            const auto it = session->localState().environments.find("qa");
            return it != session->localState().environments.end() && it->second.contains("k");
        },
        [&] { return QString("local missing"); }));
    EXPECT_GE(changes, 1);
    // Collection variables edited by hand.
    writeText(file("collection.local.yaml"), "version: 1\nvalues:\n  base: x\n");
    ASSERT_TRUE(waitFor([&] { return session->localState().collection.contains("base"); },
                        [&] { return QString("collection local missing"); }));
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

TEST_F(SessionEnvironment, ActiveEnvironmentIsRemembered) {
    seed();
    ASSERT_TRUE(session->setActiveEnvironment("prod"));
    QSettings settings(tmp.path() + "/settings.ini", QSettings::IniFormat);
    {
        mr::ui::AppState state(settings);
        EXPECT_EQ(state.activeEnvironment(dir), "");
        state.setActiveEnvironment(dir, QString::fromStdString(*session->activeEnvironment()));
    }
    session.reset();
    QSettings again(tmp.path() + "/settings.ini", QSettings::IniFormat);
    mr::ui::AppState state(again);
    EXPECT_EQ(state.activeEnvironment(dir), "prod");
    EXPECT_EQ(state.activeEnvironment(dir + "/"), "prod"); // cleaned
    EXPECT_EQ(state.activeEnvironment(tmp.path() + "/other"), "");
    QString error;
    session = Session::open(dir, error);
    ASSERT_NE(session, nullptr) << error.toStdString();
    EXPECT_EQ(session->activeEnvironment(), std::nullopt);
    EXPECT_TRUE(session->setActiveEnvironment(state.activeEnvironment(dir).toStdString()));
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>("prod"));
    state.setActiveEnvironment(dir, "");
    EXPECT_EQ(state.activeEnvironment(dir), "");
}

TEST_F(SessionEnvironment, FailedEnvironmentSaveRollsBack) {
#ifdef Q_OS_WIN
    GTEST_SKIP() << "needs a read-only directory";
#else
    seed();
    ASSERT_TRUE(session->setActiveEnvironment("dev"));
    const auto envsBefore = session->collection().environments;
    const auto varsBefore = session->collection().variables;
    const auto localBefore = session->localState();
    const QString envDir = file("environments");
    ASSERT_TRUE(QFile::setPermissions(envDir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    struct Restore {
        QString path;
        ~Restore() {
            QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                            QFileDevice::ExeOwner);
        }
    } restore{envDir};
    {
        QFile probe(envDir + "/probe");
        if (probe.open(QIODevice::WriteOnly)) {
            GTEST_SKIP() << "permissions are not enforced (running as root?)";
        }
    }
    problems.clear();
    EXPECT_FALSE(session->addEnvironment("Third").has_value());
    EXPECT_FALSE(session->duplicateEnvironment("dev").has_value());
    EXPECT_FALSE(session->updateEnvironmentVariables("dev", {var("z", "1")}));
    EXPECT_FALSE(session->renameEnvironment("dev", "Else"));
    EXPECT_FALSE(session->setCurrentValue(std::string("dev"), "host", "x"));
    EXPECT_EQ(session->collection().environments, envsBefore);
    EXPECT_EQ(session->collection().variables, varsBefore);
    EXPECT_EQ(session->localState(), localBefore);
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>("dev"));
    EXPECT_FALSE(problems.isEmpty());
    // The files cannot be deleted: the environment stays (and stays active).
    EXPECT_FALSE(session->removeEnvironment("dev"));
    EXPECT_EQ(session->collection().environments, envsBefore);
    EXPECT_EQ(session->activeEnvironment(), std::optional<std::string>("dev"));
    EXPECT_TRUE(QFileInfo::exists(file("environments/dev.yaml")));
#endif
}

TEST_F(SessionEnvironment, EnvironmentsNameTakenByAFileIsNeverOverwritten) {
    QTemporaryDir other;
    ASSERT_TRUE(other.isValid());
    const QString where = other.path() + "/hand";
    writeText(where + "/collection.yaml", "version: 1\nname: Hand\n");
    writeText(where + "/environments", "not a directory");
    QString error;
    auto hand = Session::open(where, error);
    ASSERT_NE(hand, nullptr) << error.toStdString();
    QStringList seen;
    QObject::connect(hand.get(), &Session::problem, [&](const QString& m) { seen << m; });
    EXPECT_FALSE(hand->addEnvironment("Third").has_value());
    EXPECT_TRUE(hand->collection().environments.empty());
    EXPECT_FALSE(seen.isEmpty());
    EXPECT_EQ(readText(where + "/environments"), "not a directory");
}

TEST_F(SessionEnvironment, BrokenLocalFileDoesNotBlockOtherCurrentValues) {
    seed();
    writeText(file("environments/dev.local.yaml"), "values: [broken\n");
    ASSERT_TRUE(waitFor([&] { return !problems.isEmpty(); }, [&] { return problems.join('\n'); }));
    problems.clear();
    ASSERT_TRUE(session->setCurrentValue(std::string("prod"), "host", "p"));
    ASSERT_TRUE(session->setCurrentValue(std::nullopt, "base", "c"));
    EXPECT_TRUE(readText(file("environments/prod.local.yaml")).contains("p"));
    EXPECT_TRUE(readText(file("collection.local.yaml")).contains("c"));
    EXPECT_EQ(readText(file("environments/dev.local.yaml")), "values: [broken\n");
    EXPECT_EQ(session->localState().environments.at("prod").at("host"), "p");
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
    // Changing the unreadable file itself is refused and nothing else is lost.
    EXPECT_FALSE(session->setCurrentValue(std::string("dev"), "host", "x"));
    EXPECT_EQ(session->localState().environments.at("prod").at("host"), "p");
    EXPECT_EQ(readText(file("environments/dev.local.yaml")), "values: [broken\n");
}

TEST_F(SessionEnvironment, MissingGitignoreIsCreatedBeforeLocalFile) {
    seed();
    ASSERT_TRUE(QFile::remove(file(".gitignore")));
    ASSERT_TRUE(session->setCurrentValue(std::string("dev"), "host", "local.example"));
    EXPECT_EQ(readText(file(".gitignore")), "*.local.yaml\n");
    EXPECT_TRUE(problems.isEmpty()) << problems.join('\n').toStdString();
}

TEST_F(SessionEnvironment, UncoveringGitignoreIsReportedOnce) {
    seed();
    writeText(file(".gitignore"), "build/\n");
    ASSERT_TRUE(session->setCurrentValue(std::string("dev"), "host", "a"));
    ASSERT_TRUE(session->setCurrentValue(std::nullopt, "base", "b"));
    ASSERT_TRUE(session->setCurrentValue(std::string("prod"), "host", "c"));
    EXPECT_EQ(readText(file(".gitignore")), "build/\n");
    int hits = 0;
    for (const auto& m : problems) {
        hits += m.contains(".gitignore does not exclude *.local.yaml; current and secret values "
                           "may be committed")
                    ? 1
                    : 0;
    }
    EXPECT_EQ(hits, 1) << problems.join('\n').toStdString();
}

namespace {

/// Adds folder `pets` with folder variable `id` and current value `7`; returns its path.
core::ItemPath addPetsWithValue(Session& s) {
    const auto pets = s.addFolder({}, "pets");
    EXPECT_TRUE(pets.has_value());
    EXPECT_TRUE(s.updateFolderVariables(*pets, {var("id", "0")}));
    EXPECT_TRUE(s.setFolderCurrentValue(*pets, "id", std::string("7")));
    return pets.value_or(core::ItemPath{});
}

} // namespace

TEST_F(SessionEnvironment, FolderVariablesSave) {
    const auto pets = addPetsWithValue(*session);
    EXPECT_TRUE(readText(dir + "/pets/folder.yaml").contains("name: id"));
    EXPECT_TRUE(readText(dir + "/pets/folder.local.yaml").contains("7"));
    EXPECT_FALSE(readText(dir + "/pets/folder.yaml").contains("7"));
    EXPECT_EQ(session->localState().folders.at("pets").at("id"), "7");
    EXPECT_TRUE(session->setFolderCurrentValue(pets, "id", std::nullopt));
    EXPECT_FALSE(session->localState().folders.at("pets").contains("id"));
}

TEST_F(SessionEnvironment, RenameKeepsFolderCurrentValues) {
    const auto pets = addPetsWithValue(*session);
    const auto renamed = session->renameItem(pets, "Dogs");
    ASSERT_TRUE(renamed.has_value());
    EXPECT_EQ(session->localState().folders.at("dogs").at("id"), "7");
    EXPECT_FALSE(session->localState().folders.contains("pets"));
    EXPECT_TRUE(readText(dir + "/dogs/folder.local.yaml").contains("7"));
}

TEST_F(SessionEnvironment, MoveKeepsFolderCurrentValues) {
    const auto pets = addPetsWithValue(*session);
    const auto inner = session->addFolder(pets, "cats");
    ASSERT_TRUE(inner.has_value());
    ASSERT_TRUE(session->setFolderCurrentValue(*inner, "c", std::string("1")));
    const auto zoo = session->addFolder({}, "zoo");
    ASSERT_TRUE(zoo.has_value());
    const auto moved = session->moveItem(pets, *zoo, 0);
    ASSERT_TRUE(moved.has_value());
    EXPECT_EQ(session->localState().folders.at("zoo/pets").at("id"), "7");
    EXPECT_EQ(session->localState().folders.at("zoo/pets/cats").at("c"), "1");
    EXPECT_FALSE(session->localState().folders.contains("pets"));
}

TEST_F(SessionEnvironment, DuplicateCopiesStoredNotCurrent) {
    const auto pets = addPetsWithValue(*session);
    const auto copy = session->duplicateFolder(pets);
    ASSERT_TRUE(copy.has_value());
    const core::Folder* f = core::findFolder(session->collection(), *copy);
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(f->variables, (std::vector<core::Variable>{var("id", "0")}));
    EXPECT_FALSE(session->localState().folders.contains(core::folderKey(*copy)));
}

TEST_F(SessionEnvironment, FolderEditDroppedWhenFolderGone) {
    addPetsWithValue(*session);
    QStringList problems;
    QObject::connect(session.get(), &Session::problem, [&](const QString& m) { problems << m; });
    session->applyVariableEdits(std::nullopt,
                                {{core::EditScope::Folder, "id", "9", core::ItemPath{"gone"}}});
    EXPECT_TRUE(problems.contains(R"(Not saved: the folder of "id" changed during the send)"))
        << problems.join("|").toStdString();
    EXPECT_FALSE(session->localState().folders.contains("gone"));
    session->applyVariableEdits(std::nullopt,
                                {{core::EditScope::Folder, "id", "9", core::ItemPath{"pets"}}});
    EXPECT_EQ(session->localState().folders.at("pets").at("id"), "9");
}

TEST_F(SessionEnvironment, OutsideEditOfFolderLocalReloads) {
    addPetsWithValue(*session);
    writeText(dir + "/pets/folder.local.yaml", "version: 1\nvalues:\n  id: \"42\"\n");
    EXPECT_TRUE(waitFor(
        [&] {
            const auto& f = session->localState().folders;
            return f.contains("pets") && f.at("pets").contains("id") &&
                   f.at("pets").at("id") == "42";
        },
        [] { return QString("not reloaded"); }));
}

TEST_F(SessionEnvironment, RestoredRequestKeepsFolderCurrentValues) {
    addPetsWithValue(*session);
    core::RequestItem item;
    item.name = "pets";
    item.slug = "pets";
    const auto restored = session->restoreRequest({"pets"}, item);
    ASSERT_TRUE(restored.has_value());
    EXPECT_NE(*restored, core::ItemPath{"pets"});
    ASSERT_TRUE(session->localState().folders.contains("pets"));
    EXPECT_EQ(session->localState().folders.at("pets").at("id"), "7");
    EXPECT_FALSE(session->localState().folders.contains(core::folderKey(*restored)));
}

TEST_F(SessionEnvironment, OutsideInPlaceEditOfFolderLocalIsSeen) {
    addPetsWithValue(*session);
    QTest::qWait(2500); // let the reload of our own write settle
    writeText(dir + "/pets/folder.local.yaml", "version: 1\nvalues:\n  id: \"43\"\n");
    EXPECT_TRUE(waitFor(
        [&] {
            const auto& f = session->localState().folders;
            return f.contains("pets") && f.at("pets").contains("id") &&
                   f.at("pets").at("id") == "43";
        },
        [] { return QString("not reloaded"); }));
}
