#include "mr/ui/properties_dialog.h"

#include "auth_editor.h"
#include "inherit_info.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "options_editor.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QTabWidget>
#include <QVBoxLayout>
#include <optional>
#include <string>
#include <utility>

namespace mr::ui {

PropertiesDialog::PropertiesDialog(CollectionSession* session, core::ItemPath path, QWidget* parent)
    : QDialog(parent), session_(session), path_(std::move(path)),
      auth_(new AuthEditor(!path_.empty())),
      options_(new OptionsEditor([guard = QPointer<CollectionSession>(session)] {
          return guard != nullptr ? guard->directory() : QString();
      })),
      preScript_(new CodeEditor), testScript_(new CodeEditor) {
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

    preScript_->setObjectName("propertiesPreScript");
    testScript_->setObjectName("propertiesTestScript");
    preScript_->setLanguage("JavaScript");
    testScript_->setLanguage("JavaScript");
    const core::Folder& scripted = folder != nullptr ? *folder : collection.root;
    shownPre_ = QString::fromStdString(scripted.preRequestScript);
    shownTest_ = QString::fromStdString(scripted.testScript);
    preScript_->setContent(shownPre_);
    testScript_->setContent(shownTest_);
    // Compare with what the editors show (CRLF becomes LF there), not with the stored bytes.
    shownPre_ = preScript_->toPlainText();
    shownTest_ = testScript_->toPlainText();

    auto* tabs = new QTabWidget;
    tabs->addTab(auth_, "Auth");
    tabs->addTab(options_, "Options");
    tabs->addTab(preScript_, "Pre-request Script");
    tabs->addTab(testScript_, "Tests");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &PropertiesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(path_.empty() ? "Collection name:" : "Folder name:"));
    layout->addWidget(name);
    layout->addWidget(tabs, 1);
    layout->addWidget(buttons);
    resize(520, 420);
    // The editors' variable support reads the session: nothing is left open without it.
    connect(session, &QObject::destroyed, this, &QDialog::reject);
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
    const bool settingsSaved =
        path_.empty() ? session_->updateCollectionSettings(auth, options_->options())
                      : session_->updateFolderSettings(path_, auth, options_->options());
    if (!settingsSaved) {
        return false;
    }
    // A script the user did not touch is left as it is on disk now (nullopt).
    const QString pre = preScript_->toPlainText();
    const QString test = testScript_->toPlainText();
    std::optional<std::string> newPre;
    std::optional<std::string> newTest;
    if (pre != shownPre_) {
        newPre = pre.toStdString();
    }
    if (test != shownTest_) {
        newTest = test.toStdString();
    }
    if (!newPre && !newTest) {
        return true;
    }
    if (!session_->updateFolderScripts(path_, newPre, newTest)) {
        return false;
    }
    shownPre_ = pre;
    shownTest_ = test;
    return true;
}

void PropertiesDialog::setVariableSupport(
    std::function<std::optional<core::VariableSource>(std::string_view)> lookup,
    std::function<std::vector<core::NamedVariable>()> lister) {
    const QPointer<CollectionSession> session = session_;
    const VariableLookup guardedLookup = [session,
                                          find = std::move(lookup)](std::string_view name) {
        return session != nullptr && find ? find(name) : std::optional<core::VariableSource>();
    };
    const VariableLister guardedLister = [session, list = std::move(lister)] {
        return session != nullptr && list ? list() : std::vector<core::NamedVariable>();
    };
    auth_->setVariableSupport(guardedLookup, guardedLister);
    options_->setVariableSupport(guardedLookup, guardedLister);
}

void PropertiesDialog::accept() {
    if (apply()) {
        QDialog::accept();
    }
}

} // namespace mr::ui
