/// @file
/// The runner side of `CollectionWiring`: the send context of a run and the runner windows.
#include "collection_wiring.h"
#include "mr/core/collection.h"
#include "mr/core/inherit.h"
#include "mr/core/model.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/request_tabs.h"
#include "mr/ui/runner_window.h"
#include "send_prepare.h"

#include <QPointer>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace mr::ui {

SendContext CollectionWiring::contextFor(CollectionSession* session, const core::ItemPath& path,
                                         const core::RequestItem& ownItem,
                                         const std::optional<std::string>& env) {
    SendContext context;
    const core::Request& own = ownItem.request;
    core::AuthSource source = core::effectiveAuthSource(session->collection(), path, own.auth);
    context.auth = std::move(source.auth);
    context.authOwner = std::move(source.owner);
    context.authOwnerLabel = std::move(source.ownerLabel);
    context.tokens = session->tokens();
    context.environmentSlug = env.value_or("");
    context.options = core::effectiveOptions(session->collection(), path, own.options);
    fillScripts(context, session, path, ownItem, env);
    context.collectionDir = session->directory();
    context.folderNames = detail::folderNamesOf(session->collection(), path);
    const core::ItemPath folder =
        path.empty() ? core::ItemPath{} : core::ItemPath(path.begin(), path.end() - 1);
    detail::fillScopes(context, &session->collection(), &session->localState(), env, globals_,
                       folder);
    detail::fillCookies(context, cookieJars_, keyOf(session),
                        QString::fromStdString(env.value_or("")));
    return context;
}

void CollectionWiring::runFolder(CollectionSession* session, const core::ItemPath& folder) {
    for (auto it = runners_.begin(); it != runners_.end();) { // prune closed runners
        it = it.value() == nullptr ? runners_.erase(it) : std::next(it);
    }
    if (const QPointer<RunnerWindow> open = runners_.value(session); open != nullptr) {
        if (!open->isRunning()) {
            open->runFolder(folder);
        }
        open->show();
        open->raise();
        open->activateWindow();
        return;
    }
    auto* runner = new RunnerWindow(
        session, folder,
        [this, session = QPointer<CollectionSession>(session)](
            const core::ItemPath& path, const core::RequestItem& item,
            const std::optional<std::string>& env) {
            return session != nullptr ? contextFor(session, path, item, env) : SendContext{};
        },
        tabs_->window());
    runners_.insert(session, runner);
    runner->show();
}

void CollectionWiring::closeRunners() {
    const auto open = std::exchange(runners_, {});
    for (const QPointer<RunnerWindow>& runner : open) {
        delete runner.data(); // cancels a run in flight and waits for it
    }
}

} // namespace mr::ui
