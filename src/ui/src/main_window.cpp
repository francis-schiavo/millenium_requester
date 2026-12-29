#include "mr/ui/main_window.h"

#include "collection_wiring.h"
#include "elided_label.h"
#include "manual_window.h"
#include "mock_controller.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/history.h"
#include "mr/storage/app_data.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/app_state.h"
#include "mr/ui/appearance.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/cookie_jars.h"
#include "mr/ui/export_dialog.h"
#include "mr/ui/history_dock.h"
#include "mr/ui/history_store.h"
#include "mr/ui/import_wizard.h"
#include "mr/ui/preferences_dialog.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/response_view.h"
#include "mr/ui/skin.h"
#include "sample_copy.h"
#include "send_pipeline.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLatin1String>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSessionManager>
#include <QSettings>
#include <QShowEvent>
#include <QSplitter>
#include <QStatusBar>
#include <QThreadPool>
#include <QToolBar>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

constexpr auto kAppTitle = "Millenium Requester";

/// The first request of `folder` (at `prefix`) in display order, depth first; nullopt if none.
std::optional<core::ItemPath> firstRequest(const core::Folder& folder,
                                           const core::ItemPath& prefix) {
    for (const std::string& slug : core::displayOrder(folder)) {
        core::ItemPath path = prefix;
        path.push_back(slug);
        if (std::ranges::any_of(folder.requests,
                                [&](const core::RequestItem& r) { return r.slug == slug; })) {
            return path;
        }
        const auto sub = std::ranges::find(folder.folders, slug, &core::Folder::slug);
        if (sub != folder.folders.end()) {
            if (auto found = firstRequest(*sub, path)) {
                return found;
            }
        }
    }
    return std::nullopt;
}

QString joinPath(const core::ItemPath& path) {
    QStringList parts;
    for (const auto& slug : path) {
        parts << QString::fromStdString(slug);
    }
    return parts.join('/');
}

/// What this `commitDataRequest` is for. Windows (`WM_QUERYENDSESSION`) and macOS send it only
/// when the session ends. Every other platform (X11's session protocol, on Linux and the BSDs)
/// also sends it at a checkpoint, and Qt keeps the flag that tells them apart to itself: there
/// every call may be either.
SessionSave sessionSaveKind() {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    return SessionSave::Ending;
#else
    return SessionSave::MaybeCheckpoint;
#endif
}
} // namespace

MainWindow::MainWindow(QSettings* settings, QWidget* parent)
    : MainWindow(AppPaths::standard(), settings, parent) {}

MainWindow::MainWindow(AppPaths paths, QSettings* settings, QWidget* parent)
    : QMainWindow(parent), settings_(settings), paths_(std::move(paths)) {
    std::string globalsError;
    globals_ = storage::loadGlobals(paths_.configDir / "globals.yaml", globalsError);
    setWindowTitle(kAppTitle);
    resize(900, 650);
    installHelpKey();

    auto* left = new QWidget;
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(2);
    auto* treeHeader = new QLabel("Collections");
    treeHeader->setObjectName("collectionTreeHeader");
    leftLayout->addWidget(treeHeader);
    tree_ = new CollectionTree;
    leftLayout->addWidget(tree_);

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(left);
    tabs_ = new RequestTabs;
    splitter->addWidget(tabs_);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({220, 680});
    setCentralWidget(splitter);

    sendAction_ = new QAction("&Send", this);
    sendAction_->setShortcut(QKeySequence("Ctrl+Return"));
    connect(sendAction_, &QAction::triggered, this, [this] {
        if (RequestEditor* editor = tabs_->currentEditor()) {
            editor->sendOrCancel();
        }
    });
    copyCurlAction_ = new QAction("Copy as &curl", this);
    copyCurlAction_->setObjectName("copyCurlAction");
    copyCurlAction_->setShortcut(QKeySequence("Ctrl+Shift+C"));
    copyCurlAction_->setToolTip("Scripts do not run for Copy as curl");
    connect(copyCurlAction_, &QAction::triggered, this, [this] {
        if (RequestEditor* editor = tabs_->currentEditor()) {
            editor->copyAsCurl();
        }
    });
    importAction_ = new QAction("&Import OpenAPI…", this);
    importAction_->setObjectName("importOpenApiAction");
    connect(importAction_, &QAction::triggered, this, [this] { openImportWizard(); });
    exportAction_ = new QAction("&Export…", this);
    exportAction_->setObjectName("exportAction");
    exportAction_->setToolTip("Export the selected collection or folder to OpenAPI or a zip");
    connect(exportAction_, &QAction::triggered, this, [this] { exportCurrent(); });
    mock_ = new detail::MockController(settings_, this);
    buildMenus();
    QToolBar* toolbar = addToolBar("Main");
    toolbar->addAction(sendAction_);
    toolbar->addSeparator();
    toolbar->addAction(importAction_);
    toolbar->addAction(exportAction_);
    buildEnvironmentToolbar(toolbar);

    statusMessage_ = new ElidedLabel("Ready");
    statusMessage_->setObjectName("statusMessage");
    fileLabel_ = new QLabel;
    fileLabel_->setObjectName("fileLabel");
    offlineLabel_ = new QLabel("Offline");
    offlineLabel_->setObjectName("offlineLabel");
    statusBar()->addWidget(statusMessage_, 1);
    environmentStatus_ = new QLabel("Env: none");
    environmentStatus_->setObjectName("statusEnvironment");
    mockStatus_ = new QLabel;
    mockStatus_->setObjectName("mockStatus");
    mockStatus_->setVisible(false);
    statusBar()->addPermanentWidget(mockStatus_);
    statusBar()->addPermanentWidget(environmentStatus_);
    connect(mock_, &detail::MockController::runningChanged, this,
            [this](bool running, const QString& message) {
                mockAction_->setChecked(running);
                mockStatus_->setVisible(running);
                if (running) {
                    mockStatus_->setText(message);
                } else if (!message.isEmpty()) {
                    // A failed start (a busy port): on the status bar and in a box, so it is seen.
                    statusMessage_->setText(message);
                    showWarning(message, "mockServerError");
                }
            });
    statusBar()->addPermanentWidget(fileLabel_);
    statusBar()->addPermanentWidget(offlineLabel_);

    cookieJars_ = new CookieJars(paths_.dataDir / "cookies", this);
    connect(cookieJars_, &CookieJars::problem, this,
            [this](const QString& message) { statusMessage_->setText(message); });
    history_ = new HistoryStore(paths_.dataDir, {}, this);
    connect(history_, &HistoryStore::problem, this,
            [this](const QString& message) { statusMessage_->setText(message); });
    historyDock_ = new HistoryDock(history_, this);
    addDockWidget(Qt::RightDockWidgetArea, historyDock_);
    QAction* historyToggle = historyDock_->toggleViewAction();
    historyToggle->setText("&History");
    historyDock_->setVisible(false); // starts hidden; the action follows
    historyToggle->setObjectName("historyAction");
    viewMenu_->addAction(historyToggle);
    connect(historyDock_, &HistoryDock::statusMessage, statusMessage_, &QLabel::setText);
    connect(historyDock_, &HistoryDock::openRequested, this,
            [this](const core::HistoryEntry& entry) { tabs_->openFromHistory(entry); });
    wiring_ = std::make_unique<CollectionWiring>(tabs_, tree_);
    wiring_->setCookieJars(cookieJars_);
    wiring_->setHistoryStore(history_);
    wiring_->setSettings(settings_);
    wiring_->setGlobals(&globals_);
    wiring_->setGlobalsEditor(
        [this](const std::vector<core::VariableEdit>& edits) { return applyGlobalEdits(edits); });
    connect(tree_, &CollectionTree::runRequested, this,
            [this](CollectionSession* session, const core::ItemPath& folder) {
                wiring_->runFolder(session, folder);
            });
    connect(tree_, &CollectionTree::exportRequested, this,
            [this](CollectionSession* session, const core::ItemPath& folder) {
                openExportDialog(session, folder);
            });
    connect(tree_, &CollectionTree::closeRequested, this,
            [this](CollectionSession* session) { askCloseCollection(session); });
    connect(wiring_.get(), &CollectionWiring::statusMessage, statusMessage_, &QLabel::setText);
    connect(wiring_.get(), &CollectionWiring::locationsChanged, this, [this] {
        updateLocation();
        refreshEnvironmentUi();
    });
    connect(wiring_.get(), &CollectionWiring::environmentsChanged, this,
            [this] { refreshEnvironmentUi(); });
    connect(tabs_, &RequestTabs::statusMessage, statusMessage_, &QLabel::setText);
    connect(tabs_, &RequestTabs::busyChanged, this, [this] { updateSendAction(); });
    connect(tabs_, &RequestTabs::currentEditorChanged, this, [this](RequestEditor* editor) {
        updateSendAction();
        updateLocation();
        refreshEnvironmentUi();
        statusMessage_->setText(editor != nullptr ? editor->statusText() : "Ready");
    });
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this] { refreshEnvironmentUi(); });
    connect(wiring_.get(), &CollectionWiring::sessionsChanged, this, [this] {
        saveCollections();
        refreshEnvironmentUi();
    });
    restoreState();
    rebuildRecentMenu(); // now that the collections that could not be reopened are known
    refreshEnvironmentUi();
    if (!globalsError.empty()) {
        statusMessage_->setText(QString::fromStdString(globalsError));
    }
}

MainWindow::~MainWindow() {
    // A sample copy still running stops and removes what it wrote (its result is never shown).
    cancelSampleCopy_ = true;
    if (sampleCopy_.joinable()) {
        sampleCopy_.join();
    }
    // Teardown order matters. First every send still running (tab or runner) is cancelled, waited
    // for and its variable edits applied, while the wiring and its sessions still exist, so tabs
    // and runners treat their edits alike. Then the pipeline pool is drained (which also ends its
    // idle threads), so no worker outlives the window, let alone the application object. Only then
    // do the sessions go (see below).
    for (RequestController* controller : findChildren<RequestController*>()) {
        controller->settle();
    }
    detail::pipelinePool().waitForDone();
    mock_->disconnect(this);
    mock_->stop();
    // Nothing the tree, the tabs or the wiring emit while they are torn down may reach a handler
    // of this window: those handlers use the wiring.
    tree_->disconnect(this);
    tabs_->disconnect(this);
    wiring_->disconnect(this);
    // Sessions go first (each saves what is pending), while the tabs and the tree still exist.
    wiring_.reset();
    // Save the jars while the status bar still exists; nothing may report into a dead label.
    cookieJars_->flush();
    cookieJars_->disconnect(this);
    history_->flush();
    history_->disconnect(this);
    // The dock reads from the store, which was created first and so would be deleted first.
    delete historyDock_;
    historyDock_ = nullptr;
}

CollectionSession* MainWindow::openCollection(const QString& dir) {
    if (CollectionSession* open = wiring_->find(dir)) {
        open->flush(); // a collection whose folder came back resumes here at the latest
        tree_->selectSession(open);
        rememberRecent(dir);
        return open;
    }
    QString error;
    auto session = CollectionSession::open(dir, error);
    if (session == nullptr) {
        statusMessage_->setText(error);
        return nullptr;
    }
    CollectionSession* adopted = wiring_->adopt(std::move(session));
    rememberRecent(dir);
    return adopted;
}

CollectionSession* MainWindow::createCollection(const QString& dir, const QString& name) {
    QString error;
    auto session = CollectionSession::create(dir, name, error);
    if (session == nullptr) {
        statusMessage_->setText(error);
        return nullptr;
    }
    CollectionSession* adopted = wiring_->adopt(std::move(session));
    rememberRecent(dir);
    return adopted;
}

void MainWindow::closeCollection(CollectionSession* session) { wiring_->close(session); }

QStringList MainWindow::unsavedEditsReport(CollectionSession* only) {
    if (only != nullptr) {
        only->flush();
    } else {
        wiring_->flushAll();
    }
    return wiring_->unsavedEdits(only);
}

QStringList MainWindow::saveAllSessions() {
    QStringList failures;
    for (CollectionSession* session : wiring_->sessions()) {
        // A collection whose folder is gone with nothing pending has nothing to lose.
        if (!session->flush() && session->hasPendingSave()) {
            failures << QString("Could not save %1: %2")
                            .arg(QString::fromStdString(session->collection().name),
                                 session->lastSaveError());
        }
    }
    return failures;
}

bool MainWindow::askQuitDespite(const QStringList& failures, SessionSave kind) {
    QMessageBox box(QMessageBox::Warning, "Could not save", failures.join('\n'),
                    QMessageBox::NoButton, this);
    box.setObjectName("saveFailedDialog");
    // Where a checkpoint cannot be told from a logout, the button must not sound mild: at a
    // logout it loses the edits.
    const bool maybeCheckpoint = kind == SessionSave::MaybeCheckpoint;
    QPushButton* proceed = box.addButton(
        maybeCheckpoint ? "Continue Without Saving" : "Quit Anyway", QMessageBox::DestructiveRole);
    if (maybeCheckpoint) {
        box.setInformativeText("If you are logging out, the app quits without these edits.");
    }
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    return box.clickedButton() == proceed;
}

void MainWindow::flushAppData() {
    saveState();
    cookieJars_->flush();
    history_->flush();
}

bool MainWindow::endSession(SessionSave kind, const std::function<bool()>& mayAsk) {
    const QStringList failures = saveAllSessions();
    flushAppData();
    setQuitAnyway(false);
    if (failures.isEmpty()) {
        return true;
    }
    bool proceed = true;
    if (mayAsk()) {
        proceed = askQuitDespite(failures, kind);
    } else {
        for (const QString& failure : failures) {
            qWarning().noquote() << failure;
        }
    }
    // Kept for the quit that ends the session, if one follows (see `closeEvent`); a checkpoint
    // may be a logout where the platform cannot tell (`sessionSaveKind`).
    setQuitAnyway(proceed);
    return proceed;
}

void MainWindow::setQuitAnyway(bool agreed) {
    quitAnyway_ = agreed;
    sessionQuitting_ = false;
    // The quit that ends the session is seen only while an agreement waits for it.
    if (agreed) {
        qApp->installEventFilter(this);
    } else {
        qApp->removeEventFilter(this);
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == qApp && event->type() == QEvent::Quit) {
        sessionQuitting_ = true; // the windows close next, in this same call
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::commitData(QSessionManager& manager) {
    // Sends still running are left alone: the session may go on (a cancelled logout), and the
    // process may be ended at any moment after this returns.
    if (!endSession(sessionSaveKind(), [&manager] { return manager.allowsInteraction(); })) {
        manager.cancel();
    }
    manager.release();
}

bool MainWindow::commitDataForTest(SessionSave kind, bool mayAsk) {
    return endSession(kind, [mayAsk] { return mayAsk; });
}

bool MainWindow::confirmLosingEdits(CollectionSession* only, const QString& proceed) {
    const QStringList names = unsavedEditsReport(only);
    if (names.isEmpty()) {
        return true;
    }
    // Headless runs (tests, CI) have nobody to answer a modal box; never block them.
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) {
        return true;
    }
    QMessageBox box(QMessageBox::Warning, "Unsaved edits",
                    "These edits could not be saved: " + names.join(", "), QMessageBox::NoButton,
                    this);
    QPushButton* go = box.addButton(proceed, QMessageBox::DestructiveRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == go;
}

void MainWindow::askCloseCollection(CollectionSession* session) {
    if (confirmLosingEdits(session, "Close anyway")) {
        closeCollection(session);
    }
}

void MainWindow::setSkins(std::vector<Skin> skins, const QStringList& warnings) {
    skins_ = std::move(skins);
    skinWarnings_ = warnings;
    buildSkinMenu();
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (!skinWarnings_.isEmpty()) {
        statusMessage_->setText(skinWarnings_.join("; "));
        skinWarnings_.clear();
    }
}

void MainWindow::buildSkinMenu() {
    skinMenu_->clear();
    if (skinGroup_ == nullptr) {
        skinGroup_ = new QActionGroup(this);
        skinGroup_->setExclusive(true);
    }
    QActionGroup* group = skinGroup_;
    for (const Skin& skin : skins_) {
        QAction* action = skinMenu_->addAction(skin.name);
        action->setObjectName("skinAction_" + skin.id);
        action->setCheckable(true);
        action->setActionGroup(group);
        const QString id = skin.id;
        connect(action, &QAction::triggered, this, [this, id] { chooseSkin(id); });
    }
    updateSkinChecks();
}

void MainWindow::updateSkinChecks() {
    QString current = qApp->property("mr.skinId").toString();
    if (current.isEmpty()) {
        current = "win2000";
    }
    for (const Skin& skin : skins_) {
        if (auto* action = skinMenu_->findChild<QAction*>("skinAction_" + skin.id)) {
            action->setChecked(skin.id == current);
        }
    }
}

void MainWindow::chooseSkin(const QString& id) {
    if (settings_ != nullptr) {
        settings_->setValue(kSkinKey, id);
        reapplyAppearance();
    } else if (const Skin* skin = findSkin(skins_, id)) {
        applySkin(*qApp, *skin);
    }
    updateSkinChecks();
}

void MainWindow::reapplyAppearance() {
    if (settings_ != nullptr) {
        applyAppearance(*qApp, *settings_, skins_);
        for (ResponseView* view : findChildren<ResponseView*>()) {
            view->refreshLimit();
        }
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Every collection is saved first, while a failure can still be shown (`~MainWindow` saves
    // again, but has nowhere left to report to). After Quit Anyway at the end of the desktop
    // session, the failures are not asked about again when the quit that ends it closes the
    // window; any other close (the logout was cancelled, or it was a checkpoint) asks.
    const bool agreed = quitAnyway_ && (sessionQuitting_ || qApp->isSavingSession());
    setQuitAnyway(false);
    if (const QStringList failures = saveAllSessions(); !failures.isEmpty()) {
        if (!agreed && !askQuitDespite(failures, SessionSave::Ending)) {
            event->ignore();
            return;
        }
    } else if (!confirmLosingEdits(nullptr, "Quit anyway")) {
        event->ignore();
        return;
    }
    wiring_->closeRunners(); // before the flushes: a run writes local values and cookies
    mock_->stop();
    flushAppData();
    QMainWindow::closeEvent(event);
}

QStringList MainWindow::collectionsToRemember() {
    QStringList dirs;
    QStringList keys;
    for (const CollectionSession* session : wiring_->sessions()) {
        dirs << wiring_->keyOf(session);
        keys << wiring_->keyOf(session);
    }
    // Collections that could not be reopened at start (an unmounted drive) stay remembered
    // until the user opens them again; one opened meanwhile is listed once, as a session.
    QStringList stillMissing;
    for (const QString& dir : unopened_) {
        const QString k = CollectionWiring::key(dir);
        if (!keys.contains(k)) {
            keys << k;
            dirs << dir;
            stillMissing << dir;
        }
    }
    unopened_ = stillMissing;
    return dirs;
}

void MainWindow::saveCollections() {
    if (settings_ == nullptr || restoring_) {
        return;
    }
    AppState(*settings_).saveCollections(collectionsToRemember());
}

void MainWindow::saveState() {
    if (settings_ == nullptr) {
        return;
    }
    SavedState state;
    state.collections = collectionsToRemember();
    const RequestEditor* current = tabs_->currentEditor();
    for (int i = 0; i < tabs_->count(); ++i) {
        auto* editor = qobject_cast<RequestEditor*>(tabs_->widget(i));
        const QString dir = tabs_->collectionDirOf(editor);
        if (editor == nullptr || dir.isEmpty()) {
            continue; // scratch tab
        }
        if (editor == current) {
            state.activeTab = static_cast<int>(state.tabs.size());
        }
        state.tabs.push_back({.collectionDir = dir, .itemPath = joinPath(tabs_->pathOf(editor))});
    }
    AppState(*settings_).save(state);
}

void MainWindow::restoreState() {
    if (settings_ == nullptr) {
        return;
    }
    const SavedState state = AppState(*settings_).load();
    restoring_ = true;
    QStringList skipped;
    for (const QString& dir : state.collections) {
        if (wiring_->find(dir) != nullptr) {
            continue; // listed twice, or spelled differently
        }
        QString error;
        auto session = CollectionSession::open(dir, error);
        if (session == nullptr) {
            skipped << "Could not reopen " + dir + ": " + error;
            unopened_ << dir; // stays in the saved list: the drive may be back next time
            continue;
        }
        wiring_->adopt(std::move(session));
    }
    RequestEditor* active = nullptr;
    bool any = false;
    RequestEditor* const initialScratch = tabs_->currentEditor();
    for (int i = 0; i < state.tabs.size(); ++i) {
        CollectionSession* session = wiring_->find(state.tabs[i].collectionDir);
        if (session == nullptr) {
            continue;
        }
        core::ItemPath path;
        for (const QString& slug : state.tabs[i].itemPath.split('/', Qt::SkipEmptyParts)) {
            path.push_back(slug.toStdString());
        }
        const core::RequestItem* item = core::findRequest(session->collection(), path);
        if (item == nullptr) {
            continue;
        }
        RequestEditor* editor = tabs_->openItem(wiring_->keyOf(session), path, *item);
        any = true;
        if (i == state.activeTab) {
            active = editor;
        }
    }
    if (any) {
        tabs_->closeEditor(initialScratch);
        if (active != nullptr) {
            tabs_->setCurrentWidget(active);
        }
    }
    restoring_ = false;
    updateSendAction();
    updateLocation();
    if (!skipped.isEmpty()) {
        statusMessage_->setText(skipped.join("; "));
    }
}

void MainWindow::updateSendAction() {
    const RequestEditor* editor = tabs_->currentEditor();
    sendAction_->setText(editor != nullptr && editor->isBusy() ? "&Cancel" : "&Send");
}

void MainWindow::updateLocation() {
    RequestEditor* editor = tabs_->currentEditor();
    const CollectionSession* session = editor != nullptr ? wiring_->sessionOf(editor) : nullptr;
    if (session == nullptr) {
        setWindowTitle(kAppTitle);
        fileLabel_->clear();
        return;
    }
    setWindowTitle(
        QString("%1 - [%2]").arg(kAppTitle, QString::fromStdString(session->collection().name)));
    const QString folder = QFileInfo(wiring_->keyOf(session)).fileName();
    fileLabel_->setText(folder + "/" + joinPath(tabs_->pathOf(editor)));
}

void MainWindow::askNewCollection() {
    const QString dir = QFileDialog::getExistingDirectory(
        this, "New Collection - choose an empty folder or create one");
    if (dir.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, "New Collection", "Collection name:", QLineEdit::Normal,
                              QFileInfo(dir).fileName(), &ok);
    if (ok && !name.trimmed().isEmpty()) {
        createCollection(dir, name.trimmed());
    }
}

void MainWindow::askOpenCollection() {
    const QString dir = QFileDialog::getExistingDirectory(this, "Open Collection");
    if (!dir.isEmpty()) {
        openCollection(dir);
    }
}

void MainWindow::askOpenSampleCollection() {
    if (sampleCopy_.joinable()) {
        return; // one copy at a time (the menu item is disabled meanwhile)
    }
    const QString dir = detail::chooseSampleFolder(this);
    if (dir.isEmpty()) {
        return;
    }
    // About 60 small files: quick on a local disk, maybe not on a network share, so off the UI
    // thread. The result comes back queued; `~MainWindow` stops and joins a copy still running.
    samplesAction_->setEnabled(false);
    cancelSampleCopy_ = false;
    sampleCopy_ = std::thread([this, dir] {
        std::optional<QString> error;
        try {
            error = detail::copySamples(dir, &cancelSampleCopy_);
        } catch (const std::exception& e) { // nothing may escape the thread
            error = QString("Could not copy the samples: ") + QString::fromUtf8(e.what());
        } catch (...) {
            error = QString("Could not copy the samples: unknown error");
        }
        emit sampleCopyFinished(dir, error.value_or(QString()), error.has_value()); // queued
    });
}

void MainWindow::sampleCopyDone(const QString& dir, const std::optional<QString>& error) {
    if (sampleCopy_.joinable()) {
        sampleCopy_.join(); // it has just posted this: nothing is left for it to do
    }
    samplesAction_->setEnabled(true);
    if (error) {
        statusMessage_->setText(*error);
        showWarning(*error, "sampleCopyError");
        return;
    }
    CollectionSession* session = openCollection(dir);
    if (session == nullptr) {
        return;
    }
    session->setActiveEnvironment(std::string(detail::kSamplesEnvironment));
    // Its first request in a tab makes it the current collection (environment combo, title).
    if (const auto first = firstRequest(session->collection().root, {})) {
        wiring_->openRequest(session, *first);
    }
    tree_->selectSession(session);
    statusMessage_->setText(mock_->isRunning()
                                ? QString("Opened the sample collection")
                                : QString("Opened the sample collection; start Tools › Mock "
                                          "Server to send its requests"));
}

void MainWindow::showWarning(const QString& text, const char* objectName) {
    auto* box = new QMessageBox(QMessageBox::Warning, kAppTitle, text, QMessageBox::Ok, this);
    box->setObjectName(objectName);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open(); // window-modal without blocking
}

void MainWindow::closeCurrentCollection() {
    CollectionSession* session = tree_->currentSession();
    if (session == nullptr) {
        if (RequestEditor* editor = tabs_->currentEditor()) {
            session = wiring_->sessionOf(editor);
        }
    }
    if (session == nullptr) {
        statusMessage_->setText("No collection selected");
        return;
    }
    askCloseCollection(session);
}

void MainWindow::openImportWizard() {
    CollectionSession* target = nullptr;
    if (RequestEditor* editor = tabs_->currentEditor()) {
        target = wiring_->sessionOf(editor);
    }
    if (target == nullptr) {
        target = tree_->currentSession();
    }
    auto* wizard = new ImportWizard(target, this);
    wizard->setAttribute(Qt::WA_DeleteOnClose);
    connect(wizard, &ImportWizard::collectionWritten, this, [this](const QString& dir) {
        CollectionSession* session = openCollection(dir);
        if (session == nullptr) {
            return;
        }
        // Its first request in a tab makes it the current collection (environment combo, title),
        // the same path a tab switch takes.
        if (const auto first = firstRequest(session->collection().root, {})) {
            wiring_->openRequest(session, *first);
        }
        tree_->selectSession(session);
        statusMessage_->setText(
            QString(R"(Imported "%1")").arg(QString::fromStdString(session->collection().name)));
    });
    connect(wizard, &ImportWizard::folderImported, this,
            [this](CollectionSession* session, const core::ItemPath& path, const QString& notes) {
                if (QTreeWidgetItem* item = tree_->itemFor(session, path)) {
                    tree_->setCurrentItem(item);
                }
                const core::Folder* folder = core::findFolder(session->collection(), path);
                QString text =
                    QString(R"(Imported "%1" into "%2")")
                        .arg(QString::fromStdString(folder != nullptr ? folder->name : path.back()),
                             QString::fromStdString(session->collection().name));
                if (!notes.isEmpty()) {
                    text += ". " + notes;
                }
                statusMessage_->setText(text);
            });
    wizard->open(); // window-modal without blocking
}

void MainWindow::exportCurrent() {
    if (CollectionSession* selected = tree_->currentSession()) {
        openExportDialog(selected, tree_->currentFolderPath().value_or(core::ItemPath{}));
        return;
    }
    if (RequestEditor* editor = tabs_->currentEditor()) {
        if (CollectionSession* session = wiring_->sessionOf(editor)) {
            openExportDialog(session, {});
            return;
        }
    }
    statusMessage_->setText("No collection selected");
}

void MainWindow::openExportDialog(CollectionSession* session, const core::ItemPath& folder) {
    auto* dialog = new ExportDialog(session, folder, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &ExportDialog::exported, this, [this](const QString& file) {
        statusMessage_->setText("Exported to " + QDir::toNativeSeparators(file));
    });
    dialog->open();
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu("&File");
    connect(file->addAction("&New Collection..."), &QAction::triggered, this,
            [this] { askNewCollection(); });
    connect(file->addAction("&Open Collection..."), &QAction::triggered, this,
            [this] { askOpenCollection(); });
    QAction* samples = file->addAction("Open &Sample Collection...");
    samples->setObjectName("actionOpenSampleCollection");
    samples->setToolTip("Copies the sample requests into an empty folder and opens them");
    connect(samples, &QAction::triggered, this, [this] { askOpenSampleCollection(); });
    samplesAction_ = samples;
    connect(
        this, &MainWindow::sampleCopyFinished, this,
        [this](const QString& dir, const QString& error, bool failed) {
            sampleCopyDone(dir, failed ? std::optional<QString>(error) : std::nullopt);
        },
        Qt::QueuedConnection);
    connect(file->addAction("&Close Collection"), &QAction::triggered, this,
            [this] { closeCurrentCollection(); });
    buildRecentMenu(file);
    file->addSeparator();
    file->addAction(importAction_);
    file->addAction(exportAction_);
    file->addSeparator();
    QAction* exit = file->addAction("E&xit");
    connect(exit, &QAction::triggered, this, &QWidget::close);
    menuBar()->addMenu("&Edit");
    viewMenu_ = menuBar()->addMenu("&View");
    skinMenu_ = viewMenu_->addMenu("&Skin");
    skinMenu_->setObjectName("skinMenu");
    skins_ = builtInSkins();
    buildSkinMenu();
    QMenu* request = menuBar()->addMenu("&Request");
    request->setToolTipsVisible(true); // "Scripts do not run for Copy as curl"
    request->addAction(sendAction_);
    request->addAction(copyCurlAction_);
    tree_->addCollectionActions(menuBar()->addMenu("&Collection"));
    environmentMenu_ = menuBar()->addMenu("E&nvironment");
    manageEnvironmentsAction_ = environmentMenu_->addAction("&Manage Environments…");
    manageEnvironmentsAction_->setObjectName("manageEnvironmentsAction");
    manageEnvironmentsAction_->setShortcut(QKeySequence("Ctrl+E"));
    manageEnvironmentsAction_->setEnabled(false); // until a collection is current
    connect(manageEnvironmentsAction_, &QAction::triggered, this,
            [this] { openEnvironmentEditor(); });
    globalsAction_ = environmentMenu_->addAction("&Globals…");
    globalsAction_->setObjectName("globalsAction");
    connect(globalsAction_, &QAction::triggered, this, [this] { openGlobalsDialog(); });
    environmentMenu_->addSeparator();
    QMenu* tools = menuBar()->addMenu("&Tools");
    cookiesAction_ = tools->addAction("&Cookies…");
    cookiesAction_->setObjectName("cookiesAction");
    connect(cookiesAction_, &QAction::triggered, this, [this] { openCookiesDialog(); });
    mockAction_ = tools->addAction("Mock Server");
    mockAction_->setObjectName("actionMockServer");
    mockAction_->setCheckable(true);
    mockAction_->setToolTip("Serves the sample requests on 127.0.0.1 (port in Preferences)");
    connect(mockAction_, &QAction::triggered, this, [this](bool on) {
        if (on) {
            mock_->start();
        } else {
            mock_->stop();
        }
    });
    tools->addSeparator();
    preferencesAction_ = tools->addAction("&Preferences…");
    preferencesAction_->setObjectName("preferencesAction");
    connect(preferencesAction_, &QAction::triggered, this, [this] {
        auto* dialog = new PreferencesDialog(settings_, this);
        connect(dialog, &PreferencesDialog::appearanceChanged, this,
                [this] { reapplyAppearance(); });
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
    QMenu* help = menuBar()->addMenu("&Help");
    auto* userManual = help->addAction("User &Manual");
    userManual->setObjectName("actionUserManual");
    // F1 itself is the app-wide context help (installHelpKey); the menu shows it and opens the
    // start page.
    userManual->setShortcut(QKeySequence(Qt::Key_F1));
    userManual->setShortcutContext(Qt::WidgetShortcut);
    connect(userManual, &QAction::triggered, this,
            [this] { ManualWindow::show(this, QStringLiteral("index.md")); });
    auto* scriptingReference = help->addAction("&Scripting Reference");
    scriptingReference->setObjectName("actionScriptingReference");
    connect(scriptingReference, &QAction::triggered, this,
            [this] { ManualWindow::show(this, QStringLiteral("reference/scripting-api.md")); });
    help->addSeparator();
    QAction* about = help->addAction("&About");
    about->setObjectName("aboutAction");
    connect(about, &QAction::triggered, this, [this] { showAbout(); });
}

void MainWindow::showAbout() {
    auto* box = new QMessageBox(this);
    box->setObjectName("aboutBox");
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setWindowTitle("About Millenium Requester");
    box->setIcon(QMessageBox::Information);
    box->setText(QString("<b>Millenium Requester %1</b>").arg(QStringLiteral(MR_VERSION)));
    // The Qt version in use, for the LGPL notices (Windows DLL names carry no version).
    box->setInformativeText(QString("A desktop HTTP client.\n\nMIT licence.\nUses Qt %1 (LGPLv3, "
                                    "dynamically linked).")
                                .arg(QString::fromLatin1(qVersion())));
    auto* notices = box->addButton("Third-party licences…", QMessageBox::ActionRole);
    notices->setObjectName("thirdPartyButton");
    // Keep the About box open when the notices button is pressed.
    disconnect(notices, &QAbstractButton::clicked, nullptr, nullptr);
    connect(notices, &QAbstractButton::clicked, this, [this] { showThirdPartyNotices(); });
    box->addButton(QMessageBox::Ok);
    box->open();
}

QString thirdPartyNoticesPath(const QString& appDir) {
    const QDir dir(appDir);
    for (const QString& candidate :
         {dir.filePath("THIRD_PARTY_NOTICES.txt"),
          dir.filePath("../share/doc/millenium-requester/THIRD_PARTY_NOTICES.txt")}) {
        if (QFileInfo(candidate).isFile()) {
            return candidate;
        }
    }
    return {};
}

void MainWindow::showThirdPartyNotices() {
    const QString path = thirdPartyNoticesPath(QCoreApplication::applicationDirPath());
    QFile file(path);
    auto* dialog = new QDialog(this);
    dialog->setObjectName("noticesDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("Third-party licences");
    auto* layout = new QVBoxLayout(dialog);
    auto* text = new QPlainTextEdit(dialog);
    text->setObjectName("noticesText");
    text->setReadOnly(true);
    if (file.open(QIODevice::ReadOnly)) {
        text->setPlainText(QString::fromUtf8(file.readAll()));
    } else {
        text->setPlainText("Third-party notices are not included in this build.");
    }
    layout->addWidget(text);
    auto* close = new QPushButton("Close", dialog);
    connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
    layout->addWidget(close);
    dialog->resize(640, 480);
    dialog->open();
}

} // namespace mr::ui
