#include "collection_wiring.h"

#include "inherit_info.h"
#include "mr/core/collection.h"
#include "mr/core/cookies.h"
#include "mr/core/environment.h"
#include "mr/core/history.h"
#include "mr/ui/app_state.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/cookie_jars.h"
#include "mr/ui/history_store.h"
#include "mr/ui/properties_dialog.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/runner_window.h"
#include "send_prepare.h"
#include "token_broker.h"
#include "variable_highlight.h"

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QPointer>
#include <QScopeGuard>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

bool startsWith(const core::ItemPath& path, const core::ItemPath& prefix) {
    return path.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), path.begin());
}

/// Makes the editor hand its finished send to `history` with the origin filled in.
void fillHistory(SendContext& context, const QPointer<HistoryStore>& history,
                 const QString& collectionKey, const core::ItemPath& path, const QString& envSlug,
                 std::string name) {
    if (history == nullptr) {
        return;
    }
    context.recordHistory = [history, collectionKey, path, envSlug,
                             name = std::move(name)](core::HistoryEntry entry) {
        if (history == nullptr) {
            return;
        }
        entry.collectionDir = collectionKey.toStdString();
        entry.name = name;
        entry.itemPath = path;
        entry.environment = envSlug.toStdString();
        history->add(std::move(entry));
    };
}

} // namespace

namespace detail {
/// Fills the scope values (effective and stored only), `hasEnvironment` and `secretNames` of
/// `context` from the model, its local values, the active environment (when `collection` is not
/// null) and `globals`.
void fillScopes(SendContext& context, const core::Collection* collection,
                const core::LocalState* local, const std::optional<std::string>& active,
                const core::Globals* globals, const core::ItemPath& folder) {
    static const core::Collection kNoCollection;
    static const core::LocalState kNoLocal;
    static const core::Globals kNoGlobals;
    const core::Collection& c = collection != nullptr ? *collection : kNoCollection;
    const core::LocalState& l = local != nullptr ? *local : kNoLocal;
    const core::Globals& g = globals != nullptr ? *globals : kNoGlobals;
    const std::string* env = active ? &*active : nullptr;
    context.scopeValues = core::scopeValues(c, env, l, g, folder);
    context.hasEnvironment = context.scopeValues.environment.has_value();
    // What a script's `unset` falls back to: stored values only (secrets have none).
    core::Globals storedGlobals;
    storedGlobals.variables = g.variables;
    context.storedValues = core::scopeValues(c, env, core::LocalState{}, storedGlobals, folder);
    // Every name declared secret in a scope that applies; `missingSecrets` keeps those without a
    // value on this machine.
    std::vector<std::string> declared;
    const auto addSecrets = [&declared](const std::vector<core::Variable>& variables) {
        for (const core::Variable& v : variables) {
            if (v.secret) {
                declared.push_back(v.name);
            }
        }
    };
    addSecrets(c.variables);
    addSecrets(g.variables);
    if (env != nullptr) {
        for (const core::Environment& e : c.environments) {
            if (e.slug == *env) {
                addSecrets(e.variables);
            }
        }
    }
    std::vector<std::string> folderDeclared;
    const core::Folder* at = &c.root;
    for (const std::string& slug : folder) {
        const auto child = std::ranges::find(at->folders, slug, &core::Folder::slug);
        if (child == at->folders.end()) {
            break;
        }
        at = &*child;
        for (const core::Variable& v : at->variables) {
            if (v.secret) {
                declared.push_back(v.name);
                folderDeclared.push_back(v.name);
            }
        }
    }
    context.secretNames = core::missingSecrets(c, env, l, g, declared, folder);
    context.folderSecretNames.clear();
    for (const std::string& name : core::missingSecrets(c, env, l, g, folderDeclared, folder)) {
        // A folder secret is reported as one only when no environment or collection secret of
        // that name is missing too.
        if (core::missingSecrets(c, env, l, g, {name}).empty()) {
            context.folderSecretNames.push_back(name);
        }
    }
}

/// Captures the jar of (`collectionKey`, `envSlug`) into `context`: its cookies now, and where the
/// cookies of the response go when it arrives.
void fillCookies(SendContext& context, const QPointer<CookieJars>& jars,
                 const QString& collectionKey, const QString& envSlug) {
    if (jars == nullptr) {
        return;
    }
    context.cookies = jars->jarFor(collectionKey, envSlug);
    context.storeCookies = [jars, collectionKey, envSlug,
                            sent = context.cookies](const std::vector<core::Cookie>& received) {
        if (jars != nullptr) {
            jars->merge(collectionKey, envSlug, sent, received);
        }
    };
}
} // namespace detail

CollectionWiring::CollectionWiring(RequestTabs* tabs, CollectionTree* tree, QObject* parent)
    : QObject(parent), tabs_(tabs), tree_(tree), scratchTokens_(detail::makeTokenBroker({})) {
    connect(tree_, &CollectionTree::requestActivated, this, &CollectionWiring::openRequest);
    connect(tree_, &CollectionTree::statusMessage, this, &CollectionWiring::statusMessage);
    connect(tree_, &CollectionTree::propertiesDialogOpening, this,
            [this](PropertiesDialog* dialog, CollectionSession* session) {
                const core::ItemPath folder = dialog->path();
                dialog->setVariableSupport(lookupFor(session, folder), listerFor(session, folder));
                dialog->setTokenContext(
                    [this, guard = QPointer<CollectionSession>(session), folder] {
                        SendContext context;
                        if (guard != nullptr) {
                            detail::fillScopes(context, &guard->collection(), &guard->localState(),
                                               guard->activeEnvironment(), globals_, folder);
                            context.collectionDir = guard->directory();
                        }
                        return context;
                    });
            });
    tabs_->setSendContextProvider([this](RequestEditor* editor) {
        CollectionSession* session = sessionOf(editor);
        if (session == nullptr) {
            // A scratch tab: globals only.
            const core::RequestItem own = editor->item();
            SendContext scratch = detail::ownSendContext(own.request);
            // One memory-only token store for every scratch tab, owner `""` (the request).
            scratch.tokens = scratchTokens_;
            detail::fillScopes(scratch, nullptr, nullptr, std::nullopt, globals_);
            fillScripts(scratch, nullptr, {}, own, std::nullopt);
            detail::fillCookies(scratch, cookieJars_, QString(), QString());
            fillHistory(scratch, history_, QString(), {}, QString(), {});
            return scratch;
        }
        // The editor's own settings count, saved or not, even when its request is gone from
        // the collection (an orphaned tab); only the folders above come from the model.
        const core::ItemPath path = tabs_->pathOf(editor);
        const core::RequestItem ownItem = editor->item();
        SendContext context = contextFor(session, path, ownItem, session->activeEnvironment());
        fillHistory(context, history_, keyOf(session), path,
                    QString::fromStdString(session->activeEnvironment().value_or("")),
                    ownItem.name);
        return context;
    });
    tabs_->setVariableDescriber([this](RequestEditor* editor, std::string_view name) {
        return lookupFor(sessionOf(editor), folderOf(editor))(name);
    });
    tabs_->setVariableLister(
        [this](RequestEditor* editor) { return listerFor(sessionOf(editor), folderOf(editor))(); });
    connect(tabs_, &RequestTabs::edited, this, &CollectionWiring::onEdited);
    // Every tab of a collection learns what it inherits (and its token store), however opened.
    connect(tabs_, &RequestTabs::editorAdded, this, [this](RequestEditor* editor) {
        if (CollectionSession* session = sessionOf(editor)) {
            refreshInherited(session, editor);
        }
    });
    connect(tabs_, &RequestTabs::aboutToClose, this, [this](RequestEditor* editor) {
        orphans_.remove(editor);
        touchedOrphans_.remove(editor);
        failedRestores_.remove(editor);
        CollectionSession* session = sessionOf(editor);
        if (session == nullptr || !session->hasPendingSave()) {
            return;
        }
        // The flush reloads first and may emit structureChanged while the tab is still listed:
        // the closing editor must not be judged (and remembered) as an orphan then.
        RequestEditor* const outer = closing_;
        closing_ = editor;
        session->flush();
        closing_ = outer;
    });
}

CollectionWiring::~CollectionWiring() {
    tabs_->setSendContextProvider({});
    globalsEditor_ = {};
    closeRunners();
    tabs_->setVariableDescriber({});
    tabs_->setVariableLister({});
    tabs_->disconnect(this);
    tree_->disconnect(this);
    for (const auto& session : sessions_) {
        session->disconnect(this);
        tree_->removeSession(session.get());
    }
    sessions_.clear();
}

namespace {

/// The data variables resolve against in `session` (null: no collection) with `globals` (null:
/// none); the references stay valid while both do.
struct VariableData {
    const core::Collection& collection;
    const core::LocalState& local;
    const core::Globals& globals;
    std::optional<std::string> active;
};

VariableData variableData(const CollectionSession* session, const core::Globals* globals) {
    static const core::Collection kNoCollection;
    static const core::LocalState kNoLocal;
    static const core::Globals kNoGlobals;
    return VariableData{.collection = session != nullptr ? session->collection() : kNoCollection,
                        .local = session != nullptr ? session->localState() : kNoLocal,
                        .globals = globals != nullptr ? *globals : kNoGlobals,
                        .active = session != nullptr ? session->activeEnvironment() : std::nullopt};
}

} // namespace

core::ItemPath CollectionWiring::folderOf(RequestEditor* editor) const {
    core::ItemPath path = sessionOf(editor) != nullptr ? tabs_->pathOf(editor) : core::ItemPath{};
    if (!path.empty()) {
        path.pop_back(); // the request's own slug
    }
    return path;
}

VariableLookup CollectionWiring::lookupFor(const CollectionSession* session,
                                           const core::ItemPath& folder) const {
    return [this, session, folder](std::string_view name) {
        const VariableData data = variableData(session, globals_);
        const std::string* env = data.active ? &*data.active : nullptr;
        std::optional<core::VariableSource> source =
            core::describeVariable(name, data.collection, env, data.local, data.globals, folder);
        if (!source) {
            // A secret declared here without a value on this machine: told apart from an unknown
            // name (see `isMissingSecret`).
            const std::vector<std::string> missing = core::missingSecrets(
                data.collection, env, data.local, data.globals, {std::string(name)}, folder);
            if (!missing.empty()) {
                source = core::VariableSource{.value = {}, .scope = {}, .secret = true};
            }
        }
        return source;
    };
}

VariableLister CollectionWiring::listerFor(const CollectionSession* session,
                                           const core::ItemPath& folder) const {
    return [this, session, folder] {
        const VariableData data = variableData(session, globals_);
        const std::string* env = data.active ? &*data.active : nullptr;
        return core::listVariables(data.collection, env, data.local, data.globals, folder);
    };
}

void CollectionWiring::setSettings(QSettings* settings) { settings_ = settings; }

void CollectionWiring::setGlobals(const core::Globals* globals) { globals_ = globals; }

void CollectionWiring::setCookieJars(CookieJars* jars) { cookieJars_ = jars; }

void CollectionWiring::setHistoryStore(HistoryStore* history) { history_ = history; }

namespace {
/// How many paths `CollectionWiring::key` resolved (`keyStatsForTest`).
std::atomic<int> keyStats{0};

/// The share root (`//server/share`) of the UNC path @p cleaned (`/` separators), or empty.
QString uncShareRoot(const QString& cleaned) {
    if (!cleaned.startsWith("//") || cleaned.size() < 3 || cleaned[2] == '/') {
        return {};
    }
    const qsizetype server = cleaned.indexOf('/', 2);
    if (server < 0) {
        return {};
    }
    const qsizetype share = cleaned.indexOf('/', server + 1);
    return share < 0 ? cleaned : cleaned.left(share);
}
} // namespace

QString CollectionWiring::key(const QString& dir) {
    QString cleaned = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
    // A folder that is gone keeps the key it had: its nearest existing ancestor is resolved, so
    // a parent reached through a symbolic link (macOS: /var is /private/var) is one spelling.
    // On a UNC path the walk ends at the share root: above it there is nothing to resolve (`/`
    // would be the current drive), and each look at a dead server can wait for the network.
    const QString shareRoot = uncShareRoot(cleaned);
    QString existing = cleaned;
    QStringList missing;
    for (;;) {
        ++keyStats;
        if (const QString canonical = QFileInfo(existing).canonicalFilePath();
            !canonical.isEmpty()) {
            return missing.isEmpty() ? canonical
                                     : QDir::cleanPath(canonical + '/' + missing.join('/'));
        }
        if (!shareRoot.isEmpty() && existing.compare(shareRoot, Qt::CaseInsensitive) == 0) {
            return cleaned; // an unreachable share
        }
        const QFileInfo info(existing);
        const QString ancestor = info.path();
        if (ancestor == existing || info.fileName().isEmpty()) {
            return cleaned; // nothing of it exists, not even its root
        }
        missing.prepend(info.fileName());
        existing = ancestor;
    }
}

int CollectionWiring::keyStatsForTest() { return keyStats.load(); }

QString CollectionWiring::keyOf(const CollectionSession* session) const {
    if (const auto it = keys_.constFind(session); it != keys_.constEnd()) {
        return *it;
    }
    return key(session->directory());
}

CollectionSession* CollectionWiring::find(const QString& dir) const {
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity kCase = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity kCase = Qt::CaseSensitive;
#endif
    const QString wanted = key(dir);
    for (const auto& session : sessions_) {
        if (keyOf(session.get()).compare(wanted, kCase) == 0) {
            return session.get();
        }
    }
    return nullptr;
}

CollectionSession* CollectionWiring::sessionOf(RequestEditor* editor) const {
    const QString dir = tabs_->collectionDirOf(editor);
    return dir.isEmpty() ? nullptr : find(dir);
}

std::vector<CollectionSession*> CollectionWiring::sessions() const {
    std::vector<CollectionSession*> result;
    result.reserve(sessions_.size());
    for (const auto& session : sessions_) {
        result.push_back(session.get());
    }
    return result;
}

CollectionSession* CollectionWiring::adopt(std::unique_ptr<CollectionSession> owned) {
    CollectionSession* session = owned.get();
    keys_.insert(session, key(session->directory()));
    sessions_.push_back(std::move(owned));
    connect(session, &CollectionSession::problem, this, &CollectionWiring::statusMessage);
    connect(session, &CollectionSession::problem, this,
            [this, session] { refreshUnsaved(session); });
    connect(session, &CollectionSession::structureChanged, this,
            [this, session] { onStructureChanged(session); });
    connect(session, &CollectionSession::saved, this, [this, session] { onSaved(session); });
    connect(session, &CollectionSession::itemMoved, this,
            [this, session](const core::ItemPath& from, const core::ItemPath& to) {
                onMoved(session, from, to);
            });
    connect(session, &CollectionSession::itemRemoved, this,
            [this, session](const core::ItemPath& path) { onRemoved(session, path); });
    connect(session, &CollectionSession::requestChangedOnDisk, this,
            [this, session](const core::ItemPath& path) { onChangedOnDisk(session, path); });
    if (settings_ != nullptr) {
        const QString saved = AppState(*settings_).activeEnvironment(keys_.value(session));
        if (!saved.isEmpty()) {
            session->setActiveEnvironment(saved.toStdString()); // false: it is gone; stays none
        }
    }
    connect(session, &CollectionSession::environmentsChanged, this, [this, session] {
        if (settings_ != nullptr) {
            AppState state(*settings_);
            const QString now = QString::fromStdString(session->activeEnvironment().value_or(""));
            if (state.activeEnvironment(keys_.value(session)) != now) {
                state.setActiveEnvironment(keys_.value(session), now);
            }
        }
        tabs_->refreshVariables();
        emit environmentsChanged();
    });
    connect(session, &CollectionSession::environmentRenamed, this,
            [this, session](const QString& oldSlug, const QString& newSlug) {
                if (cookieJars_ != nullptr) {
                    cookieJars_->rename(keys_.value(session), oldSlug, newSlug);
                }
            });
    tree_->addSession(session);
    tree_->selectSession(session);
    if (!session->warnings().isEmpty()) {
        emit statusMessage(session->warnings().join("; "));
    }
    emit sessionsChanged();
    return session;
}

void CollectionWiring::close(CollectionSession* session) {
    const auto it =
        std::ranges::find_if(sessions_, [&](const auto& s) { return s.get() == session; });
    if (it == sessions_.end()) {
        return;
    }
    delete runners_.take(session).data(); // cancels a run in flight
    session->flush(); // reports a failure through `problem`; the destructor tries again
    for (RequestEditor* editor : tabs_->editorsIn(keyOf(session))) {
        orphans_.remove(editor);
        touchedOrphans_.remove(editor);
        tabs_->closeEditor(editor);
    }
    tree_->removeSession(session);
    session->disconnect(this);
    keys_.remove(session);
    sessions_.erase(it);
    emit sessionsChanged();
    emit locationsChanged();
}

void CollectionWiring::flushAll() {
    for (const auto& session : sessions_) {
        session->flush();
    }
}

QStringList CollectionWiring::unsavedEdits(const CollectionSession* only) const {
    QStringList names;
    for (const auto& session : sessions_) {
        if (only != nullptr && session.get() != only) {
            continue;
        }
        names += session->unsavedRequestNames();
        for (RequestEditor* editor : tabs_->editorsIn(keyOf(session.get()))) {
            if (touchedOrphans_.contains(editor)) {
                names << QString::fromStdString(editor->item().name);
            }
        }
    }
    names.removeDuplicates();
    return names;
}

void CollectionWiring::openRequest(CollectionSession* session, const core::ItemPath& path) {
    if (find(session->directory()) != session) {
        return;
    }
    const core::RequestItem* item = core::findRequest(session->collection(), path);
    if (item == nullptr) {
        emit statusMessage("That request no longer exists");
        return;
    }
    // A new tab is told what it inherits (editorAdded).
    tabs_->openItem(keyOf(session), path, *item);
    emit locationsChanged();
}

void CollectionWiring::refreshInherited(CollectionSession* session, RequestEditor* only) {
    if (only != nullptr) {
        only->setInheritedSettings(inheritedAbove(session->collection(), tabs_->pathOf(only)));
        return;
    }
    for (RequestEditor* editor : tabs_->editorsIn(keyOf(session))) {
        refreshInherited(session, editor);
    }
}

void CollectionWiring::onEdited(RequestEditor* editor) {
    CollectionSession* session = sessionOf(editor);
    if (session == nullptr) {
        return;
    }
    // Every branch below ends with the tab's mark up to date.
    const auto refresh = qScopeGuard([this, session] { refreshUnsaved(session); });
    if (!orphans_.contains(editor)) {
        session->updateRequest(tabs_->pathOf(editor), editor->item());
        tabs_->setModified(editor, session->hasPendingSave());
        return;
    }
    if (failedRestores_.contains(editor)) {
        // The last attempt failed and nothing changed on disk since: do not reload and report
        // again on every keystroke.
        touchedOrphans_.insert(editor);
        tabs_->setModified(editor, true);
        return;
    }
    // The first edit in an orphaned tab puts its request back (`itemMoved` retargets the tab if
    // the slug had to change). While restoring, the editor is not judged by structureChanged.
    RequestEditor* const outer = restoring_;
    restoring_ = editor;
    const auto restored = session->restoreRequest(tabs_->pathOf(editor), editor->item());
    restoring_ = outer;
    if (!restored) {
        failedRestores_.insert(editor);   // until the tree changes again
        touchedOrphans_.insert(editor);   // its edits now exist only in the tab
        tabs_->setModified(editor, true); // the session reported why
        return;
    }
    orphans_.remove(editor);
    touchedOrphans_.remove(editor);
    failedRestores_.remove(editor);
    tabs_->setModified(editor, session->hasPendingSave());
    emit statusMessage(QString::fromStdString(editor->item().name) +
                       " was recreated from your edits");
    emit locationsChanged();
}

void CollectionWiring::onSaved(CollectionSession* session) {
    for (RequestEditor* editor : tabs_->editorsIn(keyOf(session))) {
        tabs_->setModified(editor, orphans_.contains(editor));
    }
    refreshUnsaved(session);
}

void CollectionWiring::refreshUnsaved(CollectionSession* session) {
    for (RequestEditor* editor : tabs_->editorsIn(keyOf(session))) {
        QString reason;
        if (orphans_.contains(editor)) {
            reason = QStringLiteral("the file was removed");
        } else if (session->hasPendingEdits(tabs_->pathOf(editor))) {
            reason = session->lastSaveError();
        }
        tabs_->setUnsavedReason(editor, reason);
    }
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `from` and `to` are the signal order
void CollectionWiring::onMoved(CollectionSession* session, const core::ItemPath& from,
                               const core::ItemPath& to) {
    const QString dir = keyOf(session);
    for (RequestEditor* editor : tabs_->editorsIn(dir)) {
        const core::ItemPath path = tabs_->pathOf(editor);
        if (!startsWith(path, from)) {
            continue;
        }
        core::ItemPath moved = to;
        moved.insert(moved.end(), path.begin() + static_cast<std::ptrdiff_t>(from.size()),
                     path.end());
        tabs_->retarget(dir, path, moved);
        if (const auto* item = core::findRequest(session->collection(), moved)) {
            editor->setIdentity(item->slug, item->name);
        }
        tabs_->refreshTitle(editor);
    }
    refreshInherited(session);
    emit locationsChanged();
}

void CollectionWiring::onRemoved(CollectionSession* session, const core::ItemPath& path) {
    for (RequestEditor* editor : tabs_->editorsIn(keyOf(session))) {
        if (editor != closing_ && startsWith(tabs_->pathOf(editor), path)) {
            orphans_.remove(editor);
            failedRestores_.remove(editor);
            tabs_->closeEditor(editor);
        }
    }
    emit locationsChanged();
}

void CollectionWiring::onChangedOnDisk(CollectionSession* session, const core::ItemPath& path) {
    RequestEditor* editor = tabs_->editorFor(keyOf(session), path);
    if (editor == nullptr || tabs_->isModified(editor)) {
        return; // a modified tab keeps its edits; the session reported the conflict
    }
    if (const auto* item = core::findRequest(session->collection(), path)) {
        editor->setItem(*item);
        tabs_->refreshTitle(editor);
    }
}

void CollectionWiring::onStructureChanged(CollectionSession* session) {
    failedRestores_.clear(); // something changed: a new attempt may succeed
    for (RequestEditor* editor : tabs_->editorsIn(keyOf(session))) {
        if (editor == closing_ || editor == restoring_) {
            continue;
        }
        const core::ItemPath path = tabs_->pathOf(editor);
        const core::RequestItem* item = core::findRequest(session->collection(), path);
        if (item == nullptr && !orphans_.contains(editor)) {
            orphans_.insert(editor);
            connect(editor, &QObject::destroyed, this, [this, editor] {
                orphans_.remove(editor);
                touchedOrphans_.remove(editor);
                failedRestores_.remove(editor);
            });
            tabs_->setModified(editor, true);
            emit statusMessage(QString::fromStdString(editor->item().name) +
                               " was removed on disk");
        } else if (item != nullptr && orphans_.remove(editor)) {
            // Back on disk. Edits made in the tab since it was orphaned win, as the session's
            // do; an untouched tab takes the file (its unsaved marker only meant "removed").
            if (touchedOrphans_.remove(editor)) {
                session->updateRequest(path, editor->item());
                tabs_->setModified(editor, session->hasPendingSave());
                emit statusMessage(QString::fromStdString(editor->item().name) +
                                   " is back on disk; your edits were kept");
            } else {
                editor->setItem(*item);
                tabs_->setModified(editor, false);
                tabs_->refreshTitle(editor);
            }
        }
    }
    refreshUnsaved(session);
    refreshInherited(session); // a folder's auth or defaults may have changed
    emit locationsChanged();   // the collection's name may have changed on disk
}

} // namespace mr::ui
