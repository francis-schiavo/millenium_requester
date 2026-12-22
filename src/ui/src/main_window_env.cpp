#include "collection_wiring.h"
#include "mr/storage/app_data.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/environment_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QToolBar>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

void MainWindow::buildEnvironmentToolbar(QToolBar* toolbar) {
    auto* spacer = new QWidget;
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);
    toolbar->addWidget(new QLabel("Environment: "));
    environmentCombo_ = new QComboBox;
    environmentCombo_->setObjectName("environmentCombo");
    environmentCombo_->setMinimumContentsLength(14);
    environmentCombo_->addItem("No environment", QString());
    environmentCombo_->setEnabled(false);
    toolbar->addWidget(environmentCombo_);
    connect(environmentCombo_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!refreshingEnvironments_ && index >= 0) {
            chooseEnvironment(environmentCombo_->itemData(index).toString());
        }
    });
}

void MainWindow::chooseEnvironment(const QString& slug) {
    RequestEditor* editor = tabs_->currentEditor();
    CollectionSession* session = editor != nullptr ? wiring_->sessionOf(editor) : nullptr;
    if (session == nullptr) {
        return;
    }
    // The wiring remembers the choice (AppState) when the session reports the change.
    if (!session->setActiveEnvironment(slug.isEmpty() ? std::nullopt
                                                      : std::optional(slug.toStdString()))) {
        statusMessage_->setText("That environment no longer exists");
    }
    refreshEnvironmentUi();
}

CollectionSession* MainWindow::managedSession() const {
    if (!wiring_) {
        return nullptr;
    }
    if (RequestEditor* editor = tabs_->currentEditor()) {
        if (CollectionSession* session = wiring_->sessionOf(editor)) {
            return session;
        }
    }
    if (CollectionSession* selected = tree_->currentSession()) {
        return selected;
    }
    const auto open = wiring_->sessions();
    return open.size() == 1 ? open.front() : nullptr;
}

void MainWindow::openEnvironmentEditor() {
    CollectionSession* session = managedSession();
    if (session == nullptr) {
        return;
    }
    auto* dialog = new EnvironmentEditor(session, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open(); // window-modal without blocking
}

void MainWindow::openGlobalsDialog() {
    auto* dialog = new GlobalsDialog(globals_, paths_.configDir / "globals.yaml", this,
                                     [this] { return globals_; });
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // The wiring reads `globals_` at send time, so the next Send already uses the saved values.
    connect(dialog, &GlobalsDialog::saved, this, [this](core::Globals saved) {
        globals_ = std::move(saved);
        tabs_->refreshVariables();
    });
    dialog->open();
}

std::string MainWindow::applyGlobalEdits(const std::vector<core::VariableEdit>& edits) {
    const core::Globals before = globals_;
    for (const core::VariableEdit& edit : edits) {
        if (edit.scope != core::EditScope::Globals || edit.name.empty()) {
            continue;
        }
        if (edit.value) {
            globals_.current[edit.name] = *edit.value;
        } else {
            globals_.current.erase(edit.name);
        }
    }
    if (globals_ == before) {
        return {};
    }
    std::string error;
    if (!storage::saveGlobals(paths_.configDir / "globals.yaml", globals_, error)) {
        globals_ = before;
        if (error.empty()) {
            error = "Could not save the globals";
        }
        statusMessage_->setText(QString::fromStdString(error));
        return error;
    }
    tabs_->refreshVariables();
    return {};
}

void MainWindow::refreshEnvironmentUi() {
    if (environmentCombo_ == nullptr || refreshingEnvironments_ || !wiring_) { // gone while closing
        return;
    }
    refreshingEnvironments_ = true;
    RequestEditor* editor = tabs_->currentEditor();
    const CollectionSession* session = editor != nullptr ? wiring_->sessionOf(editor) : nullptr;
    const std::string active = session != nullptr ? session->activeEnvironment().value_or("") : "";

    environmentCombo_->clear();
    environmentCombo_->addItem("No environment", QString());
    for (QAction* old : environmentItems_) {
        environmentMenu_->removeAction(old);
        old->deleteLater(); // may be the action whose handler is running
    }
    environmentItems_.clear();
    QString activeName;
    if (session != nullptr) {
        for (const core::Environment& env : session->collection().environments) {
            const QString name = QString::fromStdString(env.name);
            const QString slug = QString::fromStdString(env.slug);
            environmentCombo_->addItem(name, slug);
            if (env.slug == active) {
                environmentCombo_->setCurrentIndex(environmentCombo_->count() - 1);
                activeName = name;
            }
            QAction* item = environmentMenu_->addAction(name);
            item->setCheckable(true);
            item->setChecked(env.slug == active);
            connect(item, &QAction::triggered, this,
                    [this, slug](bool checked) { chooseEnvironment(checked ? slug : QString()); });
            environmentItems_.push_back(item);
        }
    }
    environmentCombo_->setEnabled(session != nullptr);
    manageEnvironmentsAction_->setEnabled(managedSession() != nullptr);
    environmentStatus_->setText("Env: " + (activeName.isEmpty() ? QString("none") : activeName));
    refreshingEnvironments_ = false;
}

} // namespace mr::ui
