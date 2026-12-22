#include "body_tab.h"
#include "field_table.h"
#include "mr/ui/request_editor.h"

#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <gtest/gtest.h>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::BodyTab;
using mr::ui::FieldTable;
using mr::ui::RequestEditor;

core::RequestItem makeItem() {
    core::RequestItem item;
    item.slug = "r";
    item.name = "r";
    item.request.url = "http://127.0.0.1/";
    return item;
}

} // namespace

TEST(NamelessRows, HeadersRowWithoutNameIsMarkedAndNotSaved) {
    RequestEditor editor;
    editor.setItem(makeItem());
    FIND(table, FieldTable, editor, "headersTable");
    QSignalSpy status(&editor, &RequestEditor::statusMessage);
    table->setCellText(0, 1, "orphan value");
    EXPECT_TRUE(editor.item().request.headers.empty());
    EXPECT_EQ(table->item(0, 0)->background().color(), QColor(255, 160, 160));
    EXPECT_EQ(table->item(0, 0)->toolTip(), "Rows without a name are not saved");
    ASSERT_GE(status.count(), 1);
    EXPECT_EQ(status.last().first().toString(), "Rows without a name are not saved");
    EXPECT_EQ(editor.statusText(), "Rows without a name are not saved");
    table->setCellText(0, 0, "X-Name");
    EXPECT_EQ(table->item(0, 0)->background().style(), Qt::NoBrush);
    EXPECT_TRUE(table->item(0, 0)->toolTip().isEmpty());
    ASSERT_EQ(editor.item().request.headers.size(), 1U);
}

TEST(NamelessRows, FormAndMultipartRowsAreMarkedToo) {
    BodyTab tab([] { return QString(); });
    core::Body body;
    body.kind = core::BodyKind::Form;
    tab.setBody(body);
    FIND(form, FieldTable, tab, "formTable");
    QSignalSpy hint(&tab, &BodyTab::hint);
    form->setCellText(0, 1, "v");
    EXPECT_EQ(form->item(0, 0)->background().color(), QColor(255, 160, 160));
    EXPECT_EQ(hint.count(), 1);
    EXPECT_TRUE(tab.body().fields.empty());

    body.kind = core::BodyKind::Multipart;
    tab.setBody(body);
    FIND(multipart, FieldTable, tab, "multipartTable");
    multipart->fileButton(0)->setChecked(true); // a file part without a name
    EXPECT_EQ(multipart->item(0, 0)->background().color(), QColor(255, 160, 160));
    EXPECT_TRUE(tab.body().fields.empty());
}

TEST(MultipartFile, CancellingTheFileDialogKeepsATextPart) {
    BodyTab tab([] { return QString(); });
    core::Body body;
    body.kind = core::BodyKind::Multipart;
    body.fields.push_back(
        {.name = "f", .value = "hello", .enabled = true, .isFile = false, .contentType = ""});
    tab.setBody(body);
    FIND(table, FieldTable, tab, "multipartTable");
    QPushButton* toggle = table->fileButton(0);
    ASSERT_NE(toggle, nullptr);
    toggle->setChecked(true); // as a click would, before the dialog opens
    QSignalSpy changed(&tab, &BodyTab::changed);
    tab.finishMultipartBrowse(0, QString());
    EXPECT_FALSE(toggle->isChecked());
    EXPECT_GE(changed.count(), 1);
    const core::Body result = tab.body();
    ASSERT_EQ(result.fields.size(), 1U);
    EXPECT_FALSE(result.fields[0].isFile);
    EXPECT_EQ(result.fields[0].value, "hello");

    toggle->setChecked(true);
    tab.finishMultipartBrowse(0, "/tmp/some file.txt");
    EXPECT_TRUE(toggle->isChecked());
    EXPECT_TRUE(tab.body().fields[0].isFile);
}

TEST(BodyFilePath, HandTypedBackslashesAreNormalised) {
    BodyTab tab([] { return QString(); });
    core::Body body;
    body.kind = core::BodyKind::File;
    tab.setBody(body);
    FIND(path, QLineEdit, tab, "bodyFilePath");
    path->setText(R"(data\sub\payload.bin)");
    EXPECT_EQ(tab.body().filePath, "data/sub/payload.bin");

    body.kind = core::BodyKind::Multipart;
    body.fields.push_back(
        {.name = "f", .value = R"(a\b.txt)", .enabled = true, .isFile = true, .contentType = ""});
    tab.setBody(body);
    EXPECT_EQ(tab.body().fields[0].value, "a/b.txt");
}
