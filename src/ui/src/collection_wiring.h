/// @file
/// Internal: owns the open collection sessions and ties them to the tree and the request tabs.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "variable_highlight.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QSettings;

namespace mr::ui {

class CollectionSession;
class CookieJars;
class CollectionTree;
class HistoryStore;

class RequestEditor;
class RequestTabs;
class RunnerWindow;
struct SendContext;

namespace detail {
class TokenBroker;
/// Fills the scope values (effective and stored only), `hasEnvironment` and `secretNames` of
/// `context` from the model, its local values, the environment `active` (when `collection` is
/// not null) and `globals`.
void fillScopes(SendContext& context, const core::Collection* collection,
                const core::LocalState* local, const std::optional<std::string>& active,
                const core::Globals* globals, const core::ItemPath& folder = {});
/// Captures the jar of (`collectionKey`, `envSlug`) into `context`: its cookies now, and where
/// the cookies of the response go when it arrives.
void fillCookies(SendContext& context, const QPointer<CookieJars>& jars,
                 const QString& collectionKey, const QString& envSlug);
} // namespace detail

/// Owns the open sessions and keeps the tree and the tabs in step with them: tree activation
/// opens a tab, edits go to `CollectionSession::updateRequest`, saves clear the unsaved markers,
/// renames retarget tabs, removals close them and changes on disk refresh unmodified tabs.
/// A tab whose request vanished on disk stays open as an orphan; its first edit puts the request
/// back. If the file reappears first, an untouched orphan takes the file's content, one edited
/// meanwhile (its request could not be put back) writes its edits over it.
class CollectionWiring : public QObject {
    Q_OBJECT
  public:
    /// Wires `tabs` and `tree` (both must outlive this object).
    CollectionWiring(RequestTabs* tabs, CollectionTree* tree, QObject* parent = nullptr);

    /// Removes the sessions from the tree and destroys them (each saves what is pending).
    ~CollectionWiring() override;

    CollectionWiring(const CollectionWiring&) = delete;
    CollectionWiring& operator=(const CollectionWiring&) = delete;
    CollectionWiring(CollectionWiring&&) = delete;
    CollectionWiring& operator=(CollectionWiring&&) = delete;

    /// Where each collection's active environment is remembered (`AppState`); null (the default)
    /// remembers nothing. Sessions adopted afterwards start with their remembered environment, and
    /// every change of a session's active environment is saved. Must outlive this object.
    void setSettings(QSettings* settings);

    /// The globals sends resolve against (read when Send or Copy as curl is pressed); null means
    /// none. Must outlive this object.
    void setGlobals(const core::Globals* globals);

    /// The cookie jars sends use and fill (per collection and active environment; scratch tabs
    /// use the jar of no collection); null means no cookies. Must outlive this object.
    void setCookieJars(CookieJars* jars);

    /// Where sends record themselves (with the collection, item and active environment they
    /// were sent from; scratch tabs with none); null records nothing. Must outlive this object.
    void setHistoryStore(HistoryStore* history);

    /// Where the globals edits of scripts go (called on the UI thread when a send ends, with every
    /// edit of the send; the function picks the `Globals` ones and returns why saving them failed,
    /// empty when it worked); empty drops them.
    void
    setGlobalsEditor(std::function<std::string(const std::vector<core::VariableEdit>&)> editor);

    /// The key of a collection directory: its canonical path (symbolic links resolved). When
    /// `dir` does not exist, its nearest existing ancestor is resolved and the rest appended, so
    /// a missing folder keeps one key however its parent is spelled; when nothing of it exists,
    /// `dir` made absolute and clean. On a UNC path the walk stops at the share root
    /// (`//server/share`): an unreachable share gives `dir` made absolute and clean.
    [[nodiscard]] static QString key(const QString& dir);
    /// Test only: how many paths `key` has resolved (`canonicalFilePath` calls) in this process.
    [[nodiscard]] static int keyStatsForTest();

    /// The key `session` was adopted under (stable even if its directory disappears later); the
    /// tabs of `session` use it as their collection directory.
    [[nodiscard]] QString keyOf(const CollectionSession* session) const;

    /// The open session whose directory is `dir` (any spelling), or nullptr.
    [[nodiscard]] CollectionSession* find(const QString& dir) const;

    /// The session `editor` was opened from, or nullptr for scratch tabs.
    [[nodiscard]] CollectionSession* sessionOf(RequestEditor* editor) const;

    /// The open sessions in the order they were opened.
    [[nodiscard]] std::vector<CollectionSession*> sessions() const;

    /// Takes ownership of `session`, shows it in the tree and reports its load warnings.
    CollectionSession* adopt(std::unique_ptr<CollectionSession> session);

    /// Flushes `session`, closes its tabs, removes it from the tree and destroys it.
    void close(CollectionSession* session);

    /// Flushes every session.
    void flushAll();

    /// Names of the requests whose edits are not on disk: pending edits of `only` (every
    /// session when null) and edited tabs whose request vanished and could not be put back.
    [[nodiscard]] QStringList unsavedEdits(const CollectionSession* only = nullptr) const;

    /// Opens (or focuses) the tab of the request at `path` in `session`.
    void openRequest(CollectionSession* session, const core::ItemPath& path);

    /// What sending `own` (the request at `path` in `session`) needs now with the environment
    /// `env` (not necessarily the active one): auth, options, scripts, scopes of `env`, the jar of
    /// (collection, `env`) and where edits and cookies go. No history callback.
    [[nodiscard]] SendContext contextFor(CollectionSession* session, const core::ItemPath& path,
                                         const core::RequestItem& own,
                                         const std::optional<std::string>& env);

    /// What a `{{name}}` resolves to in `session` (null: a scratch tab, globals only) with its
    /// active environment and the globals, read at each call; a secret declared there without a
    /// value on this machine gives `isMissingSecret`. The folders on the way to `folder` (the one
    /// holding the request, or the folder a Properties dialog edits) count too. `session` must
    /// outlive the result.
    [[nodiscard]] VariableLookup lookupFor(const CollectionSession* session,
                                           const core::ItemPath& folder = {}) const;

    /// Every variable in scope in `session` (null: globals only), as `core::listVariables` with
    /// the same data as `lookupFor`, read at each call. `session` must outlive the result.
    [[nodiscard]] VariableLister listerFor(const CollectionSession* session,
                                           const core::ItemPath& folder = {}) const;

    /// The folder holding the request of `editor` (`{}` for a scratch tab or a request at the
    /// top of its collection).
    [[nodiscard]] core::ItemPath folderOf(RequestEditor* editor) const;

    /// Opens the runner window for the folder at `folder` of `session` (empty: the whole
    /// collection) and starts the run; with a runner already open for `session`: focused when it is
    /// running, else pointed at `folder` and started again.
    void runFolder(CollectionSession* session, const core::ItemPath& folder);

    /// Stops and deletes every runner window (a request in flight is cancelled and waited for).
    void closeRunners();

  signals:
    /// A one-line message for the status bar.
    void statusMessage(QString message);
    /// A session was adopted or closed.
    void sessionsChanged();
    /// The environments or the active environment of some session changed.
    void environmentsChanged();
    /// A tab now points at a different item or collection (title and file label may change).
    void locationsChanged();

  private:
    void onEdited(RequestEditor* editor);
    void onMoved(CollectionSession* session, const core::ItemPath& from, const core::ItemPath& to);
    void onRemoved(CollectionSession* session, const core::ItemPath& path);
    void onChangedOnDisk(CollectionSession* session, const core::ItemPath& path);
    void onStructureChanged(CollectionSession* session);
    void onSaved(CollectionSession* session);
    /// Sets each tab of `session` to its reason for being unsaved: its file was removed, or its
    /// edits are pending after a failed save (`lastSaveError`); none while autosave only waits.
    void refreshUnsaved(CollectionSession* session);
    /// Fills the scripts of `context` (collection, folders and `own`, for the request at `path`
    /// in `session`; null for a scratch tab), the limits from the settings, and `applyEdits`,
    /// bound to `session` and the environment `env` (defined in
    /// collection_wiring_scripts.cpp).
    void fillScripts(SendContext& context, CollectionSession* session, const core::ItemPath& path,
                     const core::RequestItem& own, const std::optional<std::string>& env);
    /// Tells `only` (every editor of `session` when null) what it inherits now.
    void refreshInherited(CollectionSession* session, RequestEditor* only = nullptr);

    RequestTabs* tabs_;
    CollectionTree* tree_;
    QSettings* settings_ = nullptr;
    const core::Globals* globals_ = nullptr;
    QPointer<CookieJars> cookieJars_;
    QPointer<HistoryStore> history_;
    std::function<std::string(const std::vector<core::VariableEdit>&)> globalsEditor_;
    std::vector<std::unique_ptr<CollectionSession>> sessions_;
    /// Tabs whose request vanished on disk while they were open.
    QSet<RequestEditor*> orphans_;
    /// Orphans edited since they were orphaned (their request could not be put back).
    QSet<RequestEditor*> touchedOrphans_;
    /// Orphans whose last attempt to put the request back failed; cleared by the next
    /// `structureChanged`, so a failure is not retried (and reported) on every keystroke.
    QSet<RequestEditor*> failedRestores_;
    /// The open runner window of each session.
    QHash<const CollectionSession*, QPointer<RunnerWindow>> runners_;
    /// The key of each session, fixed when it was adopted.
    QHash<const CollectionSession*, QString> keys_;
    /// The OAuth 2.0 tokens of the scratch tabs: memory only, shared by all of them (owner `""`,
    /// no environment), so two scratch tabs with the same settings share a token.
    std::shared_ptr<detail::TokenBroker> scratchTokens_;
    /// The editor whose tab is being closed (flushing on close may reload from disk).
    RequestEditor* closing_ = nullptr;
    /// The orphaned editor whose request is being put back.
    RequestEditor* restoring_ = nullptr;
};

} // namespace mr::ui
