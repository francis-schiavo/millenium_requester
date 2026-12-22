/// @file
/// One request: method, URL, headers, body and the response viewer, with its own controller.
#pragma once

#include "mr/core/collection.h"
#include "mr/ui/request_controller.h"

#include <QString>
#include <QWidget>
#include <functional>
#include <string>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QTableWidget;

namespace mr::ui {

class CodeEditor;
class RequestController;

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

    /// The stored item with its request fields read back from the widgets; name, slug, scripts
    /// and the body content type are carried through unchanged. Normalisations: method and URL
    /// are trimmed, header names are trimmed and headers with an empty name are dropped.
    [[nodiscard]] core::RequestItem item() const;

    /// Sets the function asked, at each send, for the inherited auth and options and the
    /// collection folder; without one (scratch tabs) nothing is inherited.
    void setSendContextProvider(std::function<SendContext()> provider);

    /// Sends the request, or cancels it when one is in flight.
    void sendOrCancel();

    /// The last status message emitted ("Ready" initially).
    [[nodiscard]] QString statusText() const { return status_; }

    /// True while a request is in flight.
    [[nodiscard]] bool isBusy() const;

  signals:
    /// The user changed the method, URL, headers, body kind or body text.
    void edited();
    /// A request started (`true`) or ended (`false`).
    void busyChanged(bool busy);
    /// A short status for the status bar ("Sending…", "Ready", an error message).
    void statusMessage(QString message);

  private:
    QWidget* buildRequestPane();
    QWidget* buildResponsePane();
    [[nodiscard]] core::Request currentRequest() const;
    void setBusy(bool busy);
    void showResponse(const core::Response& response);
    void showFailure(const QString& message);
    void showError(const QString& message);
    void markEdited();
    void markBodyEdited();
    void emitStatus(const QString& message);
    void fillHeaders(const std::vector<core::Header>& headers);

    core::RequestItem item_;
    bool loading_ = false;
    QString lastBody_;
    QString status_ = "Ready";
    RequestController* controller_;
    std::function<SendContext()> sendContext_;
    QComboBox* methodCombo_ = nullptr;
    QLineEdit* urlEdit_ = nullptr;
    QPushButton* sendButton_ = nullptr;
    QTableWidget* headersTable_ = nullptr;
    QRadioButton* bodyKindNone_ = nullptr;
    QRadioButton* bodyKindJson_ = nullptr;
    QRadioButton* bodyKindRaw_ = nullptr;
    CodeEditor* bodyEditor_ = nullptr;
    CodeEditor* responseEditor_ = nullptr;
    QTableWidget* responseHeadersTable_ = nullptr;
    QLabel* statusLabel_ = nullptr;
};

} // namespace mr::ui
