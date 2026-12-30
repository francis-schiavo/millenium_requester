// The New Resource dialog: suggestions from the path, edited fields, refusals.
#include "new_resource_dialog.h"

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <gtest/gtest.h>
#include <qt_wait.h>

using mr::ui::detail::NewResourceDialog;

namespace {

void typeInto(QLineEdit* edit, const QString& text) {
    edit->selectAll();
    QTest::keyClicks(edit, text);
}

} // namespace

TEST(NewResource, FillsFromPath) {
    NewResourceDialog dialog;
    FIND(path, QLineEdit, dialog, "resourcePath");
    FIND(folder, QLineEdit, dialog, "resourceFolderName");
    FIND(variable, QLineEdit, dialog, "resourceVariable");
    FIND(version, QCheckBox, dialog, "resourceVersion");
    FIND(create, QPushButton, dialog, "resourceCreateButton");
    typeInto(path, "/api/v1/categories");
    EXPECT_EQ(folder->text(), "categories");
    EXPECT_EQ(variable->text(), "categories:last_id");
    EXPECT_FALSE(version->isHidden());
    EXPECT_TRUE(version->isChecked());
    EXPECT_TRUE(version->text().contains("v1"));
    EXPECT_TRUE(create->isEnabled());
}

TEST(NewResource, EditedFieldsStayPut) {
    NewResourceDialog dialog;
    FIND(path, QLineEdit, dialog, "resourcePath");
    FIND(folder, QLineEdit, dialog, "resourceFolderName");
    FIND(variable, QLineEdit, dialog, "resourceVariable");
    typeInto(path, "/api/v1/categories");
    typeInto(variable, "cat_id");
    typeInto(path, "/api/v1/tags");
    EXPECT_EQ(variable->text(), "cat_id");
    EXPECT_EQ(folder->text(), "tags");
}

TEST(NewResource, RefusalDisablesCreate) {
    NewResourceDialog dialog;
    FIND(path, QLineEdit, dialog, "resourcePath");
    FIND(variable, QLineEdit, dialog, "resourceVariable");
    FIND(reason, QLabel, dialog, "resourceReason");
    FIND(create, QPushButton, dialog, "resourceCreateButton");
    EXPECT_FALSE(create->isEnabled());
    EXPECT_EQ(reason->text(), "Type the resource path, for example /api/v1/categories");
    typeInto(path, "/categories");
    EXPECT_TRUE(create->isEnabled());
    EXPECT_TRUE(reason->isHidden());
    typeInto(variable, "Cat");
    EXPECT_FALSE(create->isEnabled());
    EXPECT_FALSE(reason->isHidden());
    EXPECT_EQ(reason->text(), "Variable name \"Cat\" is not snake_case");
}

TEST(NewResource, NoVersionHidesBox) {
    NewResourceDialog dialog;
    FIND(path, QLineEdit, dialog, "resourcePath");
    FIND(version, QCheckBox, dialog, "resourceVersion");
    typeInto(path, "/categories");
    EXPECT_TRUE(version->isHidden());
}

TEST(NewResource, OptionsReflectFields) {
    NewResourceDialog dialog;
    FIND(path, QLineEdit, dialog, "resourcePath");
    FIND(folder, QLineEdit, dialog, "resourceFolderName");
    FIND(id, QLineEdit, dialog, "resourceIdField");
    FIND(version, QCheckBox, dialog, "resourceVersion");
    EXPECT_EQ(id->text(), "id");
    typeInto(path, "/api/v2/users");
    typeInto(folder, "People");
    typeInto(id, "uuid");
    version->setChecked(false);
    const auto o = dialog.options();
    EXPECT_EQ(o.path, "/api/v2/users");
    EXPECT_EQ(o.folderName, "People");
    EXPECT_EQ(o.variable, "users:last_id");
    EXPECT_EQ(o.idField, "uuid");
    EXPECT_FALSE(o.useVersionFolder);
}

TEST(NewResource, NoteShowsAndHides) {
    NewResourceDialog dialog;
    FIND(note, QLabel, dialog, "resourceNote");
    EXPECT_TRUE(note->isHidden());
    dialog.setVariableNote("hello");
    EXPECT_FALSE(note->isHidden());
    EXPECT_EQ(note->text(), "hello");
    dialog.setVariableNote("");
    EXPECT_TRUE(note->isHidden());
}
