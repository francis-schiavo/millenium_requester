#include "mr/ui/request_tabs.h"

#include "mr/ui/request_editor.h"

#include <QEvent>
#include <QMouseEvent>
#include <QShortcut>
#include <QTabBar>
#include <string>

namespace mr::ui {

RequestTabs::RequestTabs(QWidget* parent) : QTabWidget(parent) {
    setObjectName("requestTabs");
    setTabsClosable(true);
    setMovable(true);
    tabBar()->installEventFilter(this);
    connect(this, &QTabWidget::tabCloseRequested, this, &RequestTabs::closeTabAt);
    connect(this, &QTabWidget::currentChanged, this, [this] {
        if (RequestEditor* editor = currentEditor()) {
            editor->refreshVariables();
        }
        emit currentEditorChanged(currentEditor());
    });

    auto* next = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab), this);
    next->setContext(Qt::WidgetWithChildrenShortcut);
    connect(next, &QShortcut::activated, this, [this] { cycle(1); });
    auto* previous = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), this);
    previous->setContext(Qt::WidgetWithChildrenShortcut);
    connect(previous, &QShortcut::activated, this, [this] { cycle(-1); });

    openScratch();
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
    if (it == infos_.end()) {
        return;
    }
    it->modified = modified;
    refreshTitle(editor);
}

void RequestTabs::refreshTitle(RequestEditor* editor) {
    const int index = indexOf(editor);
    const auto it = infos_.constFind(editor);
    if (index < 0 || it == infos_.cend()) {
        return;
    }
    const core::RequestItem item = editor->item();
    const QString title =
        QString::fromStdString(item.request.method) + " " + QString::fromStdString(item.name);
    setTabText(index, (it->modified ? "• " : "") + title);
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
