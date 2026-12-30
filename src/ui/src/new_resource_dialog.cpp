#include "new_resource_dialog.h"

#include "mr/core/resource.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

namespace mr::ui::detail {

NewResourceDialog::NewResourceDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle("New Resource");
    setObjectName("newResourceDialog");
    path_ = new QLineEdit(this);
    path_->setObjectName("resourcePath");
    path_->setPlaceholderText("{{base_url}}/api/v1/categories");
    version_ = new QCheckBox(this);
    version_->setObjectName("resourceVersion");
    version_->setChecked(true);
    version_->hide();
    folder_ = new QLineEdit(this);
    folder_->setObjectName("resourceFolderName");
    variable_ = new QLineEdit(this);
    variable_->setObjectName("resourceVariable");
    idField_ = new QLineEdit("id", this);
    idField_->setObjectName("resourceIdField");
    auto* preview = new QLabel(
        "Will create: GET list · POST create · GET show · PATCH update · DELETE delete", this);
    preview->setObjectName("resourcePreview");
    reason_ = new QLabel(this);
    reason_->setObjectName("resourceReason");
    note_ = new QLabel(this);
    note_->setObjectName("resourceNote");
    note_->setWordWrap(true);
    note_->hide();

    auto* form = new QFormLayout;
    form->addRow("Resource path:", path_);
    form->addRow(QString(), version_);
    form->addRow("Folder name:", folder_);
    form->addRow("ID variable:", variable_);
    form->addRow("ID field:", idField_);

    auto* buttons = new QDialogButtonBox(this);
    create_ = buttons->addButton("Create", QDialogButtonBox::AcceptRole);
    create_->setObjectName("resourceCreateButton");
    create_->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(preview);
    layout->addWidget(note_);
    layout->addWidget(reason_);
    layout->addWidget(buttons);

    connect(path_, &QLineEdit::textChanged, this, [this] {
        followPath();
        refresh();
    });
    connect(folder_, &QLineEdit::textEdited, this, [this] { folderEdited_ = true; });
    connect(variable_, &QLineEdit::textEdited, this, [this] { variableEdited_ = true; });
    for (QLineEdit* edit : {folder_, variable_, idField_}) {
        connect(edit, &QLineEdit::textChanged, this, &NewResourceDialog::refresh);
    }
    refresh();
}

core::ResourceOptions NewResourceDialog::options() const {
    core::ResourceOptions o;
    o.path = path_->text().toStdString();
    o.folderName = folder_->text().toStdString();
    o.variable = variable_->text().toStdString();
    o.idField = idField_->text().toStdString();
    o.useVersionFolder = !version_->isHidden() && version_->isChecked();
    return o;
}

void NewResourceDialog::setVariableNote(const QString& note) {
    note_->setText(note);
    note_->setVisible(!note.isEmpty());
}

void NewResourceDialog::followPath() {
    const core::ResourceGuess guess = core::guessResource(path_->text().toStdString());
    if (!folderEdited_) {
        folder_->setText(QString::fromStdString(guess.folderName));
    }
    if (!variableEdited_) {
        variable_->setText(QString::fromStdString(guess.variable));
    }
    const QString version = QString::fromStdString(guess.version.value_or(""));
    if (version.isEmpty()) {
        version_->hide();
    } else {
        if (version != lastVersion_) {
            version_->setChecked(true);
        }
        version_->setText(QString("Version folder: %1 (URLs use {{ParentDir(1)}})").arg(version));
        version_->show();
    }
    lastVersion_ = version;
}

void NewResourceDialog::refresh() {
    const QString refusal = QString::fromStdString(core::resourceRefusal(options()));
    reason_->setText(refusal);
    reason_->setVisible(!refusal.isEmpty());
    create_->setEnabled(refusal.isEmpty());
}

} // namespace mr::ui::detail
