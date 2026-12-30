#include "import_into_open.h"

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"
#include "mr/openapi/import.h"
#include "mr/openapi/spec.h"
#include "mr/ui/collection_session.h"

#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace mr::ui::detail {

/// Reads and imports @p file; stops early once @p cancel is set (the result is then dropped).
ReadOutcome readSpec(const std::filesystem::path& file, const std::atomic<bool>& cancel) {
    ReadOutcome out;
    openapi::LoadLimits limits;
    limits.cancel = &cancel;
    openapi::LoadResult loaded = openapi::loadSpec(file, limits);
    if (!loaded.spec || cancel.load()) {
        out.error = loaded.error.empty() ? "Cancelled" : loaded.error;
        return out;
    }
    out.version = loaded.spec->version;
    out.warnings = std::move(loaded.warnings);
    openapi::ImportResult result = openapi::importSpec(*loaded.spec);
    out.warnings.insert(out.warnings.end(), result.warnings.begin(), result.warnings.end());
    out.result = std::move(result);
    return out;
}

namespace {

/// The text fields of @p auth that may hold `{{placeholders}}` (const when @p auth is).
template <class AuthT> auto authTextFields(AuthT& auth) {
    using Field = std::conditional_t<std::is_const_v<AuthT>, const std::string*, std::string*>;
    return std::vector<Field>{
        &auth.username,        &auth.password,          &auth.token,
        &auth.keyName,         &auth.keyValue,          &auth.oauth2.authUrl,
        &auth.oauth2.tokenUrl, &auth.oauth2.clientId,   &auth.oauth2.clientSecret,
        &auth.oauth2.scope,    &auth.oauth2.callbackUrl};
}

void addAuthPlaceholders(const core::Auth& auth, std::set<std::string, std::less<>>& names) {
    for (const std::string* field : authTextFields(auth)) {
        for (const core::Placeholder& p : core::findPlaceholders(*field)) {
            names.insert(p.name);
        }
    }
}

void addAuthPlaceholders(const core::Folder& folder, std::set<std::string, std::less<>>& names) {
    addAuthPlaceholders(folder.auth, names);
    for (const core::RequestItem& r : folder.requests) {
        addAuthPlaceholders(r.request.auth, names);
    }
    for (const core::Folder& f : folder.folders) {
        addAuthPlaceholders(f, names);
    }
}

/// The placeholder names used in the auth fields of @p imported: its own auth (on the root
/// folder too), its folders' and its requests'.
std::set<std::string, std::less<>> authVariableNames(const core::Collection& imported) {
    std::set<std::string, std::less<>> names;
    addAuthPlaceholders(imported.auth, names);
    addAuthPlaceholders(imported.root, names);
    return names;
}

/// Where the open collection already declares the imported variables, and how the imported
/// auth variables (secrets and every name an imported auth uses) are renamed so that none of them
/// takes a value the collection already has (`bearer_token` -> `bearer_token_2`, `username` ->
/// `username_2`, the importer's `_<n>` suffix scheme).
struct IntoOpenPlan {
    /// Imported auth variable name -> its new name.
    std::map<std::string, std::string, std::less<>> renames;
    /// Non-secret imported names the collection declares (or has a local-only current value of).
    QStringList kept;
    /// Non-secret imported names an environment declares (or has a local-only current value of).
    QStringList fromEnvironment;
};

IntoOpenPlan planIntoOpen(const core::Collection& target, const core::LocalState& local,
                          const core::Collection& imported) {
    std::set<std::string, std::less<>> inCollection;
    std::set<std::string, std::less<>> inEnvironment;
    for (const core::Variable& v : target.variables) {
        inCollection.insert(v.name);
    }
    for (const auto& entry : local.collection) {
        inCollection.insert(entry.first);
    }
    for (const core::Environment& e : target.environments) {
        for (const core::Variable& v : e.variables) {
            inEnvironment.insert(v.name);
        }
    }
    for (const auto& environment : local.environments) {
        for (const auto& entry : environment.second) {
            inEnvironment.insert(entry.first);
        }
    }
    std::set<std::string, std::less<>> taken = inCollection;
    taken.insert(inEnvironment.begin(), inEnvironment.end());
    for (const core::Variable& v : imported.variables) {
        taken.insert(v.name);
    }
    const auto authNames = authVariableNames(imported);
    IntoOpenPlan plan;
    for (const core::Variable& v : imported.variables) {
        const bool declared = inCollection.contains(v.name) || inEnvironment.contains(v.name);
        if ((v.secret || authNames.contains(v.name)) && declared) {
            // Drop a `_<digits>` suffix the importer may have added (`api_key_2`).
            std::string base = v.name;
            std::size_t digits = base.size();
            while (digits > 0 && base[digits - 1] >= '0' && base[digits - 1] <= '9') {
                --digits;
            }
            if (digits < base.size() && digits > 1 && base[digits - 1] == '_') {
                base.resize(digits - 1);
            }
            std::string candidate;
            for (int n = 2;; ++n) {
                candidate = base + "_" + std::to_string(n);
                if (!taken.contains(candidate)) {
                    break;
                }
            }
            taken.insert(candidate);
            plan.renames.emplace(v.name, candidate);
        } else if (inCollection.contains(v.name)) {
            plan.kept << QString::fromStdString(v.name);
        } else if (inEnvironment.contains(v.name)) {
            plan.fromEnvironment << QString::fromStdString(v.name);
        }
    }
    return plan;
}

/// Replaces every `{{old}}` in @p text whose name @p renames maps by `{{new}}`, in one pass.
void renamePlaceholders(std::string& text,
                        const std::map<std::string, std::string, std::less<>>& renames) {
    std::string out;
    std::size_t at = 0;
    for (const core::Placeholder& p : core::findPlaceholders(text)) {
        const auto found = renames.find(p.name);
        if (found == renames.end()) {
            continue;
        }
        out.append(text, at, p.begin - at);
        out += "{{" + found->second + "}}";
        at = p.end;
    }
    out.append(text, at, std::string::npos);
    text = std::move(out);
}

void renamePlaceholders(core::Auth& auth,
                        const std::map<std::string, std::string, std::less<>>& renames) {
    for (std::string* field : authTextFields(auth)) {
        renamePlaceholders(*field, renames);
    }
}

/// Renames the placeholders of every auth in @p folder and below (folders and requests).
void renamePlaceholders(core::Folder& folder,
                        const std::map<std::string, std::string, std::less<>>& renames) {
    renamePlaceholders(folder.auth, renames);
    for (core::RequestItem& r : folder.requests) {
        renamePlaceholders(r.request.auth, renames);
    }
    for (core::Folder& f : folder.folders) {
        renamePlaceholders(f, renames);
    }
}

} // namespace

QStringList intoOpenNotes(const CollectionSession& session, const openapi::ImportResult& result) {
    QStringList notes;
    const core::Collection& imported = result.collection;
    const IntoOpenPlan plan = planIntoOpen(session.collection(), session.localState(), imported);
    if (!plan.kept.isEmpty()) {
        notes << "Kept the collection's value for: " + plan.kept.join(", ") + ".";
    }
    if (!plan.fromEnvironment.isEmpty()) {
        notes << "The environment's value is used for: " + plan.fromEnvironment.join(", ") + ".";
    }
    if (!plan.renames.empty()) {
        QStringList renamed;
        for (const auto& [from, to] : plan.renames) {
            renamed << QString::fromStdString(from) + " to " + QString::fromStdString(to);
        }
        notes << "Renamed auth variables the collection already uses: " + renamed.join(", ") + ".";
    }
    if (!imported.environments.empty()) {
        notes << "The spec's servers are not added as environments; use Import as a new "
                 "collection to get them.";
    }
    return notes;
}

IntoOpenOutcome importIntoOpen(CollectionSession& session, const openapi::ImportResult& result,
                               const core::ItemPath& parent) {
    IntoOpenOutcome out;
    const core::Collection& imported = result.collection;
    out.notes = intoOpenNotes(session, result); // before the import adds the variables
    const IntoOpenPlan plan = planIntoOpen(session.collection(), session.localState(), imported);
    core::Folder folder = imported.root;
    folder.name = imported.name;
    // Requests that inherit get the spec's auth, not the open collection's.
    folder.auth = imported.auth;
    folder.defaults = imported.defaults;
    folder.preRequestScript.clear();
    folder.testScript.clear();
    // The spec's credentials never take a value the open collection already has for its own API.
    renamePlaceholders(folder, plan.renames);
    std::vector<core::Variable> variables = imported.variables;
    for (core::Variable& v : variables) {
        if (const auto found = plan.renames.find(v.name); found != plan.renames.end()) {
            v.name = found->second;
        }
    }
    QString problem;
    const QMetaObject::Connection watch =
        QObject::connect(&session, &CollectionSession::problem,
                         [&problem](const QString& message) { problem = message; });
    out.path = session.importFolder(parent, std::move(folder), variables);
    QObject::disconnect(watch);
    if (!out.path) {
        out.error = QString("Could not import into \"%1\": %2")
                        .arg(QString::fromStdString(session.collection().name),
                             problem.isEmpty() ? QString("the collection folder is not available")
                                               : problem);
    }
    return out;
}

} // namespace mr::ui::detail
