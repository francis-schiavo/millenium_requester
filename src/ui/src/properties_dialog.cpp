#include "mr/ui/properties_dialog.h"

#include "auth_editor.h"
#include "inherit_info.h"
#include "manual_window.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/core/inherit.h"
#include "mr/core/model.h"
#include "mr/core/oauth2.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/request_controller.h"
#include "options_editor.h"
#include "script_examples.h"
#include "send_prepare.h"
#include "variable_highlight.h"
#include "variable_table.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QObject>
#include <QPointer>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
    setHelpTopic(preScript_, QStringLiteral("06-scripting-tutorial.md"));
    setHelpTopic(testScript_, QStringLiteral("06-scripting-tutorial.md"));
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
    QWidget* prePage = detail::scriptEditorPage(preScript_, detail::ScriptKind::PreRequest);
    prePage->setObjectName("propertiesPreScriptPage");
    QWidget* testPage = detail::scriptEditorPage(testScript_, detail::ScriptKind::Test);
    testPage->setObjectName("propertiesTestScriptPage");
    // F1 on the Insert example button opens the scripting chapter too.
    setHelpTopic(prePage, QStringLiteral("06-scripting-tutorial.md"));
    setHelpTopic(testPage, QStringLiteral("06-scripting-tutorial.md"));
    tabs->addTab(prePage, "Pre-request Script");
    tabs->addTab(testPage, "Tests");
    if (folder != nullptr) {
        variables_ = new VariableTable;
        variables_->setObjectName("propertiesVariables");
        variables_->setScopeName("this folder");
        shownVariables_ = folder->variables;
        if (const auto it = session->localState().folders.find(core::folderKey(path_));
            it != session->localState().folders.end()) {
            shownCurrent_ = it->second;
        }
        variables_->load(shownVariables_, shownCurrent_);
        variablesProblem_ = new QLabel;
        variablesProblem_->setObjectName("propertiesVariablesProblem");
        variablesProblem_->setStyleSheet("color: #c00000");
        variablesProblem_->setWordWrap(true);
        connect(variables_, &VariableTable::edited, variablesProblem_, &QLabel::clear);
        auto* show = new QCheckBox("Show values");
        show->setObjectName("propertiesShowSecrets");
        connect(show, &QCheckBox::toggled, variables_, &VariableTable::setShowSecrets);
        auto* page = new QWidget;
        auto* pageLayout = new QVBoxLayout(page);
        pageLayout->addWidget(new QLabel("Folder variables (win over the environment for the "
                                         "requests in this folder):"));
        pageLayout->addWidget(variables_, 1);
        pageLayout->addWidget(show);
        pageLayout->addWidget(variablesProblem_);
        setHelpTopic(page, QStringLiteral("04-variables-and-environments.md"));
        tabs->addTab(page, "Variables");
    }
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

bool PropertiesDialog::applyVariables() {
    if (variables_ == nullptr) {
        return true;
    }
    const std::vector<core::Variable> declared = variables_->variables();
    if (declared != shownVariables_) {
        if (!session_->updateFolderVariables(path_, declared)) {
            return false;
        }
        shownVariables_ = declared;
    }
    // Only what the user changed against the loaded copy: a value a script set meanwhile stays.
    const core::LocalValues now = variables_->currentValues();
    for (const auto& [name, before] : shownCurrent_) {
        const auto it = now.find(name);
        if (it == now.end()) {
            if (!session_->setFolderCurrentValue(path_, name, std::nullopt)) {
                return false;
            }
        } else if (it->second != before &&
                   !session_->setFolderCurrentValue(path_, name, it->second)) {
            return false;
        }
    }
    for (const auto& [name, value] : now) {
        if (!shownCurrent_.contains(name) && !session_->setFolderCurrentValue(path_, name, value)) {
            return false;
        }
    }
    shownCurrent_ = now;
    return true;
}

bool PropertiesDialog::apply() {
    if (session_.isNull()) {
        return false;
    }
    if (variables_ != nullptr) {
        if (const QString p = variables_->problem(); !p.isEmpty()) {
            variablesProblem_->setText(p);
            return false;
        }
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
    if (newPre || newTest) {
        if (!session_->updateFolderScripts(path_, newPre, newTest)) {
            return false;
        }
        shownPre_ = pre;
        shownTest_ = test;
    }
    return applyVariables();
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

void PropertiesDialog::setTokenContext(std::function<SendContext()> provider) {
    if (session_.isNull()) {
        return;
    }
    const QPointer<CollectionSession> session = session_;
    const auto context = [session, provide = std::move(provider)] {
        return session != nullptr && provide ? provide() : SendContext{};
    };
    TokenSupport support;
    support.broker = session_->tokens();
    support.owner = core::ownerKey(path_);
    support.ownerLabel = "collection";
    if (const core::Folder* folder =
            path_.empty() ? nullptr : core::findFolder(session_->collection(), path_)) {
        support.ownerLabel = "folder \"" + folder->name + '"';
    }
    support.environment = [session] {
        return session != nullptr ? session->activeEnvironment().value_or("") : std::string();
    };
    support.scopes = [context] { return core::toScopes(context().scopeValues); };
    support.secretNames = [context] { return context().secretNames; };
    support.options = [this, context] {
        // The dialog's current options over what the item inherits.
        const SendContext now = context();
        const core::Options own = options_->options();
        const core::Options effective =
            path_.empty() || session_ == nullptr
                ? own
                : core::effectiveOptions(session_->collection(), path_, own);
        // Not a request: `ParentDir` has no folders here and stays as typed.
        core::FunctionContext functions;
        functions.now = std::chrono::system_clock::now();
        return detail::tokenRequestOptions(effective, core::toScopes(now.scopeValues),
                                           now.collectionDir, &functions);
    };
    auth_->setTokenSupport(std::move(support));
    connect(session_, &CollectionSession::environmentsChanged, auth_, &AuthEditor::refreshVariables,
            Qt::UniqueConnection);
}

void PropertiesDialog::accept() {
    if (apply()) {
        QDialog::accept();
    }
}

} // namespace mr::ui
