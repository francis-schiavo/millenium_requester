#include "mr/ui/properties_dialog.h"

#include "auth_editor.h"
#include "inherit_info.h"
#include "mr/ui/collection_session.h"
#include "options_editor.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QTabWidget>
#include <QVBoxLayout>
#include <utility>

namespace mr::ui {

PropertiesDialog::PropertiesDialog(CollectionSession* session, core::ItemPath path, QWidget* parent)
    : QDialog(parent), session_(session), path_(std::move(path)),
      auth_(new AuthEditor(!path_.empty())),
      options_(new OptionsEditor([session] { return session->directory(); })) {
    const core::Collection& collection = session->collection();
    const core::Folder* folder = path_.empty() ? nullptr : core::findFolder(collection, path_);
    setWindowTitle(path_.empty() ? "Collection Properties" : "Folder Properties");
    setObjectName("propertiesDialog");

    auto* name =
        new QLineEdit(QString::fromStdString(folder != nullptr ? folder->name : collection.name));
    name->setObjectName("propertiesName");
    name->setReadOnly(true);
    auth_->setObjectName("propertiesAuth");
    options_->setObjectName("propertiesOptions");

    // The collection has nothing above it: its greyed defaults are the built-in ones.
    const InheritedSettings inherited =
        path_.empty() ? InheritedSettings{} : inheritedAbove(collection, path_);
    storedAuth_ = folder != nullptr ? folder->auth : collection.auth;
    auth_->setAuth(storedAuth_);
    shownAuth_ = auth_->auth();
    connect(auth_, &AuthEditor::changed, this, [this] { authTouched_ = true; });
    auth_->setInherited(inherited);
    options_->setInherited(inherited);
    options_->setOptions(folder != nullptr ? folder->defaults : collection.defaults);

    auto* tabs = new QTabWidget;
    tabs->addTab(auth_, "Auth");
    tabs->addTab(options_, "Options");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &PropertiesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(path_.empty() ? "Collection name:" : "Folder name:"));
    layout->addWidget(name);
    layout->addWidget(tabs, 1);
    layout->addWidget(buttons);
    resize(520, 420);
}

PropertiesDialog::~PropertiesDialog() = default;

bool PropertiesDialog::apply() {
    if (session_.isNull()) {
        return false;
    }
    // An untouched auth keeps what is stored (a hand-edited "inherit" on the collection shows as
    // "No auth" but is not rewritten). Once the user touched the combo, what it shows is written,
    // so choosing "No auth" over such an "inherit" stores `none`.
    const core::Auth auth =
        !authTouched_ && auth_->auth() == shownAuth_ ? storedAuth_ : auth_->auth();
    return path_.empty() ? session_->updateCollectionSettings(auth, options_->options())
                         : session_->updateFolderSettings(path_, auth, options_->options());
}

void PropertiesDialog::accept() {
    if (apply()) {
        QDialog::accept();
    }
}

} // namespace mr::ui
