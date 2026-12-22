/// @file
/// What the app remembers between runs: open collections, open tabs, the active tab.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

class QSettings;

namespace mr::ui {

/// One saved tab: the request `itemPath` (slugs joined by `/`) of the collection in
/// `collectionDir`.
struct OpenTab {
    QString collectionDir; ///< Absolute, cleaned collection folder.
    QString itemPath;      ///< Slugs joined by '/'.

    /// Member-wise comparison.
    bool operator==(const OpenTab&) const = default;
};

/// The restorable part of the app state.
struct SavedState {
    QStringList collections; ///< Absolute, cleaned folders of the open collections.
    QList<OpenTab> tabs;     ///< Open tabs backed by a collection request (scratch tabs excluded).
    int activeTab = -1;      ///< Index into `tabs`; -1 when the active tab was a scratch tab.
};

/// Reads and writes `SavedState` in `QSettings` (keys `collections/open`, `tabs/dirs` and
/// `tabs/paths` as parallel lists, `tabs/active`). The older `tabs/open` list of `dir|path`
/// strings is read when the parallel lists are absent and removed by the next `save`.
class AppState {
  public:
    /// Uses `settings`, which must outlive this object.
    explicit AppState(QSettings& settings);

    /// Replaces the whole saved state and syncs it to storage.
    void save(const SavedState& state);

    /// Replaces only the saved list of open collections, keeping the saved tabs.
    void saveCollections(const QStringList& collections);

    /// The slug of the active environment remembered for the collection in `collectionKey` (its
    /// canonical directory, as `CollectionWiring::key(dir)` gives it); empty for none. Kept in the
    /// settings group `environments/active`, not in the collection.
    [[nodiscard]] QString activeEnvironment(const QString& collectionKey) const;

    /// Remembers `slug` as the active environment of `collectionKey`; an empty slug forgets it.
    void setActiveEnvironment(const QString& collectionKey, const QString& slug);

    /// The folders opened most recently, newest first (at most `kMaxRecentCollections`), as the
    /// user opened them (cleaned absolute path, not resolved). Kept in the settings key
    /// `recent/collections`.
    [[nodiscard]] QStringList recentCollections() const;

    /// Puts `dir` at the front of the recent list; an entry for the same folder (by canonical
    /// path) moves instead of repeating, and the list is cut to `kMaxRecentCollections`.
    void addRecentCollection(const QString& dir);

    /// Removes the entries in `dirs` (compared by canonical path) from the recent list.
    void forgetRecentCollections(const QStringList& dirs);

    /// Empties the recent list.
    void clearRecentCollections();

    /// How many folders the recent list keeps.
    static constexpr int kMaxRecentCollections = 10;

    /// The saved state; malformed entries are dropped, `activeTab` is -1 unless it is valid.
    [[nodiscard]] SavedState load() const;

  private:
    QSettings& settings_;
};

} // namespace mr::ui
