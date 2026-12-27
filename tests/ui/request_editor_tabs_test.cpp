#include "body_tab.h"
#include "field_table.h"
#include "mr/storage/format.h"
#include "mr/ui/request_editor.h"

#include <QComboBox>
#include <QDir>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCursor>
#include <gtest/gtest.h>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::BodyTab;
using mr::ui::FieldTable;
using mr::ui::RequestEditor;

core::RequestItem makeItem(const std::string& url) {
    core::RequestItem item;
    item.slug = "r";
    item.name = "r";
    item.request.method = "GET";
    item.request.url = url;
    return item;
}

QString urlOf(RequestEditor& editor) { return editor.findChild<QLineEdit*>("urlEdit")->text(); }

/// Types `text` into the (empty) cell as a user commit would.
void setCell(FieldTable* table, int row, int column, const QString& text) {
    table->item(row, column)->setText(text);
}

} // namespace

TEST(RequestEditorTabs, TabOrderStartsWithParamsHeadersBody) {
    RequestEditor editor;
    FIND(tabs, QTabWidget, editor, "requestPartTabs");
    ASSERT_GE(tabs->count(), 3);
    EXPECT_EQ(tabs->tabText(0), "Params");
    EXPECT_EQ(tabs->tabText(1), "Headers (0)");
    EXPECT_EQ(tabs->tabText(2), "Body");
}

TEST(RequestEditorTabs, ParamsTableFollowsUrl) {
    RequestEditor editor;
    editor.setItem(makeItem("http://h/p?a=1&b=x%20y"));
    FIND(table, FieldTable, editor, "paramsTable");
    ASSERT_EQ(table->rowCount(), 3); // two params + the empty trailing row
    EXPECT_EQ(table->item(0, 0)->text(), "a");
    EXPECT_EQ(table->item(0, 1)->text(), "1");
    EXPECT_EQ(table->item(1, 1)->text(), "x y");
    EXPECT_TRUE(table->item(2, 0)->text().isEmpty());

    FIND(url, QLineEdit, editor, "urlEdit");
    url->setText("http://h/p?c=3"); // setText is not a user edit: table follows textEdited only
    QTest::keyClick(url, Qt::Key_End);
    QTest::keyClicks(url, "&d=4");
    ASSERT_EQ(table->rowCount(), 3);
    EXPECT_EQ(table->item(0, 0)->text(), "c");
    EXPECT_EQ(table->item(1, 0)->text(), "d");
}

TEST(RequestEditorTabs, EditingParamRewritesUrl) {
    RequestEditor editor;
    editor.setItem(makeItem("http://h/p?a=1#frag"));
    FIND(table, FieldTable, editor, "paramsTable");
    QSignalSpy edited(&editor, &RequestEditor::edited);
    setCell(table, 0, 1, "two words&more");
    EXPECT_EQ(urlOf(editor), "http://h/p?a=two%20words%26more#frag");
    EXPECT_EQ(edited.count(), 1);
    EXPECT_EQ(editor.item().request.url, "http://h/p?a=two%20words%26more#frag");
    // The table keeps what the user typed (no refresh from the rewritten URL).
    EXPECT_EQ(table->item(0, 1)->text(), "two words&more");
}

TEST(RequestEditorTabs, DisabledParamLeavesUrlAndStaysInTable) {
    RequestEditor editor;
    editor.setItem(makeItem("http://h/p?a=1&b=2"));
    FIND(table, FieldTable, editor, "paramsTable");
    table->item(0, 0)->setCheckState(Qt::Unchecked);
    EXPECT_EQ(urlOf(editor), "http://h/p?b=2");
    EXPECT_EQ(table->item(0, 0)->text(), "a");
    // Editing the URL keeps the disabled row (after the URL's own params).
    FIND(url, QLineEdit, editor, "urlEdit");
    QTest::keyClicks(url, "3");
    EXPECT_EQ(table->item(0, 0)->text(), "b");
    EXPECT_EQ(table->item(1, 0)->text(), "a");
    EXPECT_EQ(table->item(1, 0)->checkState(), Qt::Unchecked);
}

TEST(RequestEditorTabs, TypingInTrailingRowAddsParam) {
    RequestEditor editor;
    editor.setItem(makeItem("http://h/p"));
    FIND(table, FieldTable, editor, "paramsTable");
    ASSERT_EQ(table->rowCount(), 1);
    setCell(table, 0, 0, "k");
    EXPECT_EQ(urlOf(editor), "http://h/p?k=");
    ASSERT_EQ(table->rowCount(), 2);
    EXPECT_TRUE(table->item(1, 0)->text().isEmpty());
    setCell(table, 1, 0, "z");
    setCell(table, 1, 1, "{{v}}");
    EXPECT_EQ(urlOf(editor), "http://h/p?k=&z={{v}}");
    EXPECT_EQ(table->rowCount(), 3);
}

TEST(RequestEditorTabs, UrlCursorStaysPutWhileParamsRefresh) {
    RequestEditor editor;
    editor.setItem(makeItem("http://h/p?a=1&b=2"));
    FIND(url, QLineEdit, editor, "urlEdit");
    FIND(table, FieldTable, editor, "paramsTable");
    url->setCursorPosition(12); // inside "a=1"
    QTest::keyClicks(url, "9");
    EXPECT_EQ(url->text(), "http://h/p?a9=1&b=2");
    EXPECT_EQ(url->cursorPosition(), 13);
    EXPECT_EQ(table->item(0, 0)->text(), "a9");
    // Editing the table keeps the cursor where it was when the URL changes length.
    url->setCursorPosition(3);
    setCell(table, 0, 0, "alpha");
    EXPECT_EQ(url->text(), "http://h/p?alpha=1&b=2");
    EXPECT_EQ(url->cursorPosition(), 3);
}

TEST(RequestEditorTabs, HeadersTabShowsEnabledCount) {
    RequestEditor editor;
    core::RequestItem item = makeItem("http://h");
    item.request.headers = {{"A", "1", true}, {"B", "2", true}, {"C", "3", false}};
    editor.setItem(item);
    FIND(tabs, QTabWidget, editor, "requestPartTabs");
    EXPECT_EQ(tabs->tabText(1), "Headers (2)");
    FIND(table, FieldTable, editor, "headersTable");
    setCell(table, 3, 0, "D");
    EXPECT_EQ(tabs->tabText(1), "Headers (3)");
    table->item(0, 0)->setCheckState(Qt::Unchecked);
    EXPECT_EQ(tabs->tabText(1), "Headers (2)");
}

TEST(RequestEditorTabs, HeadersTableGrowsPastSixRows) {
    RequestEditor editor;
    editor.setItem(makeItem("http://h"));
    FIND(table, FieldTable, editor, "headersTable");
    for (int i = 0; i < 8; ++i) {
        setCell(table, i, 0, QString("H%1").arg(i));
        setCell(table, i, 1, QString::number(i));
    }
    const core::RequestItem item = editor.item();
    ASSERT_EQ(item.request.headers.size(), 8U);
    EXPECT_EQ(item.request.headers[7].name, "H7");
    EXPECT_EQ(item.request.headers[7].value, "7");
}

TEST(RequestEditorTabs, BodyKindsRoundTripThroughEditor) {
    std::vector<core::Body> bodies;
    core::Body json;
    json.kind = core::BodyKind::Json;
    json.text = "{\"a\":1}";
    bodies.push_back(json);
    json.contentType = "application/vnd.api+json";
    bodies.push_back(json);
    core::Body raw;
    raw.kind = core::BodyKind::Raw;
    raw.text = "<x/>";
    raw.contentType = "application/xml";
    bodies.push_back(raw);
    raw.text = "plain";
    raw.contentType.clear();
    bodies.push_back(raw);
    core::Body form;
    form.kind = core::BodyKind::Form;
    form.fields.resize(2);
    form.fields[0].name = "a";
    form.fields[0].value = "1 2";
    form.fields[1].name = "b";
    form.fields[1].value = "x";
    form.fields[1].enabled = false;
    bodies.push_back(form);
    core::Body multipart;
    multipart.kind = core::BodyKind::Multipart;
    multipart.fields.resize(3);
    multipart.fields[0].name = "t";
    multipart.fields[0].value = "v";
    multipart.fields[0].contentType = "text/plain";
    multipart.fields[1].name = "f";
    multipart.fields[1].value = "dir/a.bin";
    multipart.fields[1].isFile = true;
    multipart.fields[2].name = "off";
    multipart.fields[2].value = "q";
    multipart.fields[2].enabled = false;
    bodies.push_back(multipart);
    core::Body file;
    file.kind = core::BodyKind::File;
    file.contentType = "application/pdf";
    file.filePath = "docs/a.pdf";
    bodies.push_back(file);
    file.contentType.clear();
    file.filePath = "/abs/x";
    bodies.push_back(file);
    bodies.emplace_back();
    RequestEditor editor;
    for (const core::Body& body : bodies) {
        core::RequestItem item = makeItem("http://h");
        item.request.body = body;
        editor.setItem(item);
        EXPECT_EQ(editor.item().request.body, body) << "kind " << static_cast<int>(body.kind);
        EXPECT_EQ(editor.item().request, item.request);
    }
}

TEST(RequestEditorTabs, BodyKindRadioButtonsExist) {
    RequestEditor editor;
    for (const char* name : {"bodyKindNone", "bodyKindJson", "bodyKindForm", "bodyKindMultipart",
                             "bodyKindRaw", "bodyKindFile"}) {
        FIND(button, QRadioButton, editor, name);
    }
    FIND(rawType, QComboBox, editor, "rawContentType");
    EXPECT_TRUE(rawType->isEditable());
    EXPECT_EQ(rawType->findText("text/csv"), 4);
}

TEST(RequestEditorTabs, ChangingBodyKindAndFormRowsEmitEdited) {
    RequestEditor editor;
    editor.setItem(makeItem("http://h"));
    QSignalSpy edited(&editor, &RequestEditor::edited);
    FIND(form, QRadioButton, editor, "bodyKindForm");
    form->setChecked(true);
    EXPECT_EQ(edited.count(), 1);
    FIND(table, FieldTable, editor, "formTable");
    setCell(table, 0, 0, "k");
    EXPECT_EQ(edited.count(), 2);
    FIND(raw, QRadioButton, editor, "bodyKindRaw");
    raw->setChecked(true);
    FIND(type, QComboBox, editor, "rawContentType");
    type->setEditText("text/x-custom");
    const core::Request request = editor.item().request;
    EXPECT_EQ(request.body.kind, core::BodyKind::Raw);
    EXPECT_EQ(request.body.contentType, "text/x-custom");
    EXPECT_GE(edited.count(), 4);
}

TEST(RequestEditorTabs, MultipartRowCanBecomeFile) {
    RequestEditor editor;
    core::RequestItem item = makeItem("http://h");
    item.request.body.kind = core::BodyKind::Multipart;
    editor.setItem(item);
    FIND(table, FieldTable, editor, "multipartTable");
    setCell(table, 0, 0, "upload");
    setCell(table, 0, 1, "notes.txt");
    QPushButton* toggle = table->fileButton(0);
    ASSERT_NE(toggle, nullptr);
    QSignalSpy edited(&editor, &RequestEditor::edited);
    toggle->setChecked(true);
    EXPECT_EQ(edited.count(), 1);
    const core::Body body = editor.item().request.body;
    ASSERT_EQ(body.fields.size(), 1U);
    EXPECT_TRUE(body.fields[0].isFile);
    EXPECT_EQ(body.fields[0].value, "notes.txt");
    toggle->setChecked(false);
    EXPECT_FALSE(editor.item().request.body.fields[0].isFile);
}

TEST(RequestEditorTabs, FilePathInsideCollectionIsStoredRelative) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ASSERT_TRUE(QDir(dir.path()).mkpath("files"));
    RequestEditor editor;
    editor.setSendContextProvider([&] {
        mr::ui::SendContext context;
        context.collectionDir = dir.path();
        return context;
    });
    core::RequestItem item = makeItem("http://h");
    item.request.body.kind = core::BodyKind::Multipart;
    editor.setItem(item);
    FIND(tab, BodyTab, editor, "bodyTab");
    FIND(table, FieldTable, editor, "multipartTable");
    setCell(table, 0, 0, "f");
    tab->chooseMultipartFile(0, dir.path() + "/files/a b.bin");
    ASSERT_EQ(editor.item().request.body.fields.size(), 1U);
    EXPECT_EQ(editor.item().request.body.fields[0].value, "files/a b.bin");
    EXPECT_TRUE(editor.item().request.body.fields[0].isFile);

    FIND(file, QRadioButton, editor, "bodyKindFile");
    file->setChecked(true);
    tab->chooseBodyFile(dir.path() + "/files/a.bin");
    EXPECT_EQ(editor.item().request.body.filePath, "files/a.bin");
    FIND(path, QLineEdit, editor, "bodyFilePath");
    EXPECT_EQ(path->text(), "files/a.bin");
    // Outside the collection: absolute, with '/' separators.
    QTemporaryDir other;
    ASSERT_TRUE(other.isValid());
    tab->chooseBodyFile(other.path() + "/o.bin");
    EXPECT_EQ(editor.item().request.body.filePath, (other.path() + "/o.bin").toStdString());
    // A sibling directory sharing the name prefix is not inside.
    EXPECT_EQ(mr::ui::storedFilePath(dir.path() + "x/o.bin", dir.path()), dir.path() + "x/o.bin");
    // No collection (scratch tab): absolute.
    EXPECT_EQ(mr::ui::storedFilePath("/a/b", {}), "/a/b");
}

TEST(RequestEditorTabs, SetItemWithEveryBodyKindNeverEmitsEdited) {
    RequestEditor editor;
    QSignalSpy edited(&editor, &RequestEditor::edited);
    for (core::BodyKind kind :
         {core::BodyKind::Json, core::BodyKind::Form, core::BodyKind::Multipart,
          core::BodyKind::Raw, core::BodyKind::File, core::BodyKind::None}) {
        core::RequestItem item = makeItem("http://h/p?a=1");
        item.request.headers = {{"A", "1", true}};
        item.request.body.kind = kind;
        // Moved-in strings: assigning literals here trips a GCC 12 -O3 -Wrestrict false positive.
        item.request.body.text = std::string("text");
        item.request.body.filePath = std::string("f");
        item.request.body.contentType = std::string("text/csv");
        item.request.body.fields.resize(1);
        item.request.body.fields[0].name = "n";
        item.request.body.fields[0].isFile = true;
        editor.setItem(item);
    }
    EXPECT_EQ(edited.count(), 0);
    QTest::qWait(50); // late re-highlighting must not count as an edit either
    EXPECT_EQ(edited.count(), 0);
}

TEST(RequestEditorTabs, SwitchingRawToJsonDropsRawContentType) {
    core::RequestItem item = makeItem("http://h");
    item.request.body.kind = core::BodyKind::Raw;
    item.request.body.text = "<x/>";
    item.request.body.contentType = "application/xml";
    RequestEditor editor;
    editor.setItem(item);
    FIND(json, QRadioButton, editor, "bodyKindJson");
    json->setChecked(true);
    EXPECT_EQ(editor.item().request.body.kind, core::BodyKind::Json);
    EXPECT_TRUE(editor.item().request.body.contentType.empty());
    for (const char* name : {"bodyKindNone", "bodyKindForm", "bodyKindMultipart"}) {
        FIND(button, QRadioButton, editor, name);
        button->setChecked(true);
        EXPECT_TRUE(editor.item().request.body.contentType.empty()) << name;
    }
    // A stored JSON body keeps its own type.
    item.request.body.kind = core::BodyKind::Json;
    item.request.body.contentType = "application/vnd.api+json";
    editor.setItem(item);
    EXPECT_EQ(editor.item().request.body.contentType, "application/vnd.api+json");
}

namespace {

/// A request with a raw body of `text`, shown in `editor`.
void showRawBody(RequestEditor& editor, const std::string& text) {
    core::RequestItem item = makeItem("http://h");
    item.request.method = "POST";
    item.request.body.kind = core::BodyKind::Raw;
    item.request.body.text = text;
    editor.setItem(item);
}

/// The body as saved: the editor's item written to YAML and read back.
std::string savedBodyText(const RequestEditor& editor) {
    const auto parsed =
        mr::storage::parseRequestYaml(mr::storage::writeRequestYaml(editor.item()), "r");
    EXPECT_TRUE(parsed.value.has_value()) << parsed.error;
    return parsed.value ? parsed.value->request.body.text : std::string();
}

} // namespace

TEST(BodyTab, CrLfBodySurvivesAnEditElsewhere) {
    RequestEditor editor;
    showRawBody(editor, "a\r\nb\r\n");
    FIND(url, QLineEdit, editor, "urlEdit");
    url->setFocus();
    url->end(false);
    QTest::keyClicks(url, "/x");
    EXPECT_EQ(editor.item().request.url, "http://h/x");
    EXPECT_EQ(editor.item().request.body.text, "a\r\nb\r\n");
    EXPECT_EQ(savedBodyText(editor), "a\r\nb\r\n");
}

TEST(BodyTab, MixedLineEndsSurviveWhenUntouched) {
    RequestEditor editor;
    showRawBody(editor, "a\r\nb\nc\r");
    FIND(url, QLineEdit, editor, "urlEdit");
    url->setFocus();
    url->end(false);
    QTest::keyClicks(url, "/x");
    EXPECT_EQ(editor.item().request.body.text, "a\r\nb\nc\r");
    EXPECT_EQ(savedBodyText(editor), "a\r\nb\nc\r");
}

TEST(BodyTab, EditedCrLfBodyKeepsCrLf) {
    RequestEditor editor;
    // Two CR LF line ends and one lone LF: CR LF is the style most line ends use.
    showRawBody(editor, "a\r\nb\nc\r\n");
    FIND(body, QPlainTextEdit, editor, "bodyEditor");
    body->setFocus();
    body->moveCursor(QTextCursor::End);
    QTest::keyClicks(body, "d");
    QTest::keyClick(body, Qt::Key_Return);
    QTest::keyClicks(body, "e");
    const std::string text = editor.item().request.body.text;
    EXPECT_EQ(text, "a\r\nb\r\nc\r\nd\r\ne");
}

TEST(BodyTab, SwitchingKindKeepsUndo) {
    RequestEditor editor;
    core::RequestItem item = makeItem("http://h");
    item.request.body.kind = core::BodyKind::Json;
    item.request.body.text = "{}";
    editor.setItem(item);
    FIND(body, QPlainTextEdit, editor, "bodyEditor");
    body->setFocus();
    body->moveCursor(QTextCursor::End);
    QTest::keyClicks(body, "x");
    EXPECT_EQ(body->toPlainText(), "{}x");
    FIND(raw, QRadioButton, editor, "bodyKindRaw");
    raw->setChecked(true);
    EXPECT_EQ(editor.item().request.body.kind, core::BodyKind::Raw);
    body->undo();
    EXPECT_EQ(body->toPlainText(), "{}");
    EXPECT_EQ(editor.item().request.body.text, "{}");
}

TEST(RequestEditorTabs, DisabledAndEmptyValuedHeadersRoundTrip) {
    RequestEditor editor;
    core::RequestItem item = makeItem("http://h");
    item.request.headers = {{"X-Empty", "", true},
                            {"X-Off", "1", false},
                            {"X-Off-Empty", "", false},
                            {"X-On", "2", true}};
    editor.setItem(item);
    EXPECT_EQ(editor.item().request.headers, item.request.headers);
    EXPECT_EQ(editor.item().request, item.request);
}

TEST(RequestEditorTabs, SwitchingBodyKindAwayAndBackKeepsFormRows) {
    RequestEditor editor;
    core::RequestItem item = makeItem("http://h");
    item.request.body.kind = core::BodyKind::Form;
    item.request.body.fields.resize(2);
    item.request.body.fields[0].name = "a";
    item.request.body.fields[0].value = "1";
    item.request.body.fields[1].name = "b";
    item.request.body.fields[1].value = "";
    item.request.body.fields[1].enabled = false;
    editor.setItem(item);
    FIND(table, FieldTable, editor, "formTable");
    setCell(table, 2, 0, "typed"); // a row the user adds before switching
    const std::vector<core::FormField> before = editor.item().request.body.fields;
    ASSERT_EQ(before.size(), 3U);
    FIND(form, QRadioButton, editor, "bodyKindForm");
    for (const char* other :
         {"bodyKindJson", "bodyKindMultipart", "bodyKindRaw", "bodyKindFile", "bodyKindNone"}) {
        FIND(away, QRadioButton, editor, other);
        away->setChecked(true);
        ASSERT_NE(editor.item().request.body.kind, core::BodyKind::Form) << other;
        form->setChecked(true);
        ASSERT_EQ(editor.item().request.body.kind, core::BodyKind::Form) << other;
        EXPECT_EQ(editor.item().request.body.fields, before) << other;
    }
}
