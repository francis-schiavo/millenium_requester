#include "collection_wiring_scripts.h"

#include "collection_wiring.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/scripting/script.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/request_controller.h"

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QString>
#include <QVariant>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

namespace detail {

namespace {

constexpr int kDefaultTimeLimitMs = 5000;
constexpr int kDefaultMemoryLimitMb = 64;

std::string hookWord(ScriptHook hook) {
    return hook == ScriptHook::PreRequest ? "pre-request" : "tests";
}

std::string hookSuffix(ScriptHook hook) {
    return hook == ScriptHook::PreRequest ? ".pre.js" : ".test.js";
}

const std::string& scriptOf(const core::Folder& folder, ScriptHook hook) {
    return hook == ScriptHook::PreRequest ? folder.preRequestScript : folder.testScript;
}

const std::string& scriptOf(const core::RequestItem& item, ScriptHook hook) {
    return hook == ScriptHook::PreRequest ? item.preRequestScript : item.testScript;
}

void add(std::vector<scripting::ScriptSource>& chain, std::string origin, std::string fileName,
         const std::string& code) {
    if (!code.empty()) {
        chain.push_back(
            {.origin = std::move(origin), .fileName = std::move(fileName), .code = code});
    }
}

int clampedSetting(const QSettings* settings, const char* key, int fallback, int low, int high) {
    if (settings == nullptr) {
        return fallback;
    }
    bool ok = false;
    const int value = settings->value(key, fallback).toInt(&ok);
    return ok ? std::clamp(value, low, high) : fallback;
}

} // namespace

std::vector<scripting::ScriptSource> scriptChain(const core::Collection* collection,
                                                 const core::ItemPath& path,
                                                 const core::RequestItem& own, ScriptHook hook) {
    std::vector<scripting::ScriptSource> chain;
    const std::string suffix = hookSuffix(hook);
    std::string dir; // collection-relative, with a trailing '/'
    if (collection != nullptr) {
        add(chain, "Collection " + hookWord(hook), "_collection" + suffix,
            scriptOf(collection->root, hook));
        const core::Folder* folder = &collection->root;
        for (std::size_t i = 0; folder != nullptr && i + 1 < path.size(); ++i) {
            const core::Folder* next = nullptr;
            for (const core::Folder& child : folder->folders) {
                if (child.slug == path[i]) {
                    next = &child;
                    break;
                }
            }
            folder = next;
            if (folder != nullptr) {
                dir += folder->slug;
                dir += '/';
                std::string origin = "Folder \"";
                origin += folder->name;
                origin += "\" ";
                origin += hookWord(hook);
                std::string fileName = dir;
                fileName += "_folder";
                fileName += suffix;
                add(chain, std::move(origin), std::move(fileName), scriptOf(*folder, hook));
            }
        }
    }
    std::string stem = !path.empty() ? path.back() : own.slug;
    if (stem.empty()) {
        stem = "request";
    }
    add(chain, "Request " + hookWord(hook), dir + stem + suffix, scriptOf(own, hook));
    return chain;
}

scripting::ScriptLimits scriptLimits(const QSettings* settings) {
    scripting::ScriptLimits limits;
    limits.wallTime = std::chrono::milliseconds(
        clampedSetting(settings, "scripts/timeLimitMs", kDefaultTimeLimitMs, 1000, 300000));
    limits.memoryBytes = static_cast<std::size_t>(clampedSetting(settings, "scripts/memoryLimitMb",
                                                                 kDefaultMemoryLimitMb, 8, 1024)) *
                         1024 * 1024;
    return limits;
}

} // namespace detail

void CollectionWiring::setGlobalsEditor(
    std::function<std::string(const std::vector<core::VariableEdit>&)> editor) {
    globalsEditor_ = std::move(editor);
}

void CollectionWiring::fillScripts(SendContext& context, CollectionSession* session,
                                   const core::ItemPath& path, const core::RequestItem& own,
                                   const std::optional<std::string>& env) {
    const core::Collection* collection = session != nullptr ? &session->collection() : nullptr;
    context.preScripts = detail::scriptChain(collection, path, own, detail::ScriptHook::PreRequest);
    context.testScripts = detail::scriptChain(collection, path, own, detail::ScriptHook::Tests);
    context.limits = detail::scriptLimits(settings_);
    // Bound now: the edits go to this collection and environment, whatever changes meanwhile.
    const QPointer<CollectionWiring> self(this);
    const QPointer<CollectionSession> target(session);
    const bool scratch = session == nullptr;
    context.applyEdits = [self, target, scratch,
                          env](const std::vector<core::VariableEdit>& edits) -> std::string {
        if (self == nullptr || edits.empty()) {
            return {};
        }
        std::string problem;
        if (!scratch && target != nullptr) {
            // The session reports a failed save through `problem`; keep its text for the Console.
            QString text;
            const QMetaObject::Connection capture =
                QObject::connect(target.data(), &CollectionSession::problem,
                                 [&text](const QString& m) { text = m; });
            const bool saved = target->applyVariableEdits(env, edits);
            QObject::disconnect(capture);
            if (!saved) {
                problem = text.isEmpty() ? "Could not save the variables set by scripts"
                                         : text.toStdString();
            }
        }
        if (self->globalsEditor_) {
            if (std::string globalsProblem = self->globalsEditor_(edits); !globalsProblem.empty()) {
                problem += problem.empty() ? "" : "; ";
                problem += globalsProblem;
            }
        }
        return problem;
    };
}

} // namespace mr::ui
