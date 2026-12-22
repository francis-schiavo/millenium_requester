/// @file
/// The application's main window: request editor above, response viewer below.
#pragma once

#include "mr/core/model.h"

#include <QMainWindow>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QTableWidget;
class QTabWidget;

namespace mr::ui {

class CodeEditor;
class RequestController;

/// Single-request window: method, URL, headers and body on top, the response below.
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    /// Builds the window with all widgets, menus and the toolbar.
    explicit MainWindow(QWidget* parent = nullptr);

    /// Cancels any request in flight.
    ~MainWindow() override;

  private:
    void buildMenus();
    QWidget* buildRequestPane();
    QWidget* buildResponsePane();
    void sendOrCancel();
    [[nodiscard]] core::Request currentRequest() const;
    void setBusy(bool busy);
    void showResponse(const core::Response& response);
    void showFailure(const QString& message);
    void showError(const QString& message);

    RequestController* controller_;
    QComboBox* methodCombo_;
    QLineEdit* urlEdit_;
    QPushButton* sendButton_;
    QTableWidget* headersTable_;
    QRadioButton* bodyKindNone_;
    QRadioButton* bodyKindJson_;
    QRadioButton* bodyKindRaw_;
    CodeEditor* bodyEditor_;
    CodeEditor* responseEditor_;
    QTableWidget* responseHeadersTable_;
    QLabel* statusLabel_;
    QLabel* statusMessage_;
    QLabel* offlineLabel_;
    QAction* sendAction_;
};

} // namespace mr::ui
