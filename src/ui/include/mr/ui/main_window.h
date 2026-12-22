/// @file
/// The application's main window: menus, toolbar, request tabs and status bar.
#pragma once

#include <QMainWindow>
#include <QString>
#include <memory>

class QAction;
class QLabel;
class QSettings;

namespace mr::ui {

class CollectionSession;
class CollectionTree;
class CollectionWiring;
class RequestTabs;

/// Main window: the collection tree on the left, the request tabs (one `RequestEditor` each) on
/// the right, menus, toolbar and status bar. Owns the open collections.
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    /// Builds the window with menus, the toolbar, an empty tree and one scratch tab. With
    /// `settings` (may be null; must outlive the window) the open collections and tabs saved by
    /// the previous run are restored. The open collections are saved whenever one is opened or
    /// closed; the open tabs only in `close()` (a crash loses the tabs, not the collections).
    explicit MainWindow(QSettings* settings = nullptr, QWidget* parent = nullptr);

    /// Saves pending edits of every collection and destroys the tabs, cancelling any request
    /// in flight.
    ~MainWindow() override;

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;
    MainWindow(MainWindow&&) = delete;
    MainWindow& operator=(MainWindow&&) = delete;

    /// Opens the collection in `dir` and shows it in the tree; if it is already open, selects
    /// it. On failure shows the error on the status bar and returns nullptr.
    CollectionSession* openCollection(const QString& dir);

    /// Creates a collection named `name` in `dir` (missing or empty) and opens it. On failure
    /// shows the error on the status bar and returns nullptr.
    CollectionSession* createCollection(const QString& dir, const QString& name);

    /// Saves `session`, closes its tabs, removes it from the tree and destroys it.
    void closeCollection(CollectionSession* session);

  protected:
    /// Saves pending edits of every collection before the window closes.
    void closeEvent(QCloseEvent* event) override;

  private:
    void buildMenus();
    void updateSendAction();
    void updateLocation();
    void askNewCollection();
    void askOpenCollection();
    void closeCurrentCollection();
    void saveCollections();
    void saveState();
    void restoreState();

    QSettings* settings_;
    bool restoring_ = false;
    RequestTabs* tabs_;
    CollectionTree* tree_;
    std::unique_ptr<CollectionWiring> wiring_;
    QLabel* fileLabel_;
    QLabel* statusMessage_;
    QLabel* offlineLabel_;
    QAction* sendAction_;
};

} // namespace mr::ui
