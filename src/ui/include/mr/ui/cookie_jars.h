/// @file
/// The cookie jars of the app: one per collection and environment, plus one for scratch tabs.
#pragma once

#include "mr/core/cookies.h"

#include <QObject>
#include <QString>
#include <QTimer>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace mr::ui {

/// Holds every jar in memory, loads each from `<dir>/<key>.json` the first time it is asked for
/// and saves changed ones one second after the last change (at once for the user's own Delete and
/// Clear, and in the destructor). Session cookies live in memory only. A jar file that cannot be
/// read is kept untouched: it is reported once through `problem` and never overwritten, while
/// the jar works in memory. Not thread-safe: used on the UI thread; requests receive copies.
class CookieJars : public QObject {
    Q_OBJECT
  public:
    /// Jars live in `directory` (`<dataDir>/cookies`; created when the first file is written).
    explicit CookieJars(std::filesystem::path directory, QObject* parent = nullptr);

    /// Saves what is pending.
    ~CookieJars() override;

    CookieJars(const CookieJars&) = delete;
    CookieJars& operator=(const CookieJars&) = delete;
    CookieJars(CookieJars&&) = delete;
    CookieJars& operator=(CookieJars&&) = delete;

    /// The cookies of the jar of `collectionKey` (the canonical collection folder; empty for
    /// scratch tabs) under the environment `envSlug` (empty for none). Valid until the next
    /// change of that jar.
    [[nodiscard]] const std::vector<core::Cookie>& jarFor(const QString& collectionKey,
                                                          const QString& envSlug);

    /// Merges the outcome of a request into a jar: every cookie of `received` replaces or adds
    /// the cookie with the same domain, path and name, and a cookie that was in `sent` but is not
    /// in `received` (the server expired it) is removed. Other cookies stay, so two requests
    /// finishing at about the same time do not lose each other's cookies.
    void merge(const QString& collectionKey, const QString& envSlug,
               const std::vector<core::Cookie>& sent, const std::vector<core::Cookie>& received);

    /// Removes the cookie at `index` of the jar (as `jarFor` lists it) and saves at once.
    void removeAt(const QString& collectionKey, const QString& envSlug, int index);

    /// Empties the jar and saves at once (the file stays, with no cookies).
    void clear(const QString& collectionKey, const QString& envSlug);

    /// An environment was renamed: moves the jar of `oldSlug` to `newSlug` (its file is written
    /// under the new key and the old file removed) when the old jar exists and was read, and the
    /// new one has no file. Otherwise both stay as they are.
    void rename(const QString& collectionKey, const QString& oldSlug, const QString& newSlug);

    /// Saves every jar with unsaved changes now.
    void flush();

    /// The file of a jar.
    [[nodiscard]] std::filesystem::path fileFor(const QString& collectionKey,
                                                const QString& envSlug) const;

  signals:
    /// The jar of this collection and environment changed.
    void changed(QString collectionKey, QString envSlug);
    /// A jar file could not be read or written; a one-line message for the status bar.
    void problem(QString message);

  private:
    struct Jar {
        QString collectionKey;
        QString envSlug;
        std::vector<core::Cookie> cookies;
        bool dirty = false;
        /// The file exists but could not be read: never overwritten.
        bool blocked = false;
    };

    Jar& load(const QString& collectionKey, const QString& envSlug);
    /// Writes `jar` if it is dirty; `byUser` makes an unwritable (blocked) jar say so.
    void save(Jar& jar, bool byUser = false);

    std::filesystem::path directory_;
    std::map<std::string, Jar> jars_;
    QTimer timer_;
};

} // namespace mr::ui
