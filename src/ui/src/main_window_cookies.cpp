#include "collection_wiring.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/cookies_dialog.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QString>

namespace mr::ui {

void MainWindow::openCookiesDialog() {
    RequestEditor* editor = tabs_->currentEditor();
    const CollectionSession* session = editor != nullptr ? wiring_->sessionOf(editor) : nullptr;
    QString collectionKey; // scratch tabs share the jar of no collection
    QString env;
    QString label = "no collection";
    if (session != nullptr) {
        collectionKey = wiring_->keyOf(session);
        env = QString::fromStdString(session->activeEnvironment().value_or(""));
        label = QString::fromStdString(session->collection().name) + " / " +
                (env.isEmpty() ? QString("no environment") : env);
    }
    auto* dialog = new CookiesDialog(cookieJars_, collectionKey, env, label, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open(); // window-modal without blocking
}

} // namespace mr::ui
