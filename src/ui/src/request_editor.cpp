#include "mr/ui/request_editor.h"

#include "auth_editor.h"
#include "body_tab.h"
#include "field_table.h"
#include "mr/core/cookies.h"
#include "mr/core/curl_export.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/response_view.h"
#include "options_editor.h"
#include "params_tab.h"
#include "send_prepare.h"
#include "variable_highlight.h"

#include <QButtonGroup>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QGuiApplication>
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
    const VariableLookup lookup = [this](std::string_view name) {
        return describer_ ? describer_(name) : std::optional<core::VariableSource>();
    };
    urlVariables_ = new UrlVariableHighlighter(urlEdit_, lookup);
    urlVariables_->setObjectName("urlVariables");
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

    bodyTab_->setVariableLookup(lookup);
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

RequestEditor::RequestEditor(QWidget* parent)
    : QWidget(parent), controller_(new RequestController(this)) {
    item_.name = "Untitled";
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->addWidget(buildRequestPane());
    responseView_ = new ResponseView;
    responseView_->setObjectName("responseView");
    splitter->addWidget(responseView_);
    layout->addWidget(splitter);
    updateHeadersTitle();

    connect(sendButton_, &QPushButton::clicked, this, &RequestEditor::sendOrCancel);
    connect(controller_, &RequestController::started, this, [this] {
        setBusy(true);
        responseView_->clear();
    });
    connect(responseView_, &ResponseView::statusMessage, this, &RequestEditor::emitStatus);
    connect(controller_, &RequestController::cookiesReceived, this,
            [this](const std::vector<core::Cookie>& cookies) {
                if (storeCookies_) {
                    storeCookies_(cookies);
                }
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
    responseView_->clear();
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

void RequestEditor::setVariableDescriber(
    std::function<std::optional<core::VariableSource>(std::string_view)> describer) {
    describer_ = std::move(describer);
    refreshVariables();
}

void RequestEditor::refreshVariables() {
    urlVariables_->refresh();
    bodyTab_->refreshVariables();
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

SendContext RequestEditor::currentSendContext() const {
    return sendContext_ ? sendContext_() : detail::ownSendContext(currentRequest());
}

void RequestEditor::sendOrCancel() {
    if (controller_->isBusy()) {
        emitStatus("Cancelling…");
        controller_->cancel();
        return;
    }
    const SendContext context = currentSendContext();
    storeCookies_ = context.storeCookies; // the jar is fixed now, whatever happens meanwhile
    controller_->send(currentRequest(), context.scopes, context.auth, context.options,
                      context.collectionDir, context.secretNames, context.cookies);
}

void RequestEditor::setBusy(bool busy) {
    sendButton_->setText(busy ? "Cancel" : "Send");
    emitStatus(busy ? "Sending…" : "Ready");
    emit busyChanged(busy);
}

void RequestEditor::showResponse(const core::Response& response) {
    setBusy(false);
    responseView_->showResponse(response);
}

void RequestEditor::showFailure(const QString& message) {
    setBusy(false);
    emitStatus(message);
    responseView_->showError(message);
}

void RequestEditor::copyAsCurl() {
    // The same preparation as Send, minus the refusal on unresolved variables: they stay as
    // `{{name}}` in the command.
    const SendContext context = currentSendContext();
    detail::PreparedRequest prepared = detail::prepareRequest(
        currentRequest(), context.scopes, context.auth, context.options, context.collectionDir);
    prepared.request.options = prepared.options;
    // The jar's cookies for this URL, unless the request sets its own Cookie header. The URL
    // after redirects is not known, so cookies for redirect targets are not included.
    const bool ownCookie = std::ranges::any_of(prepared.request.headers, [](const core::Header& h) {
        return h.enabled &&
               QString::fromStdString(h.name).trimmed().compare("Cookie", Qt::CaseInsensitive) == 0;
    });
    if (!ownCookie) {
        const std::string cookie = core::cookieHeaderFor(prepared.request.url, context.cookies,
                                                         QDateTime::currentSecsSinceEpoch());
        if (!cookie.empty()) {
            prepared.request.headers.push_back({"Cookie", cookie, true});
        }
    }
    // What Send does when an option is unset, so the command behaves like the app.
    prepared.request.options.followRedirects = prepared.options.followRedirects.value_or(true);
    prepared.request.options.verifyTls = prepared.options.verifyTls.value_or(true);
    QGuiApplication::clipboard()->setText(QString::fromStdString(core::toCurl(prepared.request)));
    QString message = "Copied as curl";
    if (!prepared.unresolved.empty()) {
        QStringList names;
        for (const std::string& name : prepared.unresolved) {
            names << QString::fromStdString(name);
        }
        message += " (unresolved: " + names.join(", ") + ")";
    }
    emitStatus(message);
}

} // namespace mr::ui
