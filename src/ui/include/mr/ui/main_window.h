/// @file
/// The application's main window: menus, toolbar, request tabs and status bar.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/skin.h"

#include <QList>
#include <QMainWindow>
#include <QString>
#include <QStringList>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class QAction;
class QActionGroup;
class QComboBox;
class QMenu;
class QLabel;
class QSessionManager;
class QSettings;
class QShowEvent;
class QToolBar;

namespace mr::ui {

class CollectionSession;
class CollectionTree;
class CollectionWiring;
class CookieJars;
class HistoryDock;
class HistoryStore;
class RequestTabs;

namespace detail {
class MockController;
} // namespace detail

/// Where the About box reads the third-party notices, given the directory of the executable:
/// `<appDir>/THIRD_PARTY_NOTICES.txt` (Windows packages), else
/// `<appDir>/../share/doc/millenium-requester/THIRD_PARTY_NOTICES.txt` (the Linux install layout,
/// AppImage and tar.gz). Returns the first that exists, or an empty string when neither does.
QString thirdPartyNoticesPath(const QString& appDir);

/// What a `QGuiApplication::commitDataRequest` is for (see `MainWindow::commitData`).
enum class SessionSave : std::uint8_t {
    /// The desktop session ends (logout, shutdown): the app quits next, unless the logout is
    /// cancelled.
    Ending,
    /// Maybe a checkpoint (the desktop saves its session and the app goes on running), maybe
    /// the end of the session: the platform does not say which (X11).
    MaybeCheckpoint,
};

/// Main window: the collection tree on the left, the request tabs (one `RequestEditor` each) on
/// the right, menus, toolbar and status bar. Owns the open collections.
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    /// Builds the window with menus, the toolbar, an empty tree and one scratch tab. With
    /// `settings` (may be null; must outlive the window) the open collections and tabs saved by
    /// the previous run are restored; a saved collection that cannot be reopened (its folder is
    /// missing) is skipped with "Could not reopen <dir>: <error>" but stays in the saved list
    /// until it is opened again. The open collections are saved whenever one is opened or
    /// closed; the open tabs only in `close()` (a crash loses the tabs, not the collections).
    explicit MainWindow(QSettings* settings = nullptr, QWidget* parent = nullptr);

    /// As above, with app-level files (globals) in `paths` instead of the platform directories.
    /// The globals are read from `<paths.configDir>/globals.yaml` once, here; a file that cannot
    /// be read is reported on the status bar and left alone.
    MainWindow(AppPaths paths, QSettings* settings, QWidget* parent = nullptr);

    /// Replaces the skins offered by View › Skin (the window starts with the built-in ones) and
    /// shows `warnings` (skins that could not be loaded) once on the status bar when the window
    /// is first shown, joined by "; ".
    void setSkins(std::vector<Skin> skins, const QStringList& warnings = {});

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

    /// Flushes `only` (or every session when null), then names the requests whose edits still
    /// cannot be written (collection folder gone, files unreadable, a removed request whose tab
    /// was edited but could not be put back). Close and quit show these in a warning.
    QStringList unsavedEditsReport(CollectionSession* only = nullptr);

    /// Saves everything at the end of the desktop session (logout, shutdown; `main` connects
    /// `QGuiApplication::commitDataRequest` here): the pending edits of every collection, the
    /// open collections and tabs (`AppState`), the cookie jars and the history. A send still
    /// running is left alone, so this never waits for one. A collection that cannot be saved
    /// shows "Could not save <collection name>: <error>" with Quit Anyway and Cancel (which
    /// cancels the logout) when `manager` allows interaction; otherwise each failure goes to
    /// `qWarning`. Where a checkpoint (the desktop saves its session, nothing quits) cannot be
    /// told from a logout (X11 sends both, and Qt does not say which), the box offers Continue
    /// Without Saving instead of Quit Anyway, with the informative text "If you are logging out,
    /// the app quits without these edits." Either way the failures are not asked about again
    /// only when the quit that ends the session follows; a cancelled logout's next quit asks
    /// again.
    void commitData(QSessionManager& manager);

    /// Sees the application's quit while an agreement of `commitData` waits for it.
    bool eventFilter(QObject* watched, QEvent* event) override;

    /// Test only: `commitData` for a call of kind @p kind, with a session manager that allows
    /// interaction when @p mayAsk. False when the user chose Cancel.
    bool commitDataForTest(SessionSave kind, bool mayAsk);

  signals:
    /// Internal: the sample copy into `dir` ended (emitted on its worker thread; handled, queued,
    /// by `sampleCopyDone`), with `error` when `failed`.
    void sampleCopyFinished(QString dir, QString error, bool failed);

  protected:
    /// Saves pending edits of every collection before the window closes. A collection whose save
    /// fails shows "Could not save <collection name>: <error>" (one line each) with Quit Anyway
    /// and Cancel. Otherwise, edits that still cannot be saved (see `unsavedEditsReport`) are
    /// listed in a warning offering "Quit anyway" or "Cancel". Cancel keeps the window open.
    void closeEvent(QCloseEvent* event) override;

    /// Shows the skin loading warnings, once.
    void showEvent(QShowEvent* event) override;

  private:
    void buildMenus();
    void buildSkinMenu();
    void updateSkinChecks();
    void chooseSkin(const QString& id);
    void reapplyAppearance();
    void showAbout();
    void showThirdPartyNotices();
    /// The File › Recent Collections submenu (last 10 opened; missing folders disabled).
    void buildRecentMenu(QMenu* file);
    void rebuildRecentMenu();
    void rememberRecent(const QString& dir);
    void forgetMissingCollections();
    void buildEnvironmentToolbar(QToolBar* toolbar);
    /// Brings the combo, the Environment menu and the status bar section in step with the
    /// collection of the current tab and its active environment.
    void refreshEnvironmentUi();
    void chooseEnvironment(const QString& slug);
    /// The collection Manage Environments edits: that of the current tab, else the one selected in
    /// the tree, else the only open one; nullptr when there is none to pick.
    [[nodiscard]] CollectionSession* managedSession() const;
    void openEnvironmentEditor();
    void openGlobalsDialog();
    /// Applies the `Globals` edits of a script run to the current values and saves
    /// `globals.yaml` (once); a failed save is reported on the status bar and undone.
    /// Returns the reason when it failed, empty otherwise.
    std::string applyGlobalEdits(const std::vector<core::VariableEdit>& edits);
    void openCookiesDialog();
    /// File › Import OpenAPI…: the wizard offers the current tab's collection, else the tree's.
    void openImportWizard();
    /// File › Export…: the folder or collection selected in the tree, else the current tab's
    /// collection; "No collection selected" otherwise.
    void exportCurrent();
    void openExportDialog(CollectionSession* session, const core::ItemPath& folder);
    void updateSendAction();
    void updateLocation();
    void askNewCollection();
    void askOpenCollection();
    /// File › Open Sample Collection...: asks for an empty folder, copies the bundled samples
    /// there (`detail::copySamples`, on a worker thread; the menu item is disabled meanwhile),
    /// then `sampleCopyDone`.
    void askOpenSampleCollection();
    /// The sample copy into `dir` ended with `error` (nothing on success): opens the samples with
    /// the `Mock server` environment active and the first request in a tab. A refusal or failure
    /// shows on the status bar and in a warning.
    void sampleCopyDone(const QString& dir, const std::optional<QString>& error);
    /// Shows `text` in a window-modal warning box named `objectName` that does not block and
    /// deletes itself when closed.
    void showWarning(const QString& text, const char* objectName);
    void closeCurrentCollection();
    void askCloseCollection(CollectionSession* session);
    bool confirmLosingEdits(CollectionSession* only, const QString& proceed);
    /// Flushes every collection; "Could not save <collection name>: <error>" for each one whose
    /// pending edits could not be written.
    QStringList saveAllSessions();
    /// Shows @p failures in a box offering Quit Anyway (Continue Without Saving, with a line on
    /// logging out, for `SessionSave::MaybeCheckpoint`) and Cancel, the default and Escape
    /// button; true for the first.
    bool askQuitDespite(const QStringList& failures, SessionSave kind);
    /// `commitData` for a call of kind @p kind: saves everything; with failures, asks when
    /// @p mayAsk says so (true: go on) and otherwise logs them. False when the user chose Cancel.
    bool endSession(SessionSave kind, const std::function<bool()>& mayAsk);
    /// Sets `quitAnyway_` (and forgets `sessionQuitting_`); while it is set, this window filters
    /// the application's events to see the quit that ends the session.
    void setQuitAnyway(bool agreed);
    /// Writes the app-level data: the open collections and tabs (`AppState`), the cookie jars
    /// and the history. `closeEvent` and `endSession` both end with it.
    void flushAppData();
    void saveCollections();
    QStringList collectionsToRemember();
    void saveState();
    void restoreState();

    QSettings* settings_;
    AppPaths paths_;
    /// App-level variables, read at start (edited by the Globals dialog).
    core::Globals globals_;
    bool restoring_ = false;
    /// Set by `endSession` when it returned true despite failed saves (Quit Anyway or Continue
    /// Without Saving, or logged): `closeEvent` does not ask about them again when the quit that
    /// ends the session (`sessionQuitting_`) closes the window, and clears it at any close. A
    /// quit that comes with no new `commitData` while it is set (an X11 `Die` without a save
    /// first, after a cancelled logout) also skips the box: rare, and the box was shown once.
    bool quitAnyway_ = false;
    /// Set when the application's `QEvent::Quit` arrives while `quitAnyway_` is set: the desktop
    /// session ends (Qt quits the app after `commitData` agreed).
    bool sessionQuitting_ = false;
    /// Saved collections that could not be reopened at start; still remembered.
    QStringList unopened_;
    RequestTabs* tabs_;
    CollectionTree* tree_;
    /// Cookie jars under `<paths.dataDir>/cookies`; a child of the window, destroyed (and saved)
    /// after the collections.
    CookieJars* cookieJars_ = nullptr;
    /// The request history under `<paths.dataDir>/history`; a child of the window, flushed on
    /// close and destroyed after the collections and after `historyDock_` (deleted first in the
    /// destructor, as the dock reads from the store).
    HistoryStore* history_ = nullptr;
    HistoryDock* historyDock_ = nullptr;
    std::unique_ptr<CollectionWiring> wiring_;
    QLabel* fileLabel_;
    QLabel* statusMessage_;
    QLabel* offlineLabel_;
    QAction* sendAction_;
    QAction* copyCurlAction_;
    QAction* importAction_ = nullptr;
    QAction* exportAction_ = nullptr;
    QComboBox* environmentCombo_ = nullptr;
    QLabel* environmentStatus_ = nullptr;
    QMenu* environmentMenu_ = nullptr;
    QMenu* viewMenu_ = nullptr;
    QMenu* skinMenu_ = nullptr;
    QActionGroup* skinGroup_ = nullptr;
    std::vector<Skin> skins_;
    QStringList skinWarnings_;
    QMenu* recentMenu_ = nullptr;
    QAction* recentSeparator_ = nullptr;
    QAction* forgetMissingAction_ = nullptr;
    /// The collection entries of the Recent Collections menu, above the separator.
    QList<QAction*> recentEntries_;
    QAction* manageEnvironmentsAction_ = nullptr;
    QAction* globalsAction_ = nullptr;
    QAction* cookiesAction_ = nullptr;
    QAction* preferencesAction_ = nullptr;
    /// Tools › Mock Server (checkable; follows whether the server runs).
    QAction* mockAction_ = nullptr;
    /// The in-app mock server; off until the user starts it, stopped on quit and destruction.
    detail::MockController* mock_ = nullptr;
    /// `Mock server: http://127.0.0.1:<port>` on the status bar; hidden while the server is
    /// stopped.
    QLabel* mockStatus_ = nullptr;
    /// The per-environment items at the end of the Environment menu.
    QList<QAction*> environmentItems_;
    bool refreshingEnvironments_ = false;
    /// File › Open Sample Collection...
    QAction* samplesAction_ = nullptr;
    /// The sample copy running off the UI thread, if any; `~MainWindow` stops and joins it.
    std::thread sampleCopy_;
    /// Set to stop the sample copy (at destruction).
    std::atomic<bool> cancelSampleCopy_{false};
};

} // namespace mr::ui
