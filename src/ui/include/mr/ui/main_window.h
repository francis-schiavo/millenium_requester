/// @file
/// The application's main window: menus, toolbar, request tabs and status bar.
#pragma once

#include <QMainWindow>

class QAction;
class QLabel;

namespace mr::ui {

class RequestTabs;

/// Main window hosting the request tabs (one `RequestEditor` each).
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    /// Builds the window with menus, the toolbar and one scratch tab.
    explicit MainWindow(QWidget* parent = nullptr);

    /// Destroys the tabs, cancelling any request in flight.
    ~MainWindow() override;

  private:
    void buildMenus();
    void updateSendAction();

    RequestTabs* tabs_;
    QLabel* statusMessage_;
    QLabel* offlineLabel_;
    QAction* sendAction_;
};

} // namespace mr::ui
