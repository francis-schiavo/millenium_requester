#include "mr/ui/cookie_jars.h"

#include "mr/core/cookies.h"
#include "mr/storage/app_data.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::ui {
namespace {

constexpr int kSaveDelayMs = 1000;

std::string keyOf(const QString& collectionKey, const QString& envSlug) {
    const QByteArray dir = collectionKey.toUtf8();
    const QByteArray env = envSlug.isEmpty() ? QByteArray("-") : envSlug.toUtf8();
    return storage::cookieJarKey(
        std::string_view(dir.constData(), static_cast<size_t>(dir.size())),
        std::string_view(env.constData(), static_cast<size_t>(env.size())));
}

bool sameCookie(const core::Cookie& a, const core::Cookie& b) {
    return a.domain == b.domain && a.path == b.path && a.name == b.name;
}

std::filesystem::path fileIn(const std::filesystem::path& directory, const std::string& key) {
    return directory / (key + ".json");
}

} // namespace

CookieJars::CookieJars(std::filesystem::path directory, QObject* parent)
    : QObject(parent), directory_(std::move(directory)) {
    timer_.setSingleShot(true);
    timer_.setInterval(kSaveDelayMs);
    connect(&timer_, &QTimer::timeout, this, &CookieJars::flush);
}

CookieJars::~CookieJars() { flush(); }

std::filesystem::path CookieJars::fileFor(const QString& collectionKey,
                                          const QString& envSlug) const {
    return fileIn(directory_, keyOf(collectionKey, envSlug));
}

CookieJars::Jar& CookieJars::load(const QString& collectionKey, const QString& envSlug) {
    const std::string key = keyOf(collectionKey, envSlug);
    if (const auto it = jars_.find(key); it != jars_.end()) {
        return it->second;
    }
    Jar jar{.collectionKey = collectionKey, .envSlug = envSlug, .cookies = {}};
    std::string error;
    jar.cookies = storage::loadCookieJar(fileIn(directory_, key), error);
    if (!error.empty()) {
        jar.blocked = true; // kept as it is; reported once, here
        emit problem(QString::fromStdString(error));
    }
    return jars_.emplace(key, std::move(jar)).first->second;
}

const std::vector<core::Cookie>& CookieJars::jarFor(const QString& collectionKey,
                                                    const QString& envSlug) {
    return load(collectionKey, envSlug).cookies;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): `sent` then `received`, documented
void CookieJars::merge(const QString& collectionKey, const QString& envSlug,
                       const std::vector<core::Cookie>& sent,
                       const std::vector<core::Cookie>& received) {
    Jar& jar = load(collectionKey, envSlug);
    const std::vector<core::Cookie> before = jar.cookies;
    // Only what this request changed relative to what it was sent: another request may have
    // rotated or deleted other cookies (or the same ones) since, and keeps its changes.
    for (const core::Cookie& old : sent) {
        const bool kept = std::ranges::any_of(
            received, [&](const core::Cookie& c) { return sameCookie(c, old); });
        if (!kept) {
            std::erase_if(jar.cookies, [&](const core::Cookie& c) { return sameCookie(c, old); });
        }
    }
    for (const core::Cookie& c : received) {
        const bool unchanged = std::ranges::any_of(
            sent, [&](const core::Cookie& old) { return sameCookie(old, c) && old == c; });
        if (unchanged) {
            continue;
        }
        const auto it = std::ranges::find_if(
            jar.cookies, [&](const core::Cookie& existing) { return sameCookie(existing, c); });
        if (it != jar.cookies.end()) {
            *it = c;
        } else {
            jar.cookies.push_back(c);
        }
    }
    if (jar.cookies == before) {
        return;
    }
    jar.dirty = true;
    timer_.start();
    emit changed(collectionKey, envSlug);
}
// NOLINTEND(bugprone-easily-swappable-parameters)

void CookieJars::removeAt(const QString& collectionKey, const QString& envSlug, int index) {
    Jar& jar = load(collectionKey, envSlug);
    if (index < 0 || static_cast<size_t>(index) >= jar.cookies.size()) {
        return;
    }
    jar.cookies.erase(jar.cookies.begin() + index);
    jar.dirty = true;
    save(jar, true);
    emit changed(collectionKey, envSlug);
}

void CookieJars::clear(const QString& collectionKey, const QString& envSlug) {
    Jar& jar = load(collectionKey, envSlug);
    jar.cookies.clear();
    jar.dirty = true;
    save(jar, true);
    emit changed(collectionKey, envSlug);
}

void CookieJars::rename(const QString& collectionKey, const QString& oldSlug,
                        const QString& newSlug) {
    const auto oldFile = fileFor(collectionKey, oldSlug);
    const auto newFile = fileFor(collectionKey, newSlug);
    std::error_code ec;
    if (oldFile == newFile) {
        return;
    }
    flush(); // pending changes of both jars go to their files first
    if (std::filesystem::exists(newFile, ec)) {
        return; // never overwrite a jar (checked after the flush, which may have written it)
    }
    if (!std::filesystem::exists(oldFile, ec)) {
        return; // nothing saved under the old name
    }
    Jar& old = load(collectionKey, oldSlug);
    if (old.blocked) {
        return;
    }
    const QByteArray dir = collectionKey.toUtf8();
    const QByteArray env = newSlug.toUtf8();
    std::string error;
    if (!storage::saveCookieJar(newFile,
                                std::string_view(dir.constData(), static_cast<size_t>(dir.size())),
                                std::string_view(env.constData(), static_cast<size_t>(env.size())),
                                old.cookies, error)) {
        emit problem(QString::fromStdString(error));
        return;
    }
    // The file the app wrote itself; when it stays, the old name would show these cookies again.
    std::filesystem::remove(oldFile, ec);
    if (ec || std::filesystem::exists(oldFile, ec)) {
        emit problem("The old cookie file " + QString::fromStdU16String(oldFile.u16string()) +
                     " could not be removed; delete it by hand");
    }
    // The jar moves as it is in memory, so cookies that are not saved to disk (session cookies)
    // stay too.
    Jar moved = std::move(old);
    moved.envSlug = newSlug;
    jars_.erase(keyOf(collectionKey, oldSlug));
    jars_.insert_or_assign(keyOf(collectionKey, newSlug), std::move(moved));
    emit changed(collectionKey, oldSlug);
    emit changed(collectionKey, newSlug);
}

void CookieJars::flush() {
    timer_.stop();
    for (auto& entry : jars_) {
        if (entry.second.dirty) {
            save(entry.second);
        }
    }
}

void CookieJars::save(Jar& jar, bool byUser) {
    jar.dirty = false;
    if (jar.blocked) {
        if (byUser) {
            emit problem(
                "The cookie file " +
                QString::fromStdU16String(fileFor(jar.collectionKey, jar.envSlug).u16string()) +
                " cannot be read and was left alone; this change is not saved");
        }
        return; // the file on disk is not ours to overwrite; the jar lives in memory
    }
    const QByteArray dir = jar.collectionKey.toUtf8();
    const QByteArray env = jar.envSlug.toUtf8();
    std::string error;
    if (!storage::saveCookieJar(fileFor(jar.collectionKey, jar.envSlug),
                                std::string_view(dir.constData(), static_cast<size_t>(dir.size())),
                                std::string_view(env.constData(), static_cast<size_t>(env.size())),
                                jar.cookies, error)) {
        emit problem(QString::fromStdString(error));
    }
}

} // namespace mr::ui
