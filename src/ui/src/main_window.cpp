#include "mr/ui/main_window.h"

#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>

namespace mr::ui {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("Millenium Requester");
    resize(900, 650);

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(new QWidget); // collection tree goes here
    tabs_ = new RequestTabs;
    splitter->addWidget(tabs_);
    splitter->setStretchFactor(1, 1);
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
    offlineLabel_ = new QLabel("Offline");
    offlineLabel_->setObjectName("offlineLabel");
    statusBar()->addWidget(statusMessage_, 1);
    statusBar()->addPermanentWidget(offlineLabel_);

    connect(tabs_, &RequestTabs::statusMessage, statusMessage_, &QLabel::setText);
    connect(tabs_, &RequestTabs::busyChanged, this, [this] { updateSendAction(); });
    connect(tabs_, &RequestTabs::currentEditorChanged, this, [this](RequestEditor* editor) {
        updateSendAction();
        statusMessage_->setText(editor != nullptr ? editor->statusText() : "Ready");
    });
}

MainWindow::~MainWindow() = default;

void MainWindow::updateSendAction() {
    const RequestEditor* editor = tabs_->currentEditor();
    sendAction_->setText(editor != nullptr && editor->isBusy() ? "&Cancel" : "&Send");
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu("&File");
    QAction* exit = file->addAction("E&xit");
    connect(exit, &QAction::triggered, qApp, &QApplication::quit);
    menuBar()->addMenu("&Edit");
    menuBar()->addMenu("&View");
    menuBar()->addMenu("&Request")->addAction(sendAction_);
    menuBar()->addMenu("&Collection");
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
