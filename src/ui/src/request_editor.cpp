#include "mr/ui/request_editor.h"

#include "auth_editor.h"
#include "body_tab.h"
#include "field_table.h"
#include "mr/core/json_format.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/request_controller.h"
#include "options_editor.h"
#include "params_tab.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSplitter>
#include <QStringDecoder>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <string>

namespace mr::ui {

namespace {

constexpr int kHeadersTab = 1;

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

QWidget* RequestEditor::buildRequestPane() {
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
    connect(urlEdit_, &QLineEdit::returnPressed, this, &RequestEditor::sendOrCancel);
    connect(methodCombo_, &QComboBox::currentTextChanged, this, [this] { markEdited(); });
    connect(urlEdit_, &QLineEdit::textEdited, this, &RequestEditor::onUrlEdited);

    auto* tabs = new QTabWidget;
    tabs->setObjectName("requestPartTabs");

    paramsTable_ = makeParamsTable();
    tabs->addTab(paramsTable_, "Params");
    headersTable_ = new FieldTable({"Name", "Value"});
    headersTable_->setObjectName("headersTable");
    tabs->addTab(headersTable_, "Headers");
    bodyTab_ =
        new BodyTab([this] { return sendContext_ ? sendContext_().collectionDir : QString(); });
    bodyTab_->setObjectName("bodyTab");
    tabs->addTab(bodyTab_, "Body");
    authEditor_ = new AuthEditor;
    authEditor_->setObjectName("authTab");
    tabs->addTab(authEditor_, "Auth");
    optionsEditor_ = new OptionsEditor(
        [this] { return sendContext_ ? sendContext_().collectionDir : QString(); });
    optionsEditor_->setObjectName("optionsTab");
    tabs->addTab(optionsEditor_, "Options");
    requestTabs_ = tabs;
    headersTable_->setWarnNamelessRows(true);

    connect(paramsTable_, &FieldTable::changed, this, &RequestEditor::onParamsEdited);
    connect(headersTable_, &FieldTable::changed, this, [this] {
        updateHeadersTitle();
        markEdited();
    });
    connect(bodyTab_, &BodyTab::changed, this, [this] { markEdited(); });
    connect(authEditor_, &AuthEditor::changed, this, [this] { markEdited(); });
    connect(optionsEditor_, &OptionsEditor::changed, this, [this] { markEdited(); });
    connect(headersTable_, &FieldTable::nameHint, this, &RequestEditor::emitStatus);
    connect(bodyTab_, &BodyTab::hint, this, &RequestEditor::emitStatus);

    layout->addWidget(tabs, 1);
    return pane;
}

QWidget* RequestEditor::buildResponsePane() {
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

RequestEditor::RequestEditor(QWidget* parent)
    : QWidget(parent), controller_(new RequestController(this)) {
    item_.name = "Untitled";
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->addWidget(buildRequestPane());
    splitter->addWidget(buildResponsePane());
    layout->addWidget(splitter);
    updateHeadersTitle();

    connect(sendButton_, &QPushButton::clicked, this, &RequestEditor::sendOrCancel);
    connect(controller_, &RequestController::started, this, [this] {
        setBusy(true);
        statusLabel_->clear();
        responseEditor_->setContent({});
    });
    connect(controller_, &RequestController::finished, this, &RequestEditor::showResponse);
    connect(controller_, &RequestController::failed, this, &RequestEditor::showFailure);
}

RequestEditor::~RequestEditor() = default;

bool RequestEditor::isBusy() const { return controller_->isBusy(); }

void RequestEditor::emitStatus(const QString& message) {
    status_ = message;
    emit statusMessage(message);
}

void RequestEditor::markEdited() {
    if (!loading_) {
        emit edited();
    }
}

void RequestEditor::fillHeaders(const std::vector<core::Header>& headers) {
    std::vector<FieldTable::Row> rows;
    rows.reserve(headers.size());
    for (const core::Header& header : headers) {
        rows.push_back(
            {.enabled = header.enabled,
             .cells = {QString::fromStdString(header.name), QString::fromStdString(header.value)},
             .isFile = false});
    }
    headersTable_->setRows(rows);
    updateHeadersTitle();
}

void RequestEditor::updateHeadersTitle() {
    int count = 0;
    for (const FieldTable::Row& row : headersTable_->rows()) {
        if (row.enabled && !row.cells.at(0).trimmed().isEmpty()) {
            ++count;
        }
    }
    requestTabs_->setTabText(kHeadersTab, QString("Headers (%1)").arg(count));
}

void RequestEditor::onUrlEdited() {
    showParams(*paramsTable_, core::splitQuery(urlEdit_->text().toStdString()));
    markEdited();
}

void RequestEditor::onParamsEdited() {
    // Only a table edit rewrites the URL; editing the URL only refreshes the table.
    const int cursor = urlEdit_->cursorPosition();
    const QString url = QString::fromStdString(
        core::withQuery(urlEdit_->text().toStdString(), readParams(*paramsTable_)));
    if (url != urlEdit_->text()) {
        urlEdit_->setText(url);
        urlEdit_->setCursorPosition(std::min(cursor, static_cast<int>(url.size())));
    }
    markEdited();
}

void RequestEditor::setItem(const core::RequestItem& item) {
    loading_ = true;
    item_ = item;
    const core::Request& request = item.request;
    methodCombo_->setCurrentText(QString::fromStdString(request.method));
    urlEdit_->setText(QString::fromStdString(request.url));
    fillHeaders(request.headers);
    showParams(*paramsTable_, core::splitQuery(request.url));
    bodyTab_->setBody(request.body);
    authEditor_->setAuth(request.auth);
    optionsEditor_->setOptions(request.options);
    statusLabel_->clear();
    responseEditor_->setLanguage("");
    responseEditor_->setContent({});
    responseHeadersTable_->setRowCount(0);
    loading_ = false;
}

void RequestEditor::setIdentity(const std::string& slug, const std::string& name) {
    item_.slug = slug;
    item_.name = name;
}

void RequestEditor::setInheritedSettings(const InheritedSettings& inherited) {
    authEditor_->setInherited(inherited);
    optionsEditor_->setInherited(inherited);
}

void RequestEditor::setSendContextProvider(std::function<SendContext()> provider) {
    sendContext_ = std::move(provider);
}

core::RequestItem RequestEditor::item() const {
    core::RequestItem result = item_;
    result.request = currentRequest();
    return result;
}

core::Request RequestEditor::currentRequest() const {
    core::Request request;
    request.headers.clear();
    request.method = methodCombo_->currentText().trimmed().toStdString();
    request.url = urlEdit_->text().trimmed().toStdString();
    for (const FieldTable::Row& row : headersTable_->rows()) {
        const QString name = row.cells.at(0).trimmed();
        if (!name.isEmpty()) {
            request.headers.push_back(
                {name.toStdString(), row.cells.at(1).toStdString(), row.enabled});
        }
    }
    request.body = bodyTab_->body();
    request.auth = authEditor_->auth();
    request.options = optionsEditor_->options();
    return request;
}

void RequestEditor::sendOrCancel() {
    if (controller_->isBusy()) {
        emitStatus("Cancelling…");
        controller_->cancel();
        return;
    }
    const SendContext context = sendContext_ ? sendContext_() : SendContext{};
    controller_->send(currentRequest(), core::VariableScopes{}, context.auth, context.options,
                      context.collectionDir);
}

void RequestEditor::setBusy(bool busy) {
    sendButton_->setText(busy ? "Cancel" : "Send");
    emitStatus(busy ? "Sending…" : "Ready");
    emit busyChanged(busy);
}

void RequestEditor::showResponse(const core::Response& response) {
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

void RequestEditor::showFailure(const QString& message) {
    setBusy(false);
    emitStatus(message);
    showError(message);
}

void RequestEditor::showError(const QString& message) {
    statusLabel_->clear();
    responseEditor_->setLanguage("");
    responseEditor_->setContent(message);
    responseHeadersTable_->setRowCount(0);
}

} // namespace mr::ui
