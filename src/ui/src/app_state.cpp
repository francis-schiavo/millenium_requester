#include "mr/ui/app_state.h"

#include "collection_wiring.h"

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QSettings>

namespace mr::ui {

namespace {

constexpr auto kCollections = "collections/open";
constexpr auto kTabDirs = "tabs/dirs";
constexpr auto kTabPaths = "tabs/paths";
constexpr auto kOldTabs = "tabs/open"; // "dir|path" strings, read when the lists are absent
constexpr auto kRecent = "recent/collections";
constexpr auto kActive = "tabs/active";
constexpr auto kActiveEnvironments = "environments/active/";

/// The settings key of a collection: its cleaned path, percent-encoded so that `/` and `\`
/// do not become settings groups.
QString environmentKey(const QString& collectionKey) {
    return QString::fromLatin1(kActiveEnvironments) +
           QString::fromLatin1(QDir::cleanPath(collectionKey).toUtf8().toPercentEncoding());
}

} // namespace

AppState::AppState(QSettings& settings) : settings_(settings) {}

void AppState::save(const SavedState& state) {
    QStringList dirs;
    QStringList paths;
    for (const OpenTab& tab : state.tabs) {
        dirs << tab.collectionDir;
        paths << tab.itemPath;
    }
    settings_.setValue(kCollections, state.collections);
    settings_.setValue(kTabDirs, dirs);
    settings_.setValue(kTabPaths, paths);
    settings_.remove(kOldTabs);
    settings_.setValue(kActive, state.activeTab);
    settings_.sync();
}

void AppState::saveCollections(const QStringList& collections) {
    settings_.setValue(kCollections, collections);
    settings_.sync();
}

QString AppState::activeEnvironment(const QString& collectionKey) const {
    return settings_.value(environmentKey(collectionKey)).toString();
}

void AppState::setActiveEnvironment(const QString& collectionKey, const QString& slug) {
    if (slug.isEmpty()) {
        settings_.remove(environmentKey(collectionKey));
    } else {
        settings_.setValue(environmentKey(collectionKey), slug);
    }
    settings_.sync();
}

QStringList AppState::recentCollections() const {
    QStringList recent = settings_.value(kRecent).toStringList();
    recent.removeAll(QString());
    while (recent.size() > kMaxRecentCollections) {
        recent.removeLast();
    }
    return recent;
}

void AppState::addRecentCollection(const QString& dir) {
    const QString key = CollectionWiring::key(dir);
    QStringList recent = recentCollections();
    for (qsizetype i = recent.size() - 1; i >= 0; --i) {
        if (CollectionWiring::key(recent[i]) == key) {
            recent.removeAt(i);
        }
    }
    // The list shows the path the user opened; the canonical key only decides what is the same.
    recent.prepend(QDir::cleanPath(QFileInfo(dir).absoluteFilePath()));
    while (recent.size() > kMaxRecentCollections) {
        recent.removeLast();
    }
    settings_.setValue(kRecent, recent);
    settings_.sync();
}

void AppState::forgetRecentCollections(const QStringList& dirs) {
    QStringList keys;
    for (const QString& dir : dirs) {
        keys << CollectionWiring::key(dir);
    }
    QStringList recent = recentCollections();
    for (qsizetype i = recent.size() - 1; i >= 0; --i) {
        if (keys.contains(CollectionWiring::key(recent[i]))) {
            recent.removeAt(i);
        }
    }
    settings_.setValue(kRecent, recent);
    settings_.sync();
}

void AppState::clearRecentCollections() {
    settings_.remove(kRecent);
    settings_.sync();
}

SavedState AppState::load() const {
    SavedState state;
    state.collections = settings_.value(kCollections).toStringList();
    // A one-element list may come back as a plain string from some backends; toStringList copes.
    if (settings_.contains(kTabDirs)) {
        const QStringList dirs = settings_.value(kTabDirs).toStringList();
        const QStringList paths = settings_.value(kTabPaths).toStringList();
        for (qsizetype i = 0; i < dirs.size() && i < paths.size(); ++i) {
            if (!dirs[i].isEmpty() && !paths[i].isEmpty()) {
                state.tabs.push_back({.collectionDir = dirs[i], .itemPath = paths[i]});
            }
        }
    } else {
        for (const QString& entry : settings_.value(kOldTabs).toStringList()) {
            const qsizetype bar = entry.lastIndexOf('|');
            if (bar <= 0 || bar == entry.size() - 1) {
                continue;
            }
            state.tabs.push_back(
                {.collectionDir = entry.left(bar), .itemPath = entry.mid(bar + 1)});
        }
    }
    const int active = settings_.value(kActive, -1).toInt();
    state.activeTab = active >= 0 && active < state.tabs.size() ? active : -1;
    return state;
}

} // namespace mr::ui
