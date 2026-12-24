#include "send_prepare.h"

#include "mr/core/inherit.h"

#include <QStringList>
#include <algorithm>
#include <filesystem>
#include <optional>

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

SendContext ownSendContext(const core::Request& request) {
    SendContext context;
    context.auth = request.auth;
    if (context.auth.kind == core::AuthKind::Inherit) {
        context.auth = core::Auth{};
        context.auth.kind = core::AuthKind::None;
    }
    context.options = request.options;
    return context;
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

QString refusalMessage(const PreparedRequest& prepared) {
    if (!prepared.missingSecrets.empty()) {
        QStringList names;
        for (const std::string& name : prepared.missingSecrets) {
            names << "\"" + QString::fromStdString(name) + "\"";
        }
        const bool several = names.size() > 1;
        return QString("Secret variable%1 %2 ha%3 no value on this machine; set %4 current value "
                       "in Environment \u203a Manage Environments")
            .arg(several ? "s" : "", names.join(", "), several ? "ve" : "s",
                 several ? "their" : "its");
    }
    if (!prepared.unresolved.empty()) {
        QStringList names;
        for (const std::string& name : prepared.unresolved) {
            names << QString::fromStdString(name);
        }
        return "Unresolved variable: " + names.join(", ");
    }
    if (!prepared.badHeader.empty()) {
        return "Header \"" + shownHeaderName(prepared.badHeader) +
               "\" contains a line break; not sent" +
               (prepared.badHeaderUsesVariables ? " (check the variables it uses)" : "");
    }
    return {};
}

QString shownHeaderName(const std::string& name) {
    QString shown = QString::fromStdString(name);
    shown.replace(QStringLiteral("\r\n"), QStringLiteral("\u23CE"));
    for (const QChar ch : {QChar('\r'), QChar('\n'), QChar('\0')}) {
        shown.replace(ch, QStringLiteral("\u23CE"));
    }
    return shown;
}

PreparedRequest prepareRequest(const core::Request& request, const core::VariableScopes& scopes,
                               const core::Auth& effectiveAuth,
                               const core::Options& effectiveOptions, const QString& collectionDir,
                               const std::vector<std::string>& secretNames) {
    PreparedRequest out;
    out.request = core::resolveRequest(request, scopes, out.unresolved);
    // OAuth 2.0 is resolved field by field by the send's OAuth 2.0 step (`oauth2Step`): a valid
    // stored token is sent even when the client secret has no value here.
    const core::Auth auth = effectiveAuth.kind == core::AuthKind::OAuth2
                                ? effectiveAuth
                                : core::resolveAuth(effectiveAuth, scopes, out.unresolved);
    out.options = effectiveOptions;
    // The proxy URL only counts (and is only resolved) in Manual mode.
    const bool manualProxy = out.options.proxy == core::ProxyMode::Manual;
    for (std::optional<std::string>* text :
         {&out.options.proxyUrl, &out.options.clientCert, &out.options.clientKey,
          &out.options.clientKeyPassphrase}) {
        if (text->has_value() && (text != &out.options.proxyUrl || manualProxy)) {
            core::Resolved r = core::resolveVariables(**text, scopes);
            for (std::string& name : r.unresolved) {
                if (std::ranges::find(out.unresolved, name) == out.unresolved.end()) {
                    out.unresolved.push_back(std::move(name));
                }
            }
            *text = std::move(r.text);
        }
    }
    for (const std::string& name : out.unresolved) {
        if (std::ranges::find(secretNames, name) != secretNames.end()) {
            out.missingSecrets.push_back(name);
        }
    }
    core::applyAuth(out.request, auth);
    const auto hasControl = [](const std::string& text) {
        return std::ranges::any_of(text,
                                   [](char ch) { return ch == '\r' || ch == '\n' || ch == '\0'; });
    };
    const auto usesVariable = [](const std::string& text) {
        return text.find("{{") != std::string::npos;
    };
    for (std::size_t i = 0; i < out.request.headers.size(); ++i) {
        const core::Header& header = out.request.headers[i];
        if (header.enabled && (hasControl(header.name) || hasControl(header.value))) {
            out.badHeader = header.name;
            // Resolving keeps the typed headers in place; the auth's come after them.
            if (i < request.headers.size()) {
                out.badHeaderUsesVariables =
                    usesVariable(request.headers[i].name) || usesVariable(request.headers[i].value);
            } else {
                out.badHeaderUsesVariables =
                    usesVariable(effectiveAuth.username) || usesVariable(effectiveAuth.password) ||
                    usesVariable(effectiveAuth.token) || usesVariable(effectiveAuth.keyName) ||
                    usesVariable(effectiveAuth.keyValue);
            }
            break;
        }
    }
    absolutizePaths(out.request, collectionDir);
    absolutizePaths(out.options, collectionDir);
    return out;
}

void addJarCookies(core::Request& request, const std::vector<core::Cookie>& cookies,
                   std::int64_t now) {
    const std::string header = core::cookieHeaderFor(request.url, cookies, now);
    if (!header.empty()) {
        request.headers.push_back({"Cookie", header, true});
    }
}

http::SendOptions tokenRequestOptions(const core::Options& effective,
                                      const core::VariableScopes& scopes,
                                      const QString& collectionDir) {
    const PreparedRequest prepared =
        prepareRequest(core::Request{}, scopes, core::noAuth(), effective, collectionDir);
    return toSendOptions(prepared.options);
}

} // namespace mr::ui::detail
