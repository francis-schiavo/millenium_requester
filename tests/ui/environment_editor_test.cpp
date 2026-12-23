#include "collection_wiring.h"
#include "mr/core/variables.h"
#include "mr/storage/app_data.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/environment_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "variable_table.h"

#include <QAction>
#include <QCheckBox>
#include <QColor>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <atomic>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <test_server.h>

namespace {

namespace core = mr::core;
using mr::ui::CollectionSession;
using mr::ui::EnvironmentEditor;
using mr::ui::GlobalsDialog;
using mr::ui::VariableTable;

const QString kMask = QString::fromUtf8("\u2022\u2022\u2022\u2022\u2022\u2022");

QString readText(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

core::Variable var(std::string name, std::string value, bool secret = false) {
    return core::Variable{.name = std::move(name), .value = std::move(value), .secret = secret};
}

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

class EnvironmentEditorTest : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        QString error;
        session = CollectionSession::create(dir, "Pets", error);
        ASSERT_NE(session, nullptr) << error.toStdString();
    }

    /// Opens an editor with the environment `slug` selected (or the collection variables).
    void openEditor(const QString& slug) {
        editor = std::make_unique<EnvironmentEditor>(session.get());
        editor->show();
        list = editor->findChild<QListWidget*>("environmentList");
        table = editor->findChild<VariableTable*>("variableTable");
        ASSERT_NE(list, nullptr);
        ASSERT_NE(table, nullptr);
        select(slug);
    }

    void select(const QString& slug) {
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString() == slug) {
                list->setCurrentRow(i);
                return;
            }
        }
        FAIL() << "no list entry " << slug.toStdString();
    }

    void setCell(int row, int column, const QString& text) {
        ASSERT_LT(row, table->rowCount());
        table->item(row, column)->setText(text);
    }

    [[nodiscard]] const core::LocalValues* localOf(const std::string& slug) const {
        const auto& all = session->localState().environments;
        const auto it = all.find(slug);
        return it == all.end() ? nullptr : &it->second;
    }

    QTemporaryDir tmp;
    QString dir;
    std::unique_ptr<CollectionSession> session;
    std::unique_ptr<EnvironmentEditor> editor;
    QListWidget* list = nullptr;
    VariableTable* table = nullptr;
};

} // namespace

TEST_F(EnvironmentEditorTest, EditingStoredAndCurrentWritesTheRightFiles) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    openEditor("dev");
    ASSERT_EQ(list->item(0)->text(), "Collection variables");
    ASSERT_EQ(table->rowCount(), 1); // only the trailing blank row
    setCell(0, VariableTable::Name, "base");
    setCell(0, VariableTable::Stored, "http://stored.example");
    setCell(0, VariableTable::Current, "http://current.example");
    EXPECT_EQ(table->rowCount(), 2); // a new trailing row appeared
    ASSERT_TRUE(editor->apply());

    const QString tracked = readText(dir + "/environments/dev.yaml");
    EXPECT_TRUE(tracked.contains("http://stored.example")) << tracked.toStdString();
    EXPECT_FALSE(tracked.contains("http://current.example")) << tracked.toStdString();
    const QString local = readText(dir + "/environments/dev.local.yaml");
    EXPECT_TRUE(local.contains("http://current.example")) << local.toStdString();
    EXPECT_FALSE(local.contains("http://stored.example")) << local.toStdString();
    ASSERT_NE(localOf("dev"), nullptr);
    EXPECT_EQ(localOf("dev")->at("base"), "http://current.example");
}

TEST_F(EnvironmentEditorTest, ApplySetsDeclaresAndClearsInOneGo) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("a", "stored-a")}));
    ASSERT_TRUE(session->setCurrentValue("dev", "a", "old-a"));
    ASSERT_TRUE(session->setCurrentValue("dev", "orphan", "keep"));
    openEditor("dev");
    ASSERT_GE(table->rowCount(), 2);
    int rowA = -1;
    for (int r = 0; r < table->rowCount(); ++r) {
        if (table->item(r, VariableTable::Name)->text() == "a") {
            rowA = r;
        }
    }
    ASSERT_GE(rowA, 0);
    table->resetCurrent(rowA); // clear a's current value
    const int blank = table->rowCount() - 1;
    setCell(blank, VariableTable::Name, "b"); // declare b and give it a current value
    setCell(blank, VariableTable::Stored, "stored-b");
    setCell(blank, VariableTable::Current, "current-b");
    ASSERT_TRUE(editor->apply());

    ASSERT_NE(localOf("dev"), nullptr);
    const core::LocalValues& local = *localOf("dev");
    EXPECT_EQ(local.count("a"), 0U);
    EXPECT_EQ(local.at("b"), "current-b");
    EXPECT_EQ(local.at("orphan"), "keep"); // untouched by the apply
    const auto& vars = session->collection().environments.at(0).variables;
    ASSERT_EQ(vars.size(), 2U);
    EXPECT_EQ(vars[0].name, "a");
    EXPECT_EQ(vars[0].value, "stored-a");
    EXPECT_EQ(vars[1].name, "b");
    EXPECT_EQ(vars[1].value, "stored-b");
    EXPECT_FALSE(readText(dir + "/environments/dev.yaml").contains("current-b"));
}

TEST_F(EnvironmentEditorTest, MarkingSecretMovesValueToLocal) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("token", "s3cr3t-value-42")}));
    ASSERT_TRUE(readText(dir + "/environments/dev.yaml").contains("s3cr3t-value-42"));
    openEditor("dev");
    table->setSecret(0, true);
    EXPECT_EQ(table->item(0, VariableTable::Stored)->text(), "");
    ASSERT_TRUE(editor->apply());

    EXPECT_FALSE(readText(dir + "/environments/dev.yaml").contains("s3cr3t-value-42"));
    EXPECT_TRUE(readText(dir + "/environments/dev.local.yaml").contains("s3cr3t-value-42"));
    const auto& env = session->collection().environments.at(0);
    ASSERT_EQ(env.variables.size(), 1U);
    EXPECT_TRUE(env.variables[0].secret);
    EXPECT_TRUE(env.variables[0].value.empty());
    ASSERT_NE(localOf("dev"), nullptr);
    EXPECT_EQ(localOf("dev")->at("token"), "s3cr3t-value-42");

    // Unmarking leaves the stored value empty.
    table->setSecret(0, false);
    EXPECT_EQ(table->item(0, VariableTable::Stored)->text(), "");
    ASSERT_TRUE(editor->apply());
    EXPECT_FALSE(session->collection().environments.at(0).variables[0].secret);
    EXPECT_FALSE(readText(dir + "/environments/dev.yaml").contains("s3cr3t-value-42"));
}

TEST_F(EnvironmentEditorTest, MaskedRowsCannotBeDraggedAndEditWithTheRealValue) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("token", "", true)}));
    ASSERT_TRUE(session->setCurrentValue("dev", "token", "abc123"));
    openEditor("dev");
    ASSERT_EQ(table->shownCurrent(0), kMask);
    // Display shows the mask; the edit role (what the editor starts from) carries the value.
    const QTableWidgetItem* cell = table->item(0, VariableTable::Current);
    EXPECT_EQ(cell->data(Qt::DisplayRole).toString(), kMask);
    EXPECT_EQ(cell->data(Qt::EditRole).toString(), "abc123");
    // Nothing can be dragged out of the table, so the value never becomes mime data.
    EXPECT_FALSE(table->dragEnabled());
    EXPECT_EQ(table->dragDropMode(), QAbstractItemView::NoDragDrop);
}

TEST_F(EnvironmentEditorTest, SecretValuesAreMaskedUntilShown) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("token", "", true)}));
    ASSERT_TRUE(session->setCurrentValue("dev", "token", "abc123"));
    openEditor("dev");
    EXPECT_EQ(table->shownCurrent(0), kMask);
    EXPECT_FALSE(table->item(0, VariableTable::Stored)->flags().testFlag(Qt::ItemIsEditable));
    EXPECT_FALSE(table->item(0, VariableTable::Stored)->flags().testFlag(Qt::ItemIsEnabled));
    EXPECT_EQ(table->item(0, VariableTable::Stored)->text(), "");
    // The masked cell never leaks the value through the display role.
    EXPECT_EQ(table->item(0, VariableTable::Current)->data(Qt::DisplayRole).toString(), kMask);

    FIND(show, QCheckBox, *editor, "showSecrets");
    show->setChecked(true);
    EXPECT_EQ(table->shownCurrent(0), "abc123");
    show->setChecked(false);
    EXPECT_EQ(table->shownCurrent(0), kMask);

    table->toggleReveal(0); // per-row reveal
    EXPECT_EQ(table->shownCurrent(0), "abc123");
    table->toggleReveal(0);
    EXPECT_EQ(table->shownCurrent(0), kMask);
}

TEST_F(EnvironmentEditorTest, EmptyCurrentVersusUnset) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("a", "x"), var("b", "y")}));
    openEditor("dev");
    table->setCurrentEmpty(0); // a: set to ""
    // b stays unset
    ASSERT_TRUE(editor->apply());
    ASSERT_NE(localOf("dev"), nullptr);
    ASSERT_EQ(localOf("dev")->count("a"), 1U);
    EXPECT_EQ(localOf("dev")->at("a"), "");
    EXPECT_EQ(localOf("dev")->count("b"), 0U);

    // Round trip: a reopened editor still shows "set to empty" for a, "unset" for b.
    openEditor("dev");
    EXPECT_EQ(table->currentValues().count("a"), 1U);
    EXPECT_EQ(table->currentValues().count("b"), 0U);

    table->resetCurrent(0);
    ASSERT_TRUE(editor->apply());
    EXPECT_TRUE(localOf("dev") == nullptr || localOf("dev")->count("a") == 0U);
    openEditor("dev");
    EXPECT_EQ(table->currentValues().count("a"), 0U);

    // Typing text then clearing the cell means "not set".
    setCell(0, VariableTable::Current, "z");
    EXPECT_EQ(table->currentValues().count("a"), 1U);
    setCell(0, VariableTable::Current, "");
    EXPECT_EQ(table->currentValues().count("a"), 0U);
}

TEST_F(EnvironmentEditorTest, NewRenameDuplicateDeleteFromEditor) {
    openEditor("");
    ASSERT_TRUE(editor->addEnvironment("Staging"));
    ASSERT_EQ(session->collection().environments.size(), 1U);
    EXPECT_EQ(session->collection().environments[0].slug, "staging");
    EXPECT_EQ(list->count(), 2);
    EXPECT_EQ(list->currentItem()->data(Qt::UserRole).toString(), "staging"); // the new one

    // An unapplied edit survives a rename of the selected environment.
    setCell(0, VariableTable::Name, "host");
    setCell(0, VariableTable::Stored, "h");
    ASSERT_TRUE(editor->renameSelected("QA"));
    ASSERT_EQ(session->collection().environments.size(), 1U);
    EXPECT_EQ(session->collection().environments[0].slug, "qa");
    EXPECT_TRUE(QFile::exists(dir + "/environments/qa.yaml"));
    EXPECT_FALSE(QFile::exists(dir + "/environments/staging.yaml"));
    EXPECT_EQ(list->currentItem()->text(), "QA");
    ASSERT_TRUE(editor->apply());
    ASSERT_EQ(session->collection().environments[0].variables.size(), 1U);
    EXPECT_EQ(session->collection().environments[0].variables[0].name, "host");

    ASSERT_TRUE(editor->duplicateSelected());
    ASSERT_EQ(session->collection().environments.size(), 2U);
    EXPECT_EQ(list->currentItem()->text(), "QA copy");
    EXPECT_EQ(table->variables().size(), 1U);

    ASSERT_TRUE(editor->deleteSelected());
    EXPECT_EQ(session->collection().environments.size(), 1U);
    EXPECT_EQ(list->count(), 2);
    // The collection entry cannot be renamed, duplicated or deleted.
    select("");
    EXPECT_FALSE(editor->deleteSelected());
    EXPECT_FALSE(editor->renameSelected("x"));
    EXPECT_FALSE(editor->duplicateSelected());
}

TEST_F(EnvironmentEditorTest, CollectionVariablesAreEditable) {
    openEditor("");
    setCell(0, VariableTable::Name, "k");
    setCell(0, VariableTable::Stored, "v");
    setCell(0, VariableTable::Current, "cur");
    ASSERT_TRUE(editor->apply());
    ASSERT_EQ(session->collection().variables.size(), 1U);
    EXPECT_EQ(session->collection().variables[0].value, "v");
    EXPECT_EQ(session->localState().collection.at("k"), "cur");
    EXPECT_TRUE(readText(dir + "/collection.local.yaml").contains("cur"));
}

TEST_F(EnvironmentEditorTest, DuplicateNamesAreRefused) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    openEditor("dev");
    setCell(0, VariableTable::Name, "a");
    setCell(1, VariableTable::Name, "a");
    EXPECT_FALSE(editor->apply());
    EXPECT_TRUE(session->collection().environments[0].variables.empty());
}

TEST(VariableTableTest, BadNameIsAProblem) {
    VariableTable t;
    const QString rule = QString::fromUtf8(core::kVariableNameRule.data());
    t.item(0, VariableTable::Name)->setText("baseUrl");
    EXPECT_EQ(t.problem(), "Variable \"baseUrl\": " + rule);
    EXPECT_EQ(t.item(0, VariableTable::Name)->toolTip(), rule);
    EXPECT_EQ(t.item(0, VariableTable::Name)->foreground().color(), QColor(Qt::red));
    t.item(0, VariableTable::Name)->setText("base_url");
    EXPECT_TRUE(t.problem().isEmpty());
    EXPECT_TRUE(t.item(0, VariableTable::Name)->toolTip().isEmpty());
}

TEST(VariableTableTest, BadLocalOnlyNameIsAProblem) {
    VariableTable t;
    t.load({}, {{"myVar", "v"}});
    ASSERT_TRUE(t.isLocalOnly(0));
    EXPECT_FALSE(t.problem().isEmpty());
    EXPECT_EQ(t.item(0, VariableTable::Name)->toolTip(),
              QString::fromUtf8(core::kVariableNameRule.data()));
}

TEST_F(EnvironmentEditorTest, BadNameIsNotSaved) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    const QString file = dir + "/environments/dev.yaml";
    const QString before = readText(file);
    openEditor("dev");
    setCell(0, VariableTable::Name, "apiKey");
    EXPECT_FALSE(editor->apply());
    EXPECT_TRUE(editor->isVisible());
    EXPECT_TRUE(session->collection().environments[0].variables.empty());
    EXPECT_EQ(readText(file), before);
    const auto* error = editor->findChild<QLabel*>("editorError");
    ASSERT_NE(error, nullptr);
    EXPECT_TRUE(error->text().contains("snake_case")) << error->text().toStdString();
    setCell(0, VariableTable::Name, "api_key");
    EXPECT_TRUE(editor->apply());
}

TEST_F(EnvironmentEditorTest, ExternalChangeToTheSameVariableReplacesTheDraft) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("x", "1")}));
    openEditor("dev");
    setCell(0, VariableTable::Stored, "mine");
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("x", "theirs")}));
    ASSERT_GE(table->variables().size(), 1U);
    EXPECT_EQ(table->variables()[0].value, "theirs");
    // A new environment appears in the list.
    ASSERT_TRUE(session->addEnvironment("Prod").has_value());
    EXPECT_EQ(list->count(), 3);
}

TEST_F(EnvironmentEditorTest, NoopApplyKeepsOrphanLocalValues) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("a", "x")}));
    ASSERT_TRUE(session->setCurrentValue(std::nullopt, "orphan_c", "1"));
    ASSERT_TRUE(session->setCurrentValue("dev", "orphan_e", "2"));
    ASSERT_TRUE(session->setCurrentValue("dev", "a", "cur"));
    openEditor("");
    select("dev"); // visit both lists, change nothing
    select("");
    ASSERT_TRUE(editor->apply());
    EXPECT_EQ(session->localState().collection.count("orphan_c"), 1U);
    ASSERT_NE(localOf("dev"), nullptr);
    EXPECT_EQ(localOf("dev")->count("orphan_e"), 1U);
    EXPECT_EQ(localOf("dev")->at("a"), "cur");
    // The same through OK, with only the collection list visited.
    openEditor("");
    editor->accept();
    EXPECT_EQ(session->localState().collection.count("orphan_c"), 1U);
    EXPECT_EQ(localOf("dev")->count("orphan_e"), 1U);
    // A deliberate row delete clears that variable's value, and only that.
    openEditor("dev");
    table->deleteRow(0);
    ASSERT_TRUE(editor->apply());
    EXPECT_EQ(localOf("dev")->count("a"), 0U);
    EXPECT_EQ(localOf("dev")->count("orphan_e"), 1U);
}

TEST_F(EnvironmentEditorTest, CancelWritesNothing) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->setCurrentValue("dev", "o", "1"));
    const QString trackedBefore = readText(dir + "/environments/dev.yaml");
    const QString localBefore = readText(dir + "/environments/dev.local.yaml");
    openEditor("dev");
    setCell(0, VariableTable::Name, "n");
    setCell(0, VariableTable::Stored, "s");
    editor->reject();
    EXPECT_EQ(readText(dir + "/environments/dev.yaml"), trackedBefore);
    EXPECT_EQ(readText(dir + "/environments/dev.local.yaml"), localBefore);
    EXPECT_TRUE(session->collection().environments[0].variables.empty());
}

TEST_F(EnvironmentEditorTest, SecretMarkWithBrokenLocalFileKeepsValue) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("token", "keep-me-123")}));
    {
        QFile broken(dir + "/environments/dev.local.yaml");
        ASSERT_TRUE(broken.open(QIODevice::WriteOnly | QIODevice::Truncate));
        broken.write("key: [unclosed\n  : : :\n");
    }
    openEditor("dev");
    table->setSecret(0, true);
    EXPECT_FALSE(editor->apply());
    EXPECT_TRUE(readText(dir + "/environments/dev.yaml").contains("keep-me-123"));
    EXPECT_FALSE(editor->findChild<QLabel*>("editorError")->text().isEmpty());
    // The draft still holds the value.
    EXPECT_EQ(table->currentValues().at("token"), "keep-me-123");
}

TEST_F(EnvironmentEditorTest, ExternalChangeToEditedListReportsDiscard) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("x", "1")}));
    openEditor("dev");
    setCell(0, VariableTable::Stored, "mine");
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("x", "theirs")}));
    EXPECT_EQ(table->variables().at(0).value, "theirs");
    const QString text = editor->findChild<QLabel*>("editorError")->text();
    EXPECT_TRUE(text.contains("Dev changed on disk")) << text.toStdString();
    EXPECT_TRUE(text.contains("edits to x were discarded")) << text.toStdString();
}

TEST_F(EnvironmentEditorTest, DeclaredVariablesMergePerVariable) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("a", "1"), var("b", "1")}));
    openEditor("dev");
    setCell(0, VariableTable::Stored, "mine-a"); // edited here
    ASSERT_TRUE(session->updateEnvironmentVariables(
        "dev", {var("a", "1"), var("b", "theirs-b"), var("c", "new")})); // edited elsewhere
    const auto vars = table->variables();
    ASSERT_EQ(vars.size(), 3U);
    EXPECT_EQ(vars[0].value, "mine-a");
    EXPECT_EQ(vars[1].value, "theirs-b");
    EXPECT_EQ(vars[2].name, "c");
    EXPECT_TRUE(editor->findChild<QLabel*>("editorError")->text().isEmpty());
}

TEST_F(EnvironmentEditorTest, ExternalChangeToUneditedListIsSilent) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    openEditor("dev");
    ASSERT_TRUE(session->updateEnvironmentVariables("dev", {var("theirs", "1")}));
    EXPECT_EQ(table->variables().at(0).name, "theirs");
    EXPECT_TRUE(editor->findChild<QLabel*>("editorError")->text().isEmpty());
}

TEST_F(EnvironmentEditorTest, DraftOfUnchangedListSurvivesChangeElsewhere) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    openEditor("dev");
    setCell(0, VariableTable::Name, "mine");
    ASSERT_TRUE(session->updateCollectionVariables({var("c", "1")}));
    ASSERT_EQ(table->variables().size(), 1U);
    EXPECT_EQ(table->variables()[0].name, "mine");
    EXPECT_TRUE(editor->findChild<QLabel*>("editorError")->text().isEmpty());
}

TEST_F(EnvironmentEditorTest, ClosesWhenTheCollectionGoesAway) {
    openEditor("");
    ASSERT_TRUE(editor->isVisible());
    session.reset();
    EXPECT_FALSE(editor->isVisible());
}

TEST(GlobalsDialogTest, GlobalsDialogSaves) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const auto file = pathOf(tmp.path() + "/config/globals.yaml"); // directory does not exist yet
    GlobalsDialog dialog(core::Globals{}, file);
    dialog.show();
    FIND(table, VariableTable, dialog, "variableTable");
    table->item(0, VariableTable::Name)->setText("g");
    table->item(0, VariableTable::Stored)->setText("stored");
    table->item(0, VariableTable::Current)->setText("current");
    core::Globals emitted;
    QObject::connect(&dialog, &GlobalsDialog::saved, &dialog,
                     [&](core::Globals g) { emitted = std::move(g); });
    ASSERT_TRUE(dialog.apply());

    std::string error;
    const core::Globals loaded = mr::storage::loadGlobals(file, error);
    EXPECT_TRUE(error.empty()) << error;
    ASSERT_EQ(loaded.variables.size(), 1U);
    EXPECT_EQ(loaded.variables[0].name, "g");
    EXPECT_EQ(loaded.variables[0].value, "stored");
    EXPECT_EQ(loaded.current.at("g"), "current");
    EXPECT_EQ(emitted, loaded);
}

TEST(GlobalsDialogTest, RefusedGlobalsAreNotOverwritten) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const auto file = pathOf(tmp.path() + "/globals.yaml");
    const std::string text = "version: 1\nvariables:\n  - name: baseUrl\n    value: h\n";
    {
        std::ofstream out(file, std::ios::binary);
        out << text;
    }
    std::string error;
    const core::Globals refused = mr::storage::loadGlobals(file, error);
    ASSERT_FALSE(error.empty());
    GlobalsDialog dialog(refused, file);
    dialog.show();
    FIND(message, QLabel, dialog, "editorError");
    EXPECT_EQ(message->text().toStdString(), error);
    FIND(table, VariableTable, dialog, "variableTable");
    table->item(0, VariableTable::Name)->setText("base_url");
    table->item(0, VariableTable::Stored)->setText("other");
    bool saved = false;
    QObject::connect(&dialog, &GlobalsDialog::saved, &dialog, [&] { saved = true; });
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    ASSERT_NE(buttons, nullptr);
    QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
    EXPECT_FALSE(saved);
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_NE(message->text().toStdString().find("baseUrl"), std::string::npos)
        << message->text().toStdString();
    std::ifstream in(file, std::ios::binary);
    const std::string after((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(after, text);
}

namespace {

/// Records the `e` query value of the last request to /x.
struct Hits {
    std::atomic<int> count{0};
    std::mutex mutex;
    std::string last;
    [[nodiscard]] std::string lastValue() {
        const std::scoped_lock lock(mutex);
        return last;
    }
};

} // namespace

TEST(GlobalsDialogTest, SaveFromMenuReachesTheNextSend) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                           .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/s.ini", QSettings::IniFormat);
    mr::ui::MainWindow window(paths, &settings);
    window.show();

    TestServer server;
    Hits hits;
    server.server().Get("/x", [&](const httplib::Request& req, httplib::Response& res) {
        {
            const std::scoped_lock lock(hits.mutex);
            hits.last = req.get_param_value("e");
        }
        ++hits.count;
        res.set_content("ok", "text/plain");
    });

    auto* manage = window.findChild<QAction*>("manageEnvironmentsAction");
    auto* globals = window.findChild<QAction*>("globalsAction");
    ASSERT_NE(manage, nullptr);
    ASSERT_NE(globals, nullptr);
    EXPECT_FALSE(manage->isEnabled()); // no collection yet
    EXPECT_TRUE(globals->isEnabled());

    auto* tabs = window.findChild<mr::ui::RequestTabs*>("requestTabs");
    ASSERT_NE(tabs, nullptr);
    auto* edit = tabs->currentEditor();
    ASSERT_NE(edit, nullptr);
    edit->findChild<QLineEdit*>("urlEdit")->setText(
        QString::fromStdString(server.url("/x?e={{gvar}}")));

    globals->trigger();
    auto* dialog = window.findChild<GlobalsDialog*>("globalsDialog");
    ASSERT_NE(dialog, nullptr);
    FIND(table, VariableTable, *dialog, "variableTable");
    table->item(0, VariableTable::Name)->setText("gvar");
    table->item(0, VariableTable::Stored)->setText("fromglobals");
    ASSERT_TRUE(dialog->apply());
    EXPECT_TRUE(QFile::exists(tmp.path() + "/config/globals.yaml"));

    auto* send = edit->findChild<QPushButton*>("sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Send" && hits.count.load() == 1; },
                        [&] { return send->text(); }));
    EXPECT_EQ(hits.lastValue(), "fromglobals");
}

TEST(GlobalsDialogTest, ManageEnvironmentsOpensTheEditor) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                           .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/s.ini", QSettings::IniFormat);
    mr::ui::MainWindow window(paths, &settings);
    window.show();
    auto* manage = window.findChild<QAction*>("manageEnvironmentsAction");
    ASSERT_NE(manage, nullptr);
    EXPECT_FALSE(manage->isEnabled());
    CollectionSession* session = window.createCollection(tmp.path() + "/c", "C");
    ASSERT_NE(session, nullptr);
    const auto path = session->addRequest({}, "One");
    ASSERT_TRUE(path.has_value());
    auto* tabs = window.findChild<mr::ui::RequestTabs*>("requestTabs");
    ASSERT_NE(tabs, nullptr);
    tabs->openItem(mr::ui::CollectionWiring::key(tmp.path() + "/c"), *path,
                   *core::findRequest(session->collection(), *path));
    ASSERT_TRUE(waitFor([&] { return manage->isEnabled(); }, [] { return QString("disabled"); }));
    manage->trigger();
    EXPECT_NE(window.findChild<EnvironmentEditor*>("environmentEditor"), nullptr);
}

TEST(GlobalsDialogTest, ManageEnvironmentsWorksWithoutACollectionTab) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                           .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/s.ini", QSettings::IniFormat);
    mr::ui::MainWindow window(paths, &settings);
    window.show();
    auto* manage = window.findChild<QAction*>("manageEnvironmentsAction");
    ASSERT_NE(manage, nullptr);
    EXPECT_FALSE(manage->isEnabled());
    CollectionSession* session = window.createCollection(tmp.path() + "/c", "C");
    ASSERT_NE(session, nullptr);
    // No request of the collection is open: the only open collection is the target.
    ASSERT_TRUE(waitFor([&] { return manage->isEnabled(); }, [] { return QString("disabled"); }));
    manage->trigger();
    auto* editor = window.findChild<EnvironmentEditor*>("environmentEditor");
    ASSERT_NE(editor, nullptr);
    ASSERT_TRUE(editor->addEnvironment("Staging"));
    ASSERT_EQ(session->collection().environments.size(), 1U);
    EXPECT_EQ(session->collection().environments[0].slug, "staging");
}

TEST(GlobalsDialogTest, ManageEnvironmentsFallsBackToTheTreeSelectionWithTwoCollections) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    mr::ui::AppPaths paths{.configDir = pathOf(tmp.path() + "/config"),
                           .dataDir = pathOf(tmp.path() + "/data")};
    QSettings settings(tmp.path() + "/s.ini", QSettings::IniFormat);
    mr::ui::MainWindow window(paths, &settings);
    window.show();
    auto* manage = window.findChild<QAction*>("manageEnvironmentsAction");
    ASSERT_NE(manage, nullptr);
    CollectionSession* first = window.createCollection(tmp.path() + "/a", "A");
    CollectionSession* second = window.createCollection(tmp.path() + "/b", "B");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    auto* tree = window.findChild<mr::ui::CollectionTree*>();
    ASSERT_NE(tree, nullptr);
    // No tab is open: the tree's current collection is the target.
    tree->selectSession(second);
    ASSERT_TRUE(waitFor([&] { return manage->isEnabled(); }, [] { return QString("disabled"); }));
    manage->trigger();
    auto* editor = window.findChild<EnvironmentEditor*>("environmentEditor");
    ASSERT_NE(editor, nullptr);
    ASSERT_TRUE(editor->addEnvironment("Staging"));
    EXPECT_EQ(second->collection().environments.size(), 1U);
    EXPECT_TRUE(first->collection().environments.empty());
}

TEST_F(EnvironmentEditorTest, DeletedOnDiskWithEditedDraftReportsDiscard) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->addEnvironment("Prod").has_value());
    openEditor("dev");
    setCell(0, VariableTable::Name, "host");
    setCell(0, VariableTable::Stored, "edited");
    // Deleted from outside the editor (the session does it as a reload from disk would).
    ASSERT_TRUE(session->removeEnvironment("dev"));
    auto* error = editor->findChild<QLabel*>("editorError");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->text(), "Dev was deleted on disk; your unsaved edits to it were discarded");
}

TEST_F(EnvironmentEditorTest, DeletedOnDiskWithoutEditsIsSilentAndOwnDeleteToo) {
    ASSERT_TRUE(session->addEnvironment("Dev").has_value());
    ASSERT_TRUE(session->addEnvironment("Prod").has_value());
    openEditor("dev");
    ASSERT_TRUE(session->removeEnvironment("dev"));
    auto* error = editor->findChild<QLabel*>("editorError");
    ASSERT_NE(error, nullptr);
    EXPECT_TRUE(error->text().isEmpty());
    select("prod");
    setCell(0, VariableTable::Name, "x");
    ASSERT_TRUE(editor->deleteSelected()); // the editor's own delete drops its edits quietly
    EXPECT_TRUE(error->text().isEmpty()) << error->text().toStdString();
}
