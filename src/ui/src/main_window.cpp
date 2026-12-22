#include "mr/ui/main_window.h"

#include "mr/core/json_format.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/request_controller.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSplitter>
#include <QStatusBar>
#include <QStringDecoder>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolBar>
#include <QVBoxLayout>
#include <algorithm>
#include <string>

namespace mr::ui {

namespace {

constexpr int kInitialHeaderRows = 6;

QString formatSize(std::size_t bytes) {
    constexpr double kKb = 1024.0;
    const auto size = static_cast<double>(bytes);
    if (size < kKb) {
        return QString::number(bytes) + " B";
    }
    if (size < kKb * kKb) {
        return QString::number(size / kKb, 'f', 1) + " KB";
    }
    return QString::number(size / (kKb * kKb), 'f', 1) + " MB";
}

bool isBinary(const QByteArray& bytes) {
    if (bytes.contains('\0')) {
        return true;
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString decoded = decoder.decode(bytes);
    return decoder.hasError();
}

bool isJsonContentType(const core::Response& response) {
    return std::ranges::any_of(response.headers, [](const core::Header& header) {
        return QString::fromStdString(header.name).compare("content-type", Qt::CaseInsensitive) ==
                   0 &&
               QString::fromStdString(header.value).contains("json", Qt::CaseInsensitive);
    });
}

/// Text shown in the response editor for `response`, and whether it is JSON worth highlighting.
struct BodyDisplay {
    QString text;
    bool json = false;
};

BodyDisplay displayBody(const core::Response& response) {
    const QByteArray bytes(response.body.data(), static_cast<qsizetype>(response.body.size()));
    if (isBinary(bytes)) {
        return {.text = QString("Binary body, %1 bytes").arg(bytes.size()), .json = false};
    }
    if (isJsonContentType(response)) {
        if (auto pretty = core::prettyPrintJson(response.body)) {
            return {.text = QString::fromStdString(*pretty), .json = true};
        }
        return {.text = QString::fromUtf8(bytes), .json = true};
    }
    return {.text = QString::fromUtf8(bytes), .json = false};
}

void fillHeaderTable(QTableWidget* table, const std::vector<core::Header>& headers) {
    table->setRowCount(static_cast<int>(headers.size()));
    int row = 0;
    for (const core::Header& header : headers) {
        table->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(header.name)));
        table->setItem(row, 1, new QTableWidgetItem(QString::fromStdString(header.value)));
        ++row;
    }
}

QTableWidget* makeHeaderTable(const QString& objectName) {
    auto* table = new QTableWidget(0, 2);
    table->setObjectName(objectName);
    table->setHorizontalHeaderLabels({"Name", "Value"});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    return table;
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent), controller_(new RequestController(this)) {
    setWindowTitle("Millenium Requester");
    resize(900, 650);

    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->addWidget(buildRequestPane());
    splitter->addWidget(buildResponsePane());
    setCentralWidget(splitter);

    sendAction_ = new QAction("&Send", this);
    sendAction_->setShortcut(QKeySequence("Ctrl+Return"));
    connect(sendAction_, &QAction::triggered, this, &MainWindow::sendOrCancel);
    buildMenus();
    addToolBar("Main")->addAction(sendAction_);

    statusMessage_ = new QLabel("Ready");
    statusMessage_->setObjectName("statusMessage");
    offlineLabel_ = new QLabel("Offline");
    offlineLabel_->setObjectName("offlineLabel");
    statusBar()->addWidget(statusMessage_, 1);
    statusBar()->addPermanentWidget(offlineLabel_);

    connect(sendButton_, &QPushButton::clicked, this, &MainWindow::sendOrCancel);
    connect(controller_, &RequestController::started, this, [this] {
        setBusy(true);
        statusLabel_->clear();
        responseEditor_->setContent({});
    });
    connect(controller_, &RequestController::finished, this, &MainWindow::showResponse);
    connect(controller_, &RequestController::failed, this, &MainWindow::showFailure);
}

MainWindow::~MainWindow() = default;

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

QWidget* MainWindow::buildRequestPane() {
    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);

    auto* row = new QHBoxLayout;
    methodCombo_ = new QComboBox;
    methodCombo_->setObjectName("methodCombo");
    methodCombo_->setEditable(true);
    methodCombo_->addItems({"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"});
    urlEdit_ = new QLineEdit;
    urlEdit_->setObjectName("urlEdit");
    urlEdit_->setPlaceholderText("https://example.com/path");
    sendButton_ = new QPushButton("Send");
    sendButton_->setObjectName("sendButton");
    row->addWidget(methodCombo_);
    row->addWidget(urlEdit_, 1);
    row->addWidget(sendButton_);
    layout->addLayout(row);
    connect(urlEdit_, &QLineEdit::returnPressed, this, &MainWindow::sendOrCancel);

    auto* tabs = new QTabWidget;
    tabs->setObjectName("requestTabs");

    headersTable_ = makeHeaderTable("headersTable");
    headersTable_->setRowCount(kInitialHeaderRows);
    for (int r = 0; r < kInitialHeaderRows; ++r) {
        auto* name = new QTableWidgetItem;
        name->setFlags(name->flags() | Qt::ItemIsUserCheckable);
        name->setCheckState(Qt::Checked);
        headersTable_->setItem(r, 0, name);
        headersTable_->setItem(r, 1, new QTableWidgetItem);
    }
    tabs->addTab(headersTable_, "Headers");

    auto* bodyPage = new QWidget;
    auto* bodyLayout = new QVBoxLayout(bodyPage);
    auto* kinds = new QHBoxLayout;
    bodyKindNone_ = new QRadioButton("None");
    bodyKindNone_->setObjectName("bodyKindNone");
    bodyKindJson_ = new QRadioButton("JSON");
    bodyKindJson_->setObjectName("bodyKindJson");
    bodyKindRaw_ = new QRadioButton("Raw");
    bodyKindRaw_->setObjectName("bodyKindRaw");
    bodyKindNone_->setChecked(true);
    for (QRadioButton* button : {bodyKindNone_, bodyKindJson_, bodyKindRaw_}) {
        kinds->addWidget(button);
    }
    kinds->addStretch(1);
    bodyEditor_ = new CodeEditor;
    bodyEditor_->setObjectName("bodyEditor");
    bodyLayout->addLayout(kinds);
    bodyLayout->addWidget(bodyEditor_, 1);
    connect(bodyKindJson_, &QRadioButton::toggled, this, [this](bool on) {
        bodyEditor_->setLanguage(on ? "JSON" : "");
        bodyEditor_->setContent(bodyEditor_->toPlainText());
    });
    tabs->addTab(bodyPage, "Body");

    layout->addWidget(tabs, 1);
    return pane;
}

QWidget* MainWindow::buildResponsePane() {
    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);
    statusLabel_ = new QLabel;
    statusLabel_->setObjectName("statusLabel");
    statusLabel_->setTextFormat(Qt::RichText);
    layout->addWidget(statusLabel_);

    auto* tabs = new QTabWidget;
    tabs->setObjectName("responseTabs");
    responseEditor_ = new CodeEditor;
    responseEditor_->setObjectName("responseEditor");
    responseEditor_->setReadOnly(true);
    tabs->addTab(responseEditor_, "Response");
    responseHeadersTable_ = makeHeaderTable("responseHeadersTable");
    responseHeadersTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tabs->addTab(responseHeadersTable_, "Headers");
    layout->addWidget(tabs, 1);
    return pane;
}

core::Request MainWindow::currentRequest() const {
    core::Request request;
    request.method = methodCombo_->currentText().trimmed().toStdString();
    request.url = urlEdit_->text().trimmed().toStdString();
    for (int r = 0; r < headersTable_->rowCount(); ++r) {
        const QTableWidgetItem* name = headersTable_->item(r, 0);
        const QTableWidgetItem* value = headersTable_->item(r, 1);
        if (name == nullptr || name->text().trimmed().isEmpty()) {
            continue;
        }
        request.headers.push_back({name->text().trimmed().toStdString(),
                                   value != nullptr ? value->text().toStdString() : std::string{},
                                   name->checkState() == Qt::Checked});
    }
    if (bodyKindJson_->isChecked()) {
        request.body.kind = core::BodyKind::Json;
    } else if (bodyKindRaw_->isChecked()) {
        request.body.kind = core::BodyKind::Raw;
    }
    if (request.body.kind != core::BodyKind::None) {
        request.body.text = bodyEditor_->toPlainText().toStdString();
    }
    return request;
}

void MainWindow::sendOrCancel() {
    if (controller_->isBusy()) {
        controller_->cancel();
        return;
    }
    controller_->send(currentRequest(), core::VariableScopes{});
}

void MainWindow::setBusy(bool busy) {
    sendButton_->setText(busy ? "Cancel" : "Send");
    sendAction_->setText(busy ? "&Cancel" : "&Send");
    statusMessage_->setText(busy ? "Sending…" : "Ready");
}

void MainWindow::showResponse(const core::Response& response) {
    setBusy(false);
    const bool ok = response.status >= 200 && response.status < 300;
    const bool bad = response.status >= 400;
    const QString colour = ok ? "#006400" : (bad ? "#a31515" : "#000000");
    const long long millis =
        std::chrono::duration_cast<std::chrono::milliseconds>(response.timings.total).count();
    statusLabel_->setText(
        QString("<span style=\"white-space:pre\"><span style=\"color:%1\">Status: %2 %3</span>"
                "   Time: %4 ms   Size: %5</span>")
            .arg(colour)
            .arg(response.status)
            .arg(QString::fromStdString(response.reason).toHtmlEscaped())
            .arg(millis)
            .arg(formatSize(response.body.size())));

    const BodyDisplay display = displayBody(response);
    responseEditor_->setLanguage(display.json ? "JSON" : "");
    responseEditor_->setContent(display.text);
    fillHeaderTable(responseHeadersTable_, response.headers);
}

void MainWindow::showFailure(const QString& message) {
    setBusy(false);
    statusMessage_->setText(message);
    showError(message);
}

void MainWindow::showError(const QString& message) {
    statusLabel_->clear();
    responseEditor_->setLanguage("");
    responseEditor_->setContent(message);
    responseHeadersTable_->setRowCount(0);
}

} // namespace mr::ui
