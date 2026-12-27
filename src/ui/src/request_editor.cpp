#include "mr/ui/request_editor.h"

#include "auth_editor.h"
#include "body_tab.h"
#include "field_table.h"
#include "manual_window.h"
#include "mr/core/cookies.h"
#include "mr/core/curl_export.h"
#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/core/model.h"
#include "mr/core/url.h"
#include "mr/core/variables.h"
#include "mr/http/client.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/response_view.h"
#include "options_editor.h"
#include "params_tab.h"
#include "script_examples.h"
#include "send_pipeline.h"
#include "send_prepare.h"
#include "token_broker.h"
#include "variable_completer.h"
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
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
    const VariableLister lister = [this] {
        return lister_ ? lister_() : std::vector<core::NamedVariable>();
    };
    new VariableCompleter(urlEdit_, lister);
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
    preScriptEditor_ = new CodeEditor;
    preScriptEditor_->setObjectName("preScriptEditor");
    preScriptEditor_->setLanguage("JavaScript");
    QWidget* prePage = detail::scriptEditorPage(preScriptEditor_, detail::ScriptKind::PreRequest);
    prePage->setObjectName("preScriptPage");
    tabs->addTab(prePage, "Pre-request Script");
    testScriptEditor_ = new CodeEditor;
    testScriptEditor_->setObjectName("testScriptEditor");
    testScriptEditor_->setLanguage("JavaScript");
    QWidget* testPage = detail::scriptEditorPage(testScriptEditor_, detail::ScriptKind::Test);
    testPage->setObjectName("testScriptPage");
    tabs->addTab(testPage, "Tests");
    setHelpTopic(preScriptEditor_, QStringLiteral("06-scripting-tutorial.md"));
    setHelpTopic(testScriptEditor_, QStringLiteral("06-scripting-tutorial.md"));
    setHelpTopic(prePage, QStringLiteral("06-scripting-tutorial.md")); // the Insert example button
    setHelpTopic(testPage, QStringLiteral("06-scripting-tutorial.md"));
    requestTabs_ = tabs;
    connect(preScriptEditor_, &QPlainTextEdit::textChanged, this,
            [this] { onScriptTextChanged(preScriptEditor_); });
    connect(testScriptEditor_, &QPlainTextEdit::textChanged, this,
            [this] { onScriptTextChanged(testScriptEditor_); });
    headersTable_->setWarnNamelessRows(true);

    bodyTab_->setVariableSupport(lookup, lister);
    paramsTable_->setVariableSupport(lookup, lister);
    headersTable_->setVariableSupport(lookup, lister);
    authEditor_->setVariableSupport(lookup, lister);
    optionsEditor_->setVariableSupport(lookup, lister);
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
    : QWidget(parent), controller_(new RequestController(this)),
      ownTokens_(detail::makeTokenBroker({})) {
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
        sentForHistory_ = true;
        setBusy(true);
        responseView_->clear();
        consoleLines_.clear();
        testResults_.clear();
        variablesProblem_.clear();
    });
    connect(controller_, &RequestController::testsFinished, this,
            [this](std::vector<scripting::TestResult> results) {
                testResults_ = std::move(results);
                responseView_->showTests(testResults_);
            });
    connect(controller_, &RequestController::consoleOutput, this,
            [this](std::vector<scripting::ConsoleLine> lines) {
                consoleLines_ = std::move(lines);
                responseView_->showConsole(consoleLines_);
                // A failed save of the variables a script set must not vanish behind "Ready".
                for (const scripting::ConsoleLine& line : consoleLines_) {
                    if (line.origin == "Variables" && line.level == scripting::LogLevel::Error) {
                        variablesProblem_ = QString::fromStdString(line.text);
                    }
                }
            });
    connect(responseView_, &ResponseView::statusMessage, this, &RequestEditor::emitStatus);
    connect(controller_, &RequestController::cookiesReceived, this,
            [this](const std::vector<core::Cookie>& cookies) {
                if (storeCookies_) {
                    storeCookies_(cookies);
                }
            });
    connect(controller_, &RequestController::tokenNoted, this,
            [this](const QString& note) { tokenNote_ = note; });
    connect(controller_, &RequestController::finished, this, &RequestEditor::showResponse);
    connect(controller_, &RequestController::finished, this,
            [this](const core::Response& response) { recordEnd(response, {}); });
    connect(controller_, &RequestController::failed, this, &RequestEditor::showFailure);
    connect(controller_, &RequestController::failed, this,
            [this](const QString& message) { recordEnd(std::nullopt, message.toStdString()); });
    updateTokenSupport();
}

RequestEditor::~RequestEditor() = default;

bool RequestEditor::isBusy() const { return controller_->isBusy(); }

void RequestEditor::onScriptTextChanged(const CodeEditor* editor) {
    QString& last = editor == preScriptEditor_ ? lastPre_ : lastTest_;
    const QString text = editor->toPlainText();
    if (text != last) { // re-highlighting also fires textChanged; only a text change is an edit
        last = text;
        markEdited();
    }
}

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
    preScriptEditor_->setContent(QString::fromStdString(item.preRequestScript));
    testScriptEditor_->setContent(QString::fromStdString(item.testScript));
    loadedPre_ = lastPre_ = preScriptEditor_->toPlainText();
    loadedTest_ = lastTest_ = testScriptEditor_->toPlainText();
    responseView_->clear();
    loading_ = false;
}

void RequestEditor::setIdentity(const std::string& slug, const std::string& name) {
    item_.slug = slug;
    item_.name = name;
}

void RequestEditor::setInheritedSettings(const InheritedSettings& inherited) {
    itemOwner_ = inherited.itemOwner;
    authEditor_->setInherited(inherited);
    optionsEditor_->setInherited(inherited);
    updateTokenSupport();
}

void RequestEditor::updateTokenSupport() {
    TokenSupport support;
    support.broker = currentSendContext().tokens;
    support.owner = itemOwner_;
    support.ownerLabel = "request";
    support.environment = [this] { return currentSendContext().environmentSlug; };
    support.scopes = [this] { return core::toScopes(currentSendContext().scopeValues); };
    support.secretNames = [this] { return currentSendContext().secretNames; };
    support.options = [this] {
        const SendContext context = currentSendContext();
        core::FunctionContext functions;
        functions.folderNames = context.folderNames;
        functions.now = std::chrono::system_clock::now();
        return detail::tokenRequestOptions(context.options, core::toScopes(context.scopeValues),
                                           context.collectionDir, &functions);
    };
    authEditor_->setTokenSupport(std::move(support));
}

void RequestEditor::setVariableDescriber(
    std::function<std::optional<core::VariableSource>(std::string_view)> describer) {
    describer_ = std::move(describer);
    refreshVariables();
}

void RequestEditor::setVariableLister(std::function<std::vector<core::NamedVariable>()> lister) {
    lister_ = std::move(lister);
}

void RequestEditor::refreshVariables() {
    urlVariables_->refresh();
    paramsTable_->refreshVariables();
    headersTable_->refreshVariables();
    bodyTab_->refreshVariables();
    authEditor_->refreshVariables();
    optionsEditor_->refreshVariables();
}

void RequestEditor::setSendContextProvider(std::function<SendContext()> provider) {
    sendContext_ = std::move(provider);
    updateTokenSupport();
}

core::RequestItem RequestEditor::item() const {
    core::RequestItem result = item_;
    result.request = currentRequest();
    // The stored bytes stay unless the user really edited the text.
    const QString pre = preScriptEditor_->toPlainText();
    const QString test = testScriptEditor_->toPlainText();
    if (pre != loadedPre_) {
        result.preRequestScript = pre.toStdString();
    }
    if (test != loadedTest_) {
        result.testScript = test.toStdString();
    }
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
    SendContext context = sendContext_ ? sendContext_() : detail::ownSendContext(currentRequest());
    if (context.tokens == nullptr) {
        context.tokens = ownTokens_; // what Get New Access Token kept is what Send uses
    }
    return context;
}

void RequestEditor::sendOrCancel() {
    if (controller_->isBusy()) {
        emitStatus("Cancelling…");
        controller_->cancel();
        return;
    }
    const SendContext context = currentSendContext();
    storeCookies_ = context.storeCookies; // the jar is fixed now, whatever happens meanwhile
    recordHistory_ = context.recordHistory;
    pending_ = {};
    pending_.sentAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    pending_.request = currentRequest(); // as typed: variables stay unresolved
    tokenNote_.clear();
    controller_->send(currentRequest(), context);
}

void RequestEditor::recordEnd(std::optional<core::Response> response, const std::string& error) {
    // A send refused before it went out (unresolved variable, missing secret, pre-request script
    // error, cancelled during the scripts) is not history.
    const bool started = std::exchange(sentForHistory_, false);
    if (!started || !controller_->lastWasSent()) {
        pending_ = {};
        return;
    }
    if (!recordHistory_) {
        return;
    }
    core::HistoryEntry entry = std::move(pending_);
    pending_ = {};
    entry.response = std::move(response);
    entry.error = error;
    recordHistory_(std::move(entry));
}

void RequestEditor::showHistoryEntry(const core::RequestItem& item,
                                     const std::optional<core::Response>& response,
                                     const std::string& error, bool bodyTruncated) {
    setItem(item);
    if (response) {
        responseView_->showResponse(*response);
        emitStatus(bodyTruncated ? "From history; the body was cut to 1 MB" : "From history");
    } else {
        const QString message = QString::fromStdString(error.empty() ? "No response" : error);
        responseView_->showError(message);
        emitStatus("From history: " + message);
    }
}

void RequestEditor::setBusy(bool busy) {
    sendButton_->setText(busy ? "Cancel" : "Send");
    if (busy) {
        emitStatus("Sending…");
    } else {
        emitStatus(variablesProblem_.isEmpty() ? QString("Ready") : variablesProblem_);
    }
    emit busyChanged(busy);
}

void RequestEditor::showResponse(const core::Response& response) {
    setBusy(false);
    responseView_->showResponse(response);
    responseView_->showTokenNote(tokenNote_);
}

void RequestEditor::showFailure(const QString& message) {
    setBusy(false);
    emitStatus(variablesProblem_.isEmpty() ? message : message + " — " + variablesProblem_);
    responseView_->showError(message);
    responseView_->showTokenNote(tokenNote_);
}

void RequestEditor::copyAsCurl() {
    // The same preparation as Send, minus the refusal on unresolved variables: they stay as
    // `{{name}}` in the command. Scripts never run here: the values are those stored and current.
    const SendContext context = currentSendContext();
    const core::VariableScopes scopes = core::toScopes(context.scopeValues);
    detail::PreparedRequest prepared = detail::prepareRequest(
        currentRequest(), scopes, context.auth, context.options, context.collectionDir);
    // OAuth 2.0: a valid stored token only; Copy as curl never fetches or refreshes.
    bool withoutToken = false;
    {
        detail::PipelineInput owner;
        owner.tokens = context.tokens != nullptr ? context.tokens : detail::makeTokenBroker({});
        owner.authOwner = context.authOwner;
        owner.authOwnerLabel = context.authOwnerLabel;
        owner.environmentSlug = context.environmentSlug;
        owner.secretNames = context.secretNames;
        const http::CancelToken never;
        const detail::OAuth2Step step =
            detail::oauth2Step(prepared.request, context.auth, scopes, owner,
                               detail::toSendOptions(prepared.options), false, never);
        withoutToken = step.applies && !step.accessToken;
        if (step.accessToken && !detail::addBearer(prepared.request, *step.accessToken)) {
            // A line break in the token: the header filter below leaves it out and says so.
            prepared.request.headers.push_back(
                {.name = "Authorization", .value = "Bearer " + *step.accessToken, .enabled = true});
        }
    }
    prepared.request.options = prepared.options;
    // A line break in a header would add another header when the command runs: leave it out.
    std::vector<std::string> leftOut;
    std::erase_if(prepared.request.headers, [&leftOut](const core::Header& header) {
        const auto bad = [](const std::string& text) {
            return text.find_first_of(std::string("\r\n\0", 3)) != std::string::npos;
        };
        const bool drop = header.enabled && (bad(header.name) || bad(header.value));
        if (drop) {
            leftOut.push_back(header.name);
        }
        return drop;
    });
    detail::addJarCookies(prepared.request, context.cookies, QDateTime::currentSecsSinceEpoch());
    // What Send does when an option is unset, so the command behaves like the app.
    prepared.request.options.followRedirects = prepared.options.followRedirects.value_or(true);
    prepared.request.options.verifyTls = prepared.options.verifyTls.value_or(true);
    prepared.request.options.timeoutMs =
        prepared.options.timeoutMs.value_or(detail::kDefaultTimeoutMs);
    QGuiApplication::clipboard()->setText(QString::fromStdString(core::toCurl(prepared.request)));
    QString message = withoutToken ? QString("No valid access token; copied without Authorization")
                                   : QString("Copied as curl");
    if (!prepared.unresolved.empty()) {
        QStringList names;
        for (const std::string& name : prepared.unresolved) {
            names << QString::fromStdString(name);
        }
        message += " (unresolved: " + names.join(", ") + ")";
    }
    if (!leftOut.empty()) {
        message += " — Header \"" + detail::shownHeaderName(leftOut.front()) +
                   "\" contains a line break; left out";
    }
    if (core::curlLeavesOutBody(prepared.request)) {
        message += " — HEAD sends no body; body left out";
    }
    emitStatus(message);
}

} // namespace mr::ui
