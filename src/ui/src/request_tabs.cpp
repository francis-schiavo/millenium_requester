#include "mr/ui/request_tabs.h"

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/history.h"
#include "mr/ui/request_controller.h"
#include "mr/ui/request_editor.h"
#include "request_tab_bar.h"

#include <QAction>
#include <QEvent>
#include <QKeySequence>
#include <QLatin1Char>
#include <QList>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QTabBar>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui {

RequestTabs::RequestTabs(QWidget* parent) : QTabWidget(parent) {
    setObjectName("requestTabs");
    setTabBar(new detail::RequestTabBar(this));
    setTabsClosable(true);
    setMovable(true);
    installTabBar();
    connect(this, &QTabWidget::tabCloseRequested, this, &RequestTabs::closeTabAt);
    connect(this, &QTabWidget::currentChanged, this, [this] {
        if (RequestEditor* editor = currentEditor()) {
            editor->refreshVariables();
        }
        emit currentEditorChanged(currentEditor());
    });

    // On macOS Qt::CTRL is Cmd, and the system app switcher takes Cmd+Tab: use the Control key
    // (Qt::META there) instead.
#ifdef Q_OS_MACOS
    constexpr auto kCycleModifier = Qt::META;
#else
    constexpr auto kCycleModifier = Qt::CTRL;
#endif
    auto* next = new QShortcut(QKeySequence(kCycleModifier | Qt::Key_Tab), this);
    next->setContext(Qt::WidgetWithChildrenShortcut);
    connect(next, &QShortcut::activated, this, [this] { cycle(1); });
    auto* previous = new QShortcut(QKeySequence(kCycleModifier | Qt::SHIFT | Qt::Key_Tab), this);
    previous->setContext(Qt::WidgetWithChildrenShortcut);
    connect(previous, &QShortcut::activated, this, [this] { cycle(-1); });

    openScratch();
}

// Wires the current tab bar (middle-click, context menu). A later `setTabBar(...)` must come
// before this call in the constructor.
void RequestTabs::installTabBar() {
    QTabBar* bar = tabBar();
    bar->installEventFilter(this);
    bar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(bar, &QWidget::customContextMenuRequested, this, [this, bar](const QPoint& pos) {
        const int index = bar->tabAt(pos);
        if (index < 0) {
            return;
        }
        QMenu* menu = tabMenu(index);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(bar->mapToGlobal(pos));
    });
}

RequestTabs::~RequestTabs() {
    // Children are deleted after our members; stop their `destroyed` from touching `infos_`.
    for (auto it = infos_.cbegin(); it != infos_.cend(); ++it) {
        it.key()->disconnect(this);
    }
}

void RequestTabs::setSendContextProvider(std::function<SendContext(RequestEditor*)> provider) {
    sendContext_ = std::move(provider);
}

void RequestTabs::setVariableDescriber(
    std::function<std::optional<core::VariableSource>(RequestEditor*, std::string_view)>
        describer) {
    describer_ = std::move(describer);
    refreshVariables();
}

void RequestTabs::setVariableLister(
    std::function<std::vector<core::NamedVariable>(RequestEditor*)> lister) {
    lister_ = std::move(lister);
}

void RequestTabs::refreshVariables() {
    for (auto it = infos_.cbegin(); it != infos_.cend(); ++it) {
        it.key()->refreshVariables();
    }
}

RequestEditor* RequestTabs::addEditor(const core::RequestItem& item, const TabInfo& info) {
    auto* editor = new RequestEditor;
    editor->setItem(item);
    editor->setSendContextProvider(
        [this, editor] { return sendContext_ ? sendContext_(editor) : SendContext{}; });
    editor->setVariableDescriber([this, editor](std::string_view name) {
        return describer_ ? describer_(editor, name) : std::optional<core::VariableSource>();
    });
    editor->setVariableLister(
        [this, editor] { return lister_ ? lister_(editor) : std::vector<core::NamedVariable>(); });
    infos_.insert(editor, info);
    const int index = addTab(editor, QString());
    refreshTitle(editor);
    connect(editor, &QObject::destroyed, this, [this, editor] { infos_.remove(editor); });
    connect(editor, &RequestEditor::edited, this, [this, editor] {
        const auto it = infos_.find(editor);
        if (it != infos_.end()) {
            it->typed = true;
        }
        refreshTitle(editor);
        emit edited(editor);
    });
    connect(editor, &RequestEditor::statusMessage, this, [this, editor](const QString& message) {
        if (editor == currentEditor()) {
            emit statusMessage(message);
        }
    });
    connect(editor, &RequestEditor::busyChanged, this,
            [this, editor](bool busy) { emit busyChanged(editor, busy); });
    setCurrentIndex(index);
    emit editorAdded(editor);
    return editor;
}

RequestEditor* RequestTabs::openScratch() {
    core::RequestItem item;
    item.name = "Untitled";
    return addEditor(item, {});
}

RequestEditor* RequestTabs::openFromHistory(const core::HistoryEntry& entry) {
    core::RequestItem item;
    item.request = entry.request;
    const std::string label = entry.name.empty() ? entry.request.url : entry.name;
    item.name = label + " (history)";
    RequestEditor* editor = openScratch();
    editor->showHistoryEntry(item, entry.response, entry.error, entry.bodyTruncated);
    infos_[editor].typed = false; // loading a history entry is not typing
    refreshTitle(editor);
    return editor;
}

RequestEditor* RequestTabs::openItem(const QString& collectionDir, const core::ItemPath& path,
                                     const core::RequestItem& item) {
    if (RequestEditor* existing = editorFor(collectionDir, path)) {
        setCurrentWidget(existing);
        return existing;
    }
    return addEditor(item, {.collectionDir = collectionDir, .path = path});
}

RequestEditor* RequestTabs::currentEditor() const {
    return qobject_cast<RequestEditor*>(currentWidget());
}

RequestEditor* RequestTabs::editorFor(const QString& collectionDir,
                                      const core::ItemPath& path) const {
    for (auto it = infos_.cbegin(); it != infos_.cend(); ++it) {
        if (it->collectionDir == collectionDir && it->path == path && !path.empty()) {
            return it.key();
        }
    }
    return nullptr;
}

QList<RequestEditor*> RequestTabs::editorsIn(const QString& collectionDir) const {
    QList<RequestEditor*> editors;
    for (auto it = infos_.cbegin(); it != infos_.cend(); ++it) {
        if (!it->path.empty() && it->collectionDir == collectionDir) {
            editors << it.key();
        }
    }
    return editors;
}

QString RequestTabs::collectionDirOf(RequestEditor* editor) const {
    return infos_.value(editor).collectionDir;
}

core::ItemPath RequestTabs::pathOf(RequestEditor* editor) const {
    return infos_.value(editor).path;
}

bool RequestTabs::isModified(RequestEditor* editor) const { return infos_.value(editor).modified; }

void RequestTabs::closeEditor(RequestEditor* editor) {
    const int index = indexOf(editor);
    if (index >= 0) {
        closeTabAt(index);
    }
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `from` and `to` are the documented order
void RequestTabs::retarget(const QString& collectionDir, const core::ItemPath& from,
                           const core::ItemPath& to) {
    if (RequestEditor* editor = editorFor(collectionDir, from)) {
        infos_[editor].path = to;
    }
}

void RequestTabs::setModified(RequestEditor* editor, bool modified) {
    auto it = infos_.find(editor);
    if (it != infos_.end()) {
        it->modified = modified;
    }
}

void RequestTabs::setUnsavedReason(RequestEditor* editor, const QString& reason) {
    auto it = infos_.find(editor);
    if (it == infos_.end() || it->unsavedReason == reason) {
        return;
    }
    it->unsavedReason = reason;
    refreshTitle(editor);
}

QString RequestTabs::unsavedReason(RequestEditor* editor) const {
    const auto it = infos_.constFind(editor);
    if (it == infos_.cend()) {
        return {};
    }
    if (!it->unsavedReason.isEmpty()) {
        return it->unsavedReason;
    }
    return isTypedScratch(editor) ? QStringLiteral("typed in a new tab") : QString();
}

void RequestTabs::refreshTitle(RequestEditor* editor) {
    const int index = indexOf(editor);
    const auto it = infos_.constFind(editor);
    if (index < 0 || it == infos_.cend()) {
        return;
    }
    const core::RequestItem item = editor->item();
    QString title =
        QString::fromStdString(item.request.method) + " " + QString::fromStdString(item.name);
    // A `&` is a mnemonic marker to a tab bar (it is not drawn and not counted in the tab's
    // width); `&&` shows one.
    title.replace(QLatin1Char('&'), QStringLiteral("&&"));
    const QString reason = unsavedReason(editor);
    setTabText(index, reason.isEmpty() ? title : QString(detail::kUnsavedMark) + title);
    setTabToolTip(index, reason.isEmpty() ? QString() : "Not saved: " + reason);
}

void RequestTabs::closeTabAt(int index) {
    auto* editor = qobject_cast<RequestEditor*>(widget(index));
    if (editor == nullptr) {
        return;
    }
    emit aboutToClose(editor);
    if (editor->isBusy()) {
        editor->sendOrCancel();
    }
    removeTab(index);
    infos_.remove(editor);
    editor->disconnect(this);
    editor->deleteLater();
}

bool RequestTabs::isTypedScratch(RequestEditor* editor) const {
    const auto it = infos_.constFind(editor);
    return it != infos_.cend() && it->collectionDir.isEmpty() && it->path.empty() && it->typed;
}

void RequestTabs::setCloseConfirmForTesting(std::function<bool(int)> confirm) {
    closeConfirm_ = std::move(confirm);
}

void RequestTabs::closeTabs(CloseScope scope, int index) {
    const int n = count();
    if (index < 0 || index >= n) {
        return;
    }
    QList<QPointer<RequestEditor>> doomed;
    for (int i = 0; i < n; ++i) {
        const bool pick = (scope == CloseScope::This && i == index) ||
                          (scope == CloseScope::Others && i != index) ||
                          (scope == CloseScope::Left && i < index) ||
                          (scope == CloseScope::Right && i > index) || scope == CloseScope::All;
        if (auto* editor = qobject_cast<RequestEditor*>(widget(i)); pick && editor != nullptr) {
            doomed << editor;
        }
    }
    if (scope != CloseScope::This) {
        int typed = 0;
        for (const QPointer<RequestEditor>& editor : std::as_const(doomed)) {
            typed += isTypedScratch(editor) ? 1 : 0;
        }
        if (typed > 0) {
            bool go = false;
            if (closeConfirm_) {
                go = closeConfirm_(typed);
            } else {
                QMessageBox box(
                    QMessageBox::Question, tr("Close tabs"),
                    typed == 1
                        ? tr("Close 1 Untitled tab you typed in? It is not saved.")
                        : tr("Close %1 Untitled tabs you typed in? They are not saved.").arg(typed),
                    QMessageBox::NoButton, this);
                box.setObjectName("closeTabsQuestion");
                QPushButton* anyway = box.addButton(tr("Close anyway"), QMessageBox::AcceptRole);
                box.addButton(tr("Cancel"), QMessageBox::RejectRole);
                box.exec();
                go = box.clickedButton() == anyway;
            }
            if (!go) {
                return;
            }
        }
    }
    for (const QPointer<RequestEditor>& editor : std::as_const(doomed)) {
        if (!editor.isNull()) {
            closeEditor(editor);
        }
    }
}

QMenu* RequestTabs::tabMenu(int index) {
    auto* menu = new QMenu(this);
    const int n = count();
    // The menu stays open while events run (a file-watcher close can shift the tabs): an entry
    // acts on the tab it was opened on, wherever that tab is then, or on nothing if it is gone.
    const QPointer<RequestEditor> target = qobject_cast<RequestEditor*>(widget(index));
    const auto add = [&](const char* name, const QString& text, bool enabled, CloseScope scope) {
        QAction* action = menu->addAction(text);
        action->setObjectName(name);
        action->setEnabled(enabled);
        connect(action, &QAction::triggered, this, [this, scope, target] {
            const int at = target.isNull() ? -1 : indexOf(target.data());
            if (at >= 0) {
                closeTabs(scope, at);
            }
        });
    };
    add("closeTab", tr("Close"), true, CloseScope::This);
    add("closeOthers", tr("Close Others"), n > 1, CloseScope::Others);
    add("closeLeft", tr("Close to the Left"), index > 0, CloseScope::Left);
    add("closeRight", tr("Close to the Right"), index < n - 1, CloseScope::Right);
    add("closeAll", tr("Close All"), true, CloseScope::All);
    return menu;
}

void RequestTabs::tabRemoved(int index) {
    QTabWidget::tabRemoved(index);
    if (count() == 0) {
        openScratch(); // also when an editor is deleted directly: never leave the tabs empty
    }
}

void RequestTabs::cycle(int step) {
    const int n = count();
    if (n > 1) {
        setCurrentIndex((currentIndex() + step + n) % n);
    }
}

bool RequestTabs::eventFilter(QObject* watched, QEvent* event) {
    if (watched == tabBar() && event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::MiddleButton) {
            const int index = tabBar()->tabAt(mouse->position().toPoint());
            if (index >= 0) {
                closeTabAt(index);
                return true;
            }
        }
    }
    return QTabWidget::eventFilter(watched, event);
}

} // namespace mr::ui
