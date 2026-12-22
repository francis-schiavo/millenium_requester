#include "mr/ui/main_window.h"

#include "collection_wiring.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <QVBoxLayout>

namespace mr::ui {

namespace {

constexpr auto kAppTitle = "Millenium Requester";

QString joinPath(const core::ItemPath& path) {
    QStringList parts;
    for (const auto& slug : path) {
        parts << QString::fromStdString(slug);
    }
    return parts.join('/');
}

} // namespace

MainWindow::MainWindow(QSettings* settings, QWidget* parent)
    : QMainWindow(parent), settings_(settings) {
    setWindowTitle(kAppTitle);
    resize(900, 650);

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
    buildMenus();
    addToolBar("Main")->addAction(sendAction_);

    statusMessage_ = new QLabel("Ready");
    statusMessage_->setObjectName("statusMessage");
    fileLabel_ = new QLabel;
    fileLabel_->setObjectName("fileLabel");
    offlineLabel_ = new QLabel("Offline");
    offlineLabel_->setObjectName("offlineLabel");
    statusBar()->addWidget(statusMessage_, 1);
    statusBar()->addPermanentWidget(fileLabel_);
    statusBar()->addPermanentWidget(offlineLabel_);

    wiring_ = std::make_unique<CollectionWiring>(tabs_, tree_);
    connect(wiring_.get(), &CollectionWiring::statusMessage, statusMessage_, &QLabel::setText);
    connect(wiring_.get(), &CollectionWiring::locationsChanged, this, [this] { updateLocation(); });
    connect(tabs_, &RequestTabs::statusMessage, statusMessage_, &QLabel::setText);
    connect(tabs_, &RequestTabs::busyChanged, this, [this] { updateSendAction(); });
    connect(tabs_, &RequestTabs::currentEditorChanged, this, [this](RequestEditor* editor) {
        updateSendAction();
        updateLocation();
        statusMessage_->setText(editor != nullptr ? editor->statusText() : "Ready");
    });
}

MainWindow::~MainWindow() {
    // Sessions go first (each saves what is pending), while the tabs and the tree still exist.
    wiring_.reset();
}

CollectionSession* MainWindow::openCollection(const QString& dir) {
    if (CollectionSession* open = wiring_->find(dir)) {
        tree_->selectSession(open);
        return open;
    }
    QString error;
    auto session = CollectionSession::open(dir, error);
    if (session == nullptr) {
        statusMessage_->setText(error);
        return nullptr;
    }
    return wiring_->adopt(std::move(session));
}

CollectionSession* MainWindow::createCollection(const QString& dir, const QString& name) {
    QString error;
    auto session = CollectionSession::create(dir, name, error);
    if (session == nullptr) {
        statusMessage_->setText(error);
        return nullptr;
    }
    return wiring_->adopt(std::move(session));
}

void MainWindow::closeCollection(CollectionSession* session) { wiring_->close(session); }

void MainWindow::closeEvent(QCloseEvent* event) {
    wiring_->flushAll();
    QMainWindow::closeEvent(event);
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
    const QString folder = QFileInfo(CollectionWiring::key(session->directory())).fileName();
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
    closeCollection(session);
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu("&File");
    connect(file->addAction("&New Collection..."), &QAction::triggered, this,
            [this] { askNewCollection(); });
    connect(file->addAction("&Open Collection..."), &QAction::triggered, this,
            [this] { askOpenCollection(); });
    connect(file->addAction("&Close Collection"), &QAction::triggered, this,
            [this] { closeCurrentCollection(); });
    file->addSeparator();
    QAction* exit = file->addAction("E&xit");
    connect(exit, &QAction::triggered, this, &QWidget::close);
    menuBar()->addMenu("&Edit");
    menuBar()->addMenu("&View");
    menuBar()->addMenu("&Request")->addAction(sendAction_);
    tree_->addCollectionActions(menuBar()->addMenu("&Collection"));
    menuBar()->addMenu("E&nvironment");
    menuBar()->addMenu("&Tools");
    QMenu* help = menuBar()->addMenu("&Help");
    QAction* about = help->addAction("&About");
    connect(about, &QAction::triggered, this, [this] {
        QMessageBox::about(this, "About Millenium Requester",
                           "Millenium Requester\nA desktop HTTP client.");
    });
}

} // namespace mr::ui
