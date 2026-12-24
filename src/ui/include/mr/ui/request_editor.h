/// @file
/// One request: method, URL, headers, body and the response viewer, with its own controller.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/ui/request_controller.h"

#include <QString>
#include <QWidget>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;

namespace mr::ui {

class AuthEditor;
class BodyTab;
class CodeEditor;
class FieldTable;
struct InheritedSettings;
class OptionsEditor;
class RequestController;
class ResponseView;
class UrlVariableHighlighter;

/// Editor and response viewer for a single request. Hosted by `RequestTabs`.
class RequestEditor : public QWidget {
    Q_OBJECT
  public:
    /// Builds an editor holding an empty "Untitled" GET request.
    explicit RequestEditor(QWidget* parent = nullptr);

    /// Cancels a request in flight (the controller's destructor) and waits for its worker.
    ~RequestEditor() override;

    /// Replaces the edited request and clears the response. Does not emit `edited`.
    void setItem(const core::RequestItem& item);

    /// Changes the stored slug and name (after a rename) without touching the widgets or the
    /// response. Does not emit `edited`.
    void setIdentity(const std::string& slug, const std::string& name);

    /// The stored item with its request fields read back from the widgets; name and slug
    /// are carried through unchanged; the scripts are those of the Pre-request Script and Tests
    /// tabs. Normalisations: method and URL are
    /// trimmed, header names are trimmed and headers with an empty name are dropped; form and
    /// multipart rows without a name are dropped. Disabled params live only in the open editor.
    [[nodiscard]] core::RequestItem item() const;

    /// Tells the Auth and Options tabs what the request inherits and from where (shown as "Using
    /// ... from ..." and as the greyed defaults). Does not emit `edited`.
    void setInheritedSettings(const InheritedSettings& inherited);

    /// Sets the function asked, at each send, for the inherited auth and options and the
    /// collection folder; without one (scratch tabs) nothing is inherited and the request's own
    /// auth and options are used.
    void setSendContextProvider(std::function<SendContext()> provider);

    /// Sets the function that says what a `{{name}}` resolves to (scope, value, secret); without
    /// one every placeholder counts as undefined. Recolours the placeholders; does not emit
    /// `edited`.
    void setVariableDescriber(
        std::function<std::optional<core::VariableSource>(std::string_view)> describer);

    /// Sets the function that lists the variables in scope (secrets without their value) for the
    /// `{{` completion popup of the URL and the body; without one the popup says no variable is
    /// defined. Called each time a popup opens.
    void setVariableLister(std::function<std::vector<core::NamedVariable>()> lister);

    /// Recolours the placeholders of the URL and the body now (the environment, the globals or the
    /// variables changed). Does not emit `edited`.
    void refreshVariables();

    /// Sends the request, or cancels it when one is in flight.
    void sendOrCancel();

    /// Puts the request as a `curl` command on the clipboard. It is prepared exactly as Send does
    /// it (inherited auth and options, variables, file paths) except that scripts never run;
    /// variables that cannot be resolved
    /// stay as `{{name}}` and are named in the status message. The command uses the same defaults
    /// as Send (redirects followed, TLS verified). The client key's passphrase is not exported:
    /// curl would ask for it (`--pass`) and it is a secret.
    void copyAsCurl();

    /// Shows a request and what came back for it, as stored in the history: the request replaces
    /// the edited one (no `edited`), the response (or the error message when there is none) fills
    /// the response view. A body cut for the history says so on the status line. Does not send.
    void showHistoryEntry(const core::RequestItem& item,
                          const std::optional<core::Response>& response, const std::string& error,
                          bool bodyTruncated);

    /// The last status message emitted ("Ready" initially).
    [[nodiscard]] QString statusText() const { return status_; }

    /// True while a request is in flight.
    [[nodiscard]] bool isBusy() const;

    /// The console lines of the scripts of the last send (empty until one ends, and cleared when
    /// the next starts).
    [[nodiscard]] const std::vector<scripting::ConsoleLine>& consoleLines() const {
        return consoleLines_;
    }

    /// The `test()` results of the last send (same lifetime as `consoleLines`).
    [[nodiscard]] const std::vector<scripting::TestResult>& testResults() const {
        return testResults_;
    }

  signals:
    /// The user changed the method, URL, params, headers or anything in the body.
    void edited();
    /// A request started (`true`) or ended (`false`).
    void busyChanged(bool busy);
    /// A short status for the status bar ("Sending…", "Ready", an error message).
    void statusMessage(QString message);

  private:
    QWidget* buildRequestPane();
    [[nodiscard]] core::Request currentRequest() const;
    [[nodiscard]] SendContext currentSendContext() const;
    void setBusy(bool busy);
    void showResponse(const core::Response& response);
    void showFailure(const QString& message);
    void recordEnd(std::optional<core::Response> response, const std::string& error);
    void markEdited();
    void onUrlEdited();
    void onParamsEdited();
    void updateHeadersTitle();
    void emitStatus(const QString& message);
    void fillHeaders(const std::vector<core::Header>& headers);
    /// Gives the Auth tab's token line the broker of the send context, the request's owner key
    /// and functions reading the send context (environment, variables, options) when used.
    void updateTokenSupport();

    core::RequestItem item_;
    bool loading_ = false;
    QString status_ = "Ready";
    RequestController* controller_;
    std::function<SendContext()> sendContext_;
    /// `core::ownerKey` of the request (from `setInheritedSettings`; `""` for a scratch tab).
    std::string itemOwner_;
    /// The tokens used when the send context has none (no provider): memory only.
    std::shared_ptr<detail::TokenBroker> ownTokens_;
    /// Where the cookies of the request in flight go (see `SendContext::storeCookies`).
    std::function<void(const std::vector<core::Cookie>&)> storeCookies_;
    /// Where the history entry of the request in flight goes, and what it was sent as.
    std::function<void(core::HistoryEntry)> recordHistory_;
    core::HistoryEntry pending_;
    std::vector<scripting::ConsoleLine> consoleLines_;
    std::vector<scripting::TestResult> testResults_;
    /// True from `started` until the request ends: only requests that were really sent count.
    bool sentForHistory_ = false;
    /// Why the variables a script set could not be saved (from the last send); shown instead of
    /// "Ready".
    QString variablesProblem_;
    /// The OAuth 2.0 note of the send in flight or last ended (`RequestController::tokenNoted`).
    QString tokenNote_;
    std::function<std::optional<core::VariableSource>(std::string_view)> describer_;
    std::function<std::vector<core::NamedVariable>()> lister_;
    UrlVariableHighlighter* urlVariables_ = nullptr;
    QComboBox* methodCombo_ = nullptr;
    QLineEdit* urlEdit_ = nullptr;
    QPushButton* sendButton_ = nullptr;
    QTabWidget* requestTabs_ = nullptr;
    FieldTable* paramsTable_ = nullptr;
    FieldTable* headersTable_ = nullptr;
    BodyTab* bodyTab_ = nullptr;
    AuthEditor* authEditor_ = nullptr;
    OptionsEditor* optionsEditor_ = nullptr;
    void onScriptTextChanged(const CodeEditor* editor);
    /// The text the script editors showed right after `setItem` (CRLF and anything that does not
    /// round-trip through QString is normalised there): while it is unchanged the stored script
    /// bytes are kept.
    QString loadedPre_;
    QString loadedTest_;
    /// The last text seen by `textChanged` (re-highlighting fires it too, format-only).
    QString lastPre_;
    QString lastTest_;
    CodeEditor* preScriptEditor_ = nullptr;
    CodeEditor* testScriptEditor_ = nullptr;
    ResponseView* responseView_ = nullptr;
};

} // namespace mr::ui
