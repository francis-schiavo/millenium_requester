// Variable colouring, tooltips and the `{{` completion popup in the fields beyond the URL and
// the body editor: tables, auth, options and the Properties dialog.
#include "collection_wiring.h"
#include "field_table.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "variable_highlight.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDirIterator>
#include <QFile>
#include <QHelpEvent>
#include <QLineEdit>
#include <QMap>
#include <QPointer>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolTip>
#include <QTreeWidget>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionTree;
using mr::ui::CollectionWiring;
using mr::ui::FieldTable;
using mr::ui::MainWindow;
using mr::ui::PropertiesDialog;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;
using mr::ui::VariableSpan;
using Kind = mr::ui::detail::PlaceholderKind;

constexpr int kParamsTab = 0;
constexpr int kHeadersTab = 1;
constexpr int kBodyTab = 2;
constexpr int kAuthTab = 3;
constexpr int kOptionsTab = 4;

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

core::Variable var(std::string name, std::string value, bool secret = false) {
    return core::Variable{.name = std::move(name), .value = std::move(value), .secret = secret};
}

QTreeWidget* popupOf(const QWidget* field) {
    return field != nullptr ? field->findChild<QTreeWidget*>("variableCompletions") : nullptr;
}

bool shown(const QTreeWidget* popup) { return popup != nullptr && popup->isVisible(); }

QString rowsOf(const QTreeWidget* popup) {
    if (popup == nullptr) {
        return "no popup";
    }
    QStringList rows;
    for (int i = 0; i < popup->topLevelItemCount(); ++i) {
        rows << popup->topLevelItem(i)->text(0) + "|" + popup->topLevelItem(i)->text(2);
    }
    return QString("visible=%1 rows=%2").arg(popup->isVisible()).arg(rows.join(","));
}

/// The value column of the popup row named `name`, or "missing".
QString previewOf(const QTreeWidget* popup, const QString& name) {
    for (int i = 0; i < popup->topLevelItemCount(); ++i) {
        if (popup->topLevelItem(i)->text(0) == name) {
            return popup->topLevelItem(i)->text(2);
        }
    }
    return "missing";
}

/// Sends a tooltip request at point `pos` of `target` and returns the tooltip shown (empty when
/// none).
QString hoverTip(QWidget* target, const QPoint& pos) {
    const QPoint global = target->mapToGlobal(pos);
    QToolTip::showText(global, "stale");
    QHelpEvent event(QEvent::ToolTip, pos, global);
    QCoreApplication::sendEvent(target, &event);
    const QString text = QToolTip::isVisible() ? QToolTip::text() : QString();
    return text == "stale" ? QString() : text;
}

/// Types `{{` into `field` (focused first) and waits for its popup.
::testing::AssertionResult opensPopup(QLineEdit* field) {
    if (field == nullptr) {
        return ::testing::AssertionFailure() << "no field";
    }
    field->setFocus();
    field->end(false);
    QTest::keyClicks(field, "{{");
    QTreeWidget* popup = popupOf(field);
    return waitFor([&] { return shown(popup); },
                   [&] { return field->objectName() + ": " + rowsOf(popup); });
}

/// Every file below `dir` (except request files) with its bytes.
QMap<QString, QByteArray> filesBelow(const QString& dir) {
    QMap<QString, QByteArray> files;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = it.next();
        if (file.endsWith(".request.yaml")) {
            continue; // typing into the request editor is an edit and saves the request
        }
        QFile f(file);
        if (f.open(QIODevice::ReadOnly)) {
            files.insert(file, f.readAll());
        }
    }
    return files;
}

class VariableFields : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        window->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window.get()));
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
        session = window->createCollection(tmp.path() + "/pets", "pets");
        ASSERT_NE(session, nullptr);
        const auto slug = session->addEnvironment("Local");
        ASSERT_TRUE(slug.has_value());
        ASSERT_TRUE(session->updateEnvironmentVariables(
            *slug, {var("base_url", "http://127.0.0.1:1"), var("bearer", "", true)}));
        ASSERT_TRUE(session->setCurrentValue(*slug, "bearer", std::string("s3cr3t")));
        ASSERT_TRUE(session->updateCollectionVariables({var("base_path", "/v1")}));
        ASSERT_TRUE(session->setActiveEnvironment(*slug));
        const auto path = session->addRequest({}, "One");
        ASSERT_TRUE(path.has_value());
        ASSERT_TRUE(session->flush());
        const core::RequestItem* item = core::findRequest(session->collection(), *path);
        editor = tabs->openItem(CollectionWiring::key(tmp.path() + "/pets"), *path, *item);
        ASSERT_NE(editor, nullptr);
        partTabs = editor->findChild<QTabWidget*>("requestPartTabs");
        ASSERT_NE(partTabs, nullptr);
        collectionBefore = filesBelow(tmp.path() + "/pets");
        configBefore = filesBelow(tmp.path() + "/config");
    }

    /// Opens the editor of cell (`row`, `column`) of `table` and returns it (focused).
    static QLineEdit* editCell(FieldTable* table, int row, int column) {
        table->setFocus();
        table->setCurrentCell(row, column);
        table->editItem(table->item(row, column));
        QLineEdit* edit = nullptr;
        waitFor(
            [&] {
                edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
                return edit != nullptr && edit->parentWidget() == table->viewport();
            },
            [] { return QString("no cell editor"); });
        return edit;
    }

    /// The cell editor of `table` opens the popup on `{{`.
    ::testing::AssertionResult cellCompletes(FieldTable* table, int row, int column) {
        QLineEdit* edit = editCell(table, row, column);
        if (edit == nullptr || edit->parentWidget() != table->viewport()) {
            return ::testing::AssertionFailure() << "no cell editor";
        }
        auto result = opensPopup(edit);
        QTest::keyClick(edit, Qt::Key_Escape); // closes the popup
        QTest::keyClick(edit, Qt::Key_Escape); // cancels the cell
        return result;
    }

    /// The cell editor of `table` does not open the popup on `{{`.
    ::testing::AssertionResult cellDoesNotComplete(FieldTable* table, int row, int column) {
        QLineEdit* edit = editCell(table, row, column);
        if (edit == nullptr || edit->parentWidget() != table->viewport()) {
            return ::testing::AssertionFailure() << "no cell editor";
        }
        QTest::keyClicks(edit, "{{");
        QTest::qWait(50);
        const bool open = popupOf(edit) != nullptr;
        QTest::keyClick(edit, Qt::Key_Escape);
        return open ? ::testing::AssertionFailure() << "a popup was attached"
                    : ::testing::AssertionSuccess();
    }

    void showPart(int index) {
        partTabs->setCurrentIndex(index);
        QApplication::processEvents();
    }

    [[nodiscard]] QLineEdit* field(const char* name) const {
        return editor->findChild<QLineEdit*>(name);
    }

    /// Selects `kind` in the auth combo of `root`.
    static void chooseAuth(const QWidget* root, const QString& kind) {
        auto* combo = root->findChild<QComboBox*>("authKind");
        ASSERT_NE(combo, nullptr);
        combo->setCurrentIndex(combo->findText(kind));
    }

    /// Makes the client certificate and the manual proxy fields of `root` editable.
    static void enableOptionFields(const QWidget* root) {
        auto* certDefault = root->findChild<QCheckBox*>("optClientCertDefault");
        auto* proxyDefault = root->findChild<QCheckBox*>("optProxyDefault");
        auto* proxyMode = root->findChild<QComboBox*>("optProxyMode");
        ASSERT_NE(certDefault, nullptr);
        ASSERT_NE(proxyDefault, nullptr);
        ASSERT_NE(proxyMode, nullptr);
        certDefault->setChecked(false);
        proxyDefault->setChecked(false);
        proxyMode->setCurrentIndex(proxyMode->findText("Manual"));
    }

    /// Opens the collection's Properties dialog from the tree and runs `drive` on it while it is
    /// modal (shown and active); `drive` must close it.
    void driveProperties(const std::function<void(PropertiesDialog*)>& drive) {
        auto* tree = window->findChild<CollectionTree*>("collectionTree");
        ASSERT_NE(tree, nullptr);
        tree->selectSession(session);
        QAction* properties = nullptr;
        for (QAction* action : tree->findChildren<QAction*>()) {
            if (action->text() == "&Properties...") {
                properties = action;
            }
        }
        ASSERT_NE(properties, nullptr);
        bool sawDialog = false;
        QTimer driver;
        driver.setSingleShot(true);
        QObject::connect(&driver, &QTimer::timeout, [&] {
            auto* dialog = qobject_cast<PropertiesDialog*>(QApplication::activeModalWidget());
            if (dialog == nullptr) {
                driver.start(20);
                return;
            }
            sawDialog = true;
            if (QTest::qWaitForWindowActive(dialog)) {
                drive(dialog);
            }
            if (dialog->isVisible()) {
                dialog->reject();
            }
        });
        driver.start(20);
        properties->trigger(); // modal until the driver closes it
        EXPECT_TRUE(sawDialog);
    }

    void expectNothingWritten() {
        ASSERT_TRUE(session->flush());
        EXPECT_EQ(filesBelow(tmp.path() + "/pets"), collectionBefore);
        EXPECT_EQ(filesBelow(tmp.path() + "/config"), configBefore);
    }

    QTemporaryDir tmp;
    AppPaths paths;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CollectionSession* session = nullptr;
    RequestEditor* editor = nullptr;
    QTabWidget* partTabs = nullptr;
    QMap<QString, QByteArray> collectionBefore;
    QMap<QString, QByteArray> configBefore;
};

} // namespace

TEST_F(VariableFields, HeadersCellsColourAndComplete) {
    showPart(kHeadersTab);
    FIND(headers, FieldTable, *editor, "headersTable");
    headers->setCellText(0, 0, "X-Base");
    headers->setCellText(0, 1, "{{base_url}}/{{nope}}");
    EXPECT_EQ(headers->cellSpans(0, 1),
              (std::vector<VariableSpan>{{0, 12, true, Kind::Environment},
                                         {13, 8, false, Kind::Unresolved}}));
    EXPECT_TRUE(headers->cellSpans(0, 0).empty());

    // The tooltip of a placeholder in a shown cell.
    const QRect cell = headers->visualItemRect(headers->item(0, 1));
    EXPECT_TRUE(hoverTip(headers->viewport(), QPoint(cell.left() + 10, cell.center().y()))
                    .contains("base_url = http://127.0.0.1:1 (Environment: Local)"));

    // Typing `{{` in a cell editor opens the popup; Enter accepts there, then commits the cell.
    QLineEdit* edit = editCell(headers, 1, 1);
    ASSERT_NE(edit, nullptr);
    QTest::keyClicks(edit, "{{base_u");
    QTreeWidget* popup = popupOf(edit);
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    EXPECT_TRUE(edit->hasFocus());
    QTest::keyClick(edit, Qt::Key_Return);
    EXPECT_EQ(edit->text(), "{{base_url}}");
    EXPECT_FALSE(shown(popup));
    QTest::keyClick(edit, Qt::Key_Return); // commits the cell
    ASSERT_TRUE(waitFor([&] { return headers->item(1, 1)->text() == "{{base_url}}"; },
                        [&] { return headers->item(1, 1)->text(); }));
    EXPECT_EQ(headers->cellSpans(1, 1),
              (std::vector<VariableSpan>{{0, 12, true, Kind::Environment}}));

    // Esc closes the popup first, then cancels the cell.
    edit = editCell(headers, 2, 1);
    ASSERT_NE(edit, nullptr);
    QTest::keyClicks(edit, "x{{");
    popup = popupOf(edit);
    ASSERT_TRUE(waitFor([&] { return shown(popup); }, [&] { return rowsOf(popup); }));
    QTest::keyClick(edit, Qt::Key_Escape);
    EXPECT_FALSE(shown(popup));
    const QPointer<QLineEdit> cellEditor(edit);
    QTest::qWait(20);
    EXPECT_TRUE(cellEditor != nullptr && cellEditor->isVisible()); // still editing
    QTest::keyClick(edit, Qt::Key_Escape);
    ASSERT_TRUE(waitFor([&] { return cellEditor == nullptr || !cellEditor->isVisible(); },
                        [] { return QString("still editing"); }));
    EXPECT_TRUE(headers->item(2, 1) == nullptr || headers->item(2, 1)->text().isEmpty());
}

TEST_F(VariableFields, CellEditorClickAcceptsAndKeepsEditing) {
    showPart(kHeadersTab);
    FIND(headers, FieldTable, *editor, "headersTable");
    QLineEdit* edit = editCell(headers, 0, 1);
    ASSERT_NE(edit, nullptr);
    const QModelIndex index = headers->model()->index(0, 1);
    QTest::keyClicks(edit, "{{");
    QTreeWidget* popup = popupOf(edit);
    // Three variables, then the three functions.
    ASSERT_TRUE(waitFor([&] { return shown(popup) && popup->topLevelItemCount() == 6; },
                        [&] { return rowsOf(popup); }));
    ASSERT_EQ(popup->topLevelItem(1)->text(0), "base_url");
    // The Name cell: a long Value can make the row wider than the popup.
    const QRect rect = popup->visualRect(popup->model()->index(1, 0));
    QTest::mouseClick(popup->viewport(), Qt::LeftButton, {}, rect.center());
    QApplication::processEvents();
    EXPECT_EQ(edit->text(), "{{base_url}}");
    EXPECT_FALSE(shown(popup));
    // The click neither commits nor closes the cell editor, and it keeps the keyboard.
    EXPECT_EQ(headers->indexWidget(index), edit);
    EXPECT_EQ(QApplication::focusWidget(), edit);
    EXPECT_TRUE(headers->item(0, 1) == nullptr || headers->item(0, 1)->text().isEmpty());
    QTest::keyClick(edit, Qt::Key_Return); // commits the cell
    ASSERT_TRUE(waitFor(
        [&] {
            return headers->item(0, 1) != nullptr && headers->item(0, 1)->text() == "{{base_url}}";
        },
        [&] {
            return headers->item(0, 1) != nullptr ? headers->item(0, 1)->text() : QString("none");
        }));
}

TEST_F(VariableFields, ParamsFormMultipartGetSupport) {
    showPart(kParamsTab);
    FIND(params, FieldTable, *editor, "paramsTable");
    EXPECT_TRUE(cellCompletes(params, 0, 1));

    showPart(kBodyTab);
    FIND(formKind, QAbstractButton, *editor, "bodyKindForm");
    formKind->click();
    FIND(form, FieldTable, *editor, "formTable");
    EXPECT_TRUE(cellCompletes(form, 0, 1));

    FIND(multipartKind, QAbstractButton, *editor, "bodyKindMultipart");
    multipartKind->click();
    FIND(multipart, FieldTable, *editor, "multipartTable");
    EXPECT_TRUE(cellCompletes(multipart, 0, 0));
    EXPECT_TRUE(cellDoesNotComplete(multipart, 0, 2)); // the content type
    multipart->setCellText(0, 2, "{{base_url}}");
    EXPECT_TRUE(multipart->cellSpans(0, 2).empty());

    FIND(fileKind, QAbstractButton, *editor, "bodyKindFile");
    fileKind->click();
    EXPECT_TRUE(opensPopup(field("bodyFilePath")));
}

TEST_F(VariableFields, AuthAndOptionsFieldsComplete) {
    showPart(kAuthTab);
    chooseAuth(editor, "Basic");
    EXPECT_TRUE(opensPopup(field("authUsername")));
    EXPECT_TRUE(opensPopup(field("authPassword")));
    chooseAuth(editor, "Bearer token");
    EXPECT_TRUE(opensPopup(field("authToken")));
    chooseAuth(editor, "API key");
    EXPECT_TRUE(opensPopup(field("authKeyName")));
    EXPECT_TRUE(opensPopup(field("authKeyValue")));

    showPart(kOptionsTab);
    enableOptionFields(editor);
    EXPECT_TRUE(opensPopup(field("optProxyUrl")));
    EXPECT_TRUE(opensPopup(field("optClientCert")));
    EXPECT_TRUE(opensPopup(field("optClientKey")));
    EXPECT_TRUE(opensPopup(field("optClientKeyPassphrase")));
}

TEST_F(VariableFields, MaskedFieldMasksEveryValue) {
    showPart(kAuthTab);
    chooseAuth(editor, "Basic");
    QLineEdit* password = field("authPassword");
    ASSERT_NE(password, nullptr);
    ASSERT_NE(password->echoMode(), QLineEdit::Normal);
    ASSERT_TRUE(opensPopup(password));
    EXPECT_EQ(previewOf(popupOf(password), "base_url"), "••••••");
    EXPECT_EQ(previewOf(popupOf(password), "base_path"), "••••••");
    QTest::keyClick(password, Qt::Key_Escape);
    password->setText("{{base_url}}");
    const QPoint inside(password->contentsRect().left() + 8, password->height() / 2);
    QString tip = hoverTip(password, inside);
    EXPECT_TRUE(tip.contains("base_url = ••••••")) << tip.toStdString();
    EXPECT_FALSE(tip.contains("127.0.0.1")) << tip.toStdString();
    // The username (not masked) shows the value.
    QLineEdit* username = field("authUsername");
    ASSERT_TRUE(opensPopup(username));
    EXPECT_EQ(previewOf(popupOf(username), "base_url"), "http://127.0.0.1:1");
    QTest::keyClick(username, Qt::Key_Escape);

    // Show lifts the masking for the field.
    FIND(showSecrets, QCheckBox, *editor, "authShowSecrets");
    showSecrets->setChecked(true);
    password->setText(QString());
    ASSERT_TRUE(opensPopup(password));
    EXPECT_EQ(previewOf(popupOf(password), "base_url"), "http://127.0.0.1:1");
    EXPECT_EQ(previewOf(popupOf(password), "bearer"), "••••••"); // a secret stays masked
    QTest::keyClick(password, Qt::Key_Escape);
    password->setText("{{base_url}}");
    tip = hoverTip(password, inside);
    EXPECT_TRUE(tip.contains("base_url = http://127.0.0.1:1")) << tip.toStdString();

    // The key passphrase always masks.
    showPart(kOptionsTab);
    enableOptionFields(editor);
    QLineEdit* passphrase = field("optClientKeyPassphrase");
    ASSERT_TRUE(opensPopup(passphrase));
    EXPECT_EQ(previewOf(popupOf(passphrase), "base_url"), "••••••");
    QTest::keyClick(passphrase, Qt::Key_Escape);
}

TEST_F(VariableFields, PropertiesDialogComplete) {
    QString rows;
    QString maskedRows;
    QString afterClose = "not reached";
    driveProperties([&](PropertiesDialog* dialog) {
        chooseAuth(dialog, "Bearer token");
        auto* token = dialog->findChild<QLineEdit*>("authToken");
        if (opensPopup(token)) {
            rows = rowsOf(popupOf(token));
            maskedRows = previewOf(popupOf(token), "base_url");
        }
        QTest::keyClick(token, Qt::Key_Escape);
        // Closing the collection with the dialog open closes the dialog; its fields no longer
        // look anything up.
        window->closeCollection(session);
        session = nullptr;
        token->setText("{{base_url}}");
        QTest::keyClick(token, Qt::Key_Space, Qt::ControlModifier);
        afterClose = dialog->isVisible() ? "still visible" : "closed";
    });
    EXPECT_TRUE(rows.contains("base_url|")) << rows.toStdString();
    EXPECT_TRUE(rows.contains("base_path|")) << rows.toStdString();
    EXPECT_TRUE(rows.contains("bearer|••••••")) << rows.toStdString();
    EXPECT_EQ(maskedRows, "••••••"); // the token field is hidden
    EXPECT_EQ(afterClose, "closed");
}

TEST_F(VariableFields, CompletionWritesNothing) {
    showPart(kHeadersTab);
    FIND(headers, FieldTable, *editor, "headersTable");
    QLineEdit* edit = editCell(headers, 0, 1);
    ASSERT_NE(edit, nullptr);
    QTest::keyClicks(edit, "{{base_p");
    ASSERT_TRUE(
        waitFor([&] { return shown(popupOf(edit)); }, [&] { return rowsOf(popupOf(edit)); }));
    QTest::keyClick(edit, Qt::Key_Return);
    QTest::keyClick(edit, Qt::Key_Return);

    showPart(kAuthTab);
    chooseAuth(editor, "Bearer token");
    QLineEdit* token = field("authToken");
    ASSERT_TRUE(opensPopup(token));
    QTest::keyClick(token, Qt::Key_Return);
    EXPECT_EQ(token->text(), "{{base_path}}");

    showPart(kOptionsTab);
    enableOptionFields(editor);
    QLineEdit* passphrase = field("optClientKeyPassphrase");
    ASSERT_TRUE(opensPopup(passphrase));
    QTest::keyClick(passphrase, Qt::Key_Escape);

    bool accepted = false;
    driveProperties([&](PropertiesDialog* dialog) {
        chooseAuth(dialog, "Bearer token");
        auto* dialogToken = dialog->findChild<QLineEdit*>("authToken");
        if (opensPopup(dialogToken)) {
            QTest::keyClick(dialogToken, Qt::Key_Return);
            accepted = dialogToken->text() == "{{base_path}}";
        }
    });
    EXPECT_TRUE(accepted);
    expectNothingWritten();
}
