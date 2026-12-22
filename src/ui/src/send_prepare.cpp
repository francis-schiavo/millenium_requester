#include "send_prepare.h"

#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QUrl>
#include <algorithm>
#include <filesystem>

namespace mr::ui::detail {

namespace {

namespace fs = std::filesystem;

/// `path` (UTF-8, '/' separators) against `dir`, in native form; unchanged when it is absolute.
std::string absolutePath(const std::string& path, const QString& dir) {
    if (path.empty() || dir.isEmpty()) {
        return path;
    }
    const fs::path relative{std::u8string(path.begin(), path.end())};
    if (relative.has_root_name() || relative.has_root_directory()) {
        return path;
    }
    fs::path joined = fs::path(dir.toStdU16String()) / relative;
    joined.make_preferred();
    const std::u8string text = joined.u8string();
    return {text.begin(), text.end()};
}

} // namespace

void absolutizePaths(core::Request& request, const QString& collectionDir) {
    request.body.filePath = absolutePath(request.body.filePath, collectionDir);
    for (core::FormField& field : request.body.fields) {
        if (field.isFile) {
            field.value = absolutePath(field.value, collectionDir);
        }
    }
}

void absolutizePaths(core::Options& options, const QString& collectionDir) {
    if (options.clientCert) {
        options.clientCert = absolutePath(*options.clientCert, collectionDir);
    }
    if (options.clientKey) {
        options.clientKey = absolutePath(*options.clientKey, collectionDir);
    }
}

http::SendOptions toSendOptions(const core::Options& options) {
    http::SendOptions out;
    out.followRedirects = options.followRedirects.value_or(true);
    out.timeout = std::chrono::milliseconds(std::max(0, options.timeoutMs.value_or(30000)));
    out.verifyTls = options.verifyTls.value_or(true);
    out.clientCert = options.clientCert.value_or("");
    out.clientKey = options.clientKey.value_or("");
    out.clientKeyPassphrase = options.clientKeyPassphrase.value_or("");
    switch (options.proxy.value_or(core::ProxyMode::System)) {
    case core::ProxyMode::System:
        out.proxy = http::SendOptions::Proxy::System;
        break;
    case core::ProxyMode::None:
        out.proxy = http::SendOptions::Proxy::None;
        break;
    case core::ProxyMode::Manual:
        out.proxy = http::SendOptions::Proxy::Manual;
        out.proxyUrl = options.proxyUrl.value_or("");
        break;
    }
    return out;
}

void useSystemProxy(http::SendOptions& options, const std::string& url) {
    if (options.proxy != http::SendOptions::Proxy::System) {
        return;
    }
    const QString text = QString::fromUtf8(url.data(), static_cast<qsizetype>(url.size()));
    QUrl target = QUrl::fromUserInput(text);
    if (!target.isValid()) {
        return;
    }
    const QList<QNetworkProxy> proxies =
        QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(target));
    if (proxies.isEmpty()) {
        return;
    }
    const QNetworkProxy& first = proxies.first();
    const bool http =
        first.type() == QNetworkProxy::HttpProxy || first.type() == QNetworkProxy::HttpCachingProxy;
    if (!http || first.hostName().isEmpty()) {
        return;
    }
    QUrl proxyUrl;
    proxyUrl.setScheme("http");
    proxyUrl.setHost(first.hostName());
    if (first.port() != 0) {
        proxyUrl.setPort(first.port());
    }
    if (!first.user().isEmpty()) {
        proxyUrl.setUserName(first.user());
        proxyUrl.setPassword(first.password());
    }
    options.proxy = http::SendOptions::Proxy::Manual;
    options.proxyUrl = proxyUrl.toString(QUrl::FullyEncoded).toStdString();
}

} // namespace mr::ui::detail
