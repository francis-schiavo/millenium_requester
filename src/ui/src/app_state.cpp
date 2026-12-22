#include "mr/ui/app_state.h"

#include <QSettings>

namespace mr::ui {

namespace {

constexpr auto kCollections = "collections/open";
constexpr auto kTabs = "tabs/open";
constexpr auto kActive = "tabs/active";

} // namespace

AppState::AppState(QSettings& settings) : settings_(settings) {}

void AppState::save(const SavedState& state) {
    QStringList tabs;
    for (const OpenTab& tab : state.tabs) {
        tabs << tab.collectionDir + '|' + tab.itemPath;
    }
    settings_.setValue(kCollections, state.collections);
    settings_.setValue(kTabs, tabs);
    settings_.setValue(kActive, state.activeTab);
    settings_.sync();
}

void AppState::saveCollections(const QStringList& collections) {
    settings_.setValue(kCollections, collections);
    settings_.sync();
}

SavedState AppState::load() const {
    SavedState state;
    state.collections = settings_.value(kCollections).toStringList();
    // A one-element list may come back as a plain string from some backends; toStringList copes.
    for (const QString& entry : settings_.value(kTabs).toStringList()) {
        const qsizetype bar = entry.lastIndexOf('|');
        if (bar <= 0 || bar == entry.size() - 1) {
            continue;
        }
        state.tabs.push_back({.collectionDir = entry.left(bar), .itemPath = entry.mid(bar + 1)});
    }
    const int active = settings_.value(kActive, -1).toInt();
    state.activeTab = active >= 0 && active < state.tabs.size() ? active : -1;
    return state;
}

} // namespace mr::ui
