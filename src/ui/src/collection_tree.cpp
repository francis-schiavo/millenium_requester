#include "mr/ui/collection_tree.h"

#include "method_colors.h"
#include "method_delegate.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/resource.h"
#include "mr/ui/collection_session.h"

#include <QAbstractItemView>
#include <QCoreApplication>
#include <QCursor>
#include <QDataStream>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHeaderView>
#include <QIcon>
#include <QList>
#include <QMimeData>
#include <QObject>
#include <QPainter>
#include <QSet>
#include <QStringList>
#include <QStyle>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QWidget>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

constexpr int kSessionRole = Qt::UserRole;
constexpr int kPathRole = Qt::UserRole + 1;
constexpr int kKindRole = Qt::UserRole + 2;

QStringList toStringList(const core::ItemPath& path) {
    QStringList list;
    list.reserve(static_cast<qsizetype>(path.size()));
    for (const auto& slug : path) {
        list << QString::fromStdString(slug);
    }
    return list;
}

core::ItemPath toItemPath(const QStringList& list) {
    core::ItemPath path;
    path.reserve(static_cast<std::size_t>(list.size()));
    for (const auto& slug : list) {
        path.push_back(slug.toStdString());
    }
    return path;
}

QString describe(const core::ItemPath& path) { return toStringList(path).join('/'); }

/// The drag format: the process, the tree and the session (as numbers, never dereferenced) and
/// the item path.
constexpr auto kMimeType = "application/x-millenium-requester-tree-item";

/// What a drag of this tree carries.
struct DragPayload {
    qint64 pid = 0;
    quintptr tree = 0;
    quintptr session = 0;
    QStringList path;
};

QByteArray encode(const DragPayload& payload) {
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out << payload.pid << quint64{payload.tree} << quint64{payload.session} << payload.path;
    return bytes;
}

std::optional<DragPayload> decode(const QMimeData* mime) {
    if (mime == nullptr || !mime->hasFormat(kMimeType)) {
        return std::nullopt;
    }
    QDataStream in(mime->data(kMimeType));
    DragPayload payload;
    quint64 tree = 0;
    quint64 session = 0;
    in >> payload.pid >> tree >> session >> payload.path;
    if (in.status() != QDataStream::Ok || payload.path.isEmpty()) {
        return std::nullopt;
    }
    payload.tree = static_cast<quintptr>(tree);
    payload.session = static_cast<quintptr>(session);
    return payload;
}

/// Calls `visit` on `item` and every item below it.
template <class Visit> void walk(QTreeWidgetItem* item, const Visit& visit) {
    visit(item);
    for (int i = 0; i < item->childCount(); ++i) {
        walk(item->child(i), visit);
    }
}

} // namespace

CollectionTree::CollectionTree(QWidget* parent) : QTreeWidget(parent) {
    setObjectName("collectionTree");
    setHeaderHidden(true);
    setColumnCount(1);
    setUniformRowHeights(true);
    setItemDelegate(new detail::MethodDelegate(this));
    setContextMenuPolicy(Qt::CustomContextMenu);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDropIndicatorShown(false); // drawn by paintEvent: Qt's own knows nothing of sessions
    setAutoExpandDelay(700);      // a closed folder opens while a drag rests on it
    connect(this, &QWidget::customContextMenuRequested, this, &CollectionTree::showMenu);
    createActions();
    connect(this, &QTreeWidget::currentItemChanged, this, [this] { updateActions(); });
    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (kindOf(item) == Kind::Request) {
            emit requestActivated(sessionOf(item), pathOf(item));
        }
    });
}

QString CollectionTree::requestLabel(const core::RequestItem& item) {
    QString method = QString::fromStdString(item.request.method);
    if (method == "DELETE") {
        method = "DEL";
    } else if (method == "OPTIONS") {
        method = "OPT";
    }
    return method + " " + QString::fromStdString(item.name);
}

CollectionSession* CollectionTree::sessionOf(const QTreeWidgetItem* item) {
    return item == nullptr
               ? nullptr
               : qobject_cast<CollectionSession*>(item->data(0, kSessionRole).value<QObject*>());
}

core::ItemPath CollectionTree::pathOf(const QTreeWidgetItem* item) {
    return item == nullptr ? core::ItemPath{} : toItemPath(item->data(0, kPathRole).toStringList());
}

CollectionTree::Kind CollectionTree::kindOf(const QTreeWidgetItem* item) {
    return item == nullptr ? Kind::Root : static_cast<Kind>(item->data(0, kKindRole).toInt());
}

QTreeWidgetItem* CollectionTree::rootFor(CollectionSession* session) const {
    for (int i = 0; i < topLevelItemCount(); ++i) {
        if (sessionOf(topLevelItem(i)) == session) {
            return topLevelItem(i);
        }
    }
    return nullptr;
}

QTreeWidgetItem* CollectionTree::itemFor(CollectionSession* session,
                                         const core::ItemPath& path) const {
    QTreeWidgetItem* item = rootFor(session);
    for (const auto& slug : path) {
        if (item == nullptr) {
            return nullptr;
        }
        QTreeWidgetItem* next = nullptr;
        for (int i = 0; i < item->childCount() && next == nullptr; ++i) {
            const QStringList childPath = item->child(i)->data(0, kPathRole).toStringList();
            if (!childPath.isEmpty() && childPath.back().toStdString() == slug) {
                next = item->child(i);
            }
        }
        item = next;
    }
    return item;
}

CollectionSession* CollectionTree::currentSession() const { return sessionOf(currentItem()); }

std::optional<core::ItemPath> CollectionTree::currentFolderPath() const {
    const QTreeWidgetItem* item = currentItem();
    if (sessionOf(item) == nullptr || kindOf(item) == Kind::Request) {
        return std::nullopt;
    }
    return pathOf(item);
}

void CollectionTree::selectSession(CollectionSession* session) {
    if (QTreeWidgetItem* root = rootFor(session)) {
        setCurrentItem(root);
    }
}

void CollectionTree::addSession(CollectionSession* session) {
    if (session == nullptr || rootFor(session) != nullptr) {
        return;
    }
    auto* root = new QTreeWidgetItem;
    root->setData(0, kSessionRole, QVariant::fromValue(static_cast<QObject*>(session)));
    root->setData(0, kPathRole, QStringList{});
    root->setData(0, kKindRole, static_cast<int>(Kind::Root));
    root->setFlags(root->flags() & ~Qt::ItemIsDragEnabled);
    root->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
    addTopLevelItem(root);
    rebuild(session);
    root->setExpanded(true);

    connect(session, &CollectionSession::structureChanged, this,
            [this, session] { rebuild(session); });
    connect(session, &CollectionSession::saved, this, [this, session] { refreshLabels(session); });
    connect(session, &CollectionSession::requestChangedOnDisk, this,
            [this, session](const core::ItemPath& path) { refreshRequest(session, path); });
}

void CollectionTree::removeSession(CollectionSession* session) {
    if (session == nullptr) {
        return;
    }
    session->disconnect(this);
    delete rootFor(session);
    updateActions();
}

void CollectionTree::fill(QTreeWidgetItem* parent, CollectionSession* session,
                          const core::Folder& folder, const core::ItemPath& prefix) {
    std::unordered_map<std::string_view, const core::Folder*> folders;
    std::unordered_map<std::string_view, const core::RequestItem*> requests;
    for (const auto& f : folder.folders) {
        folders.emplace(f.slug, &f);
    }
    for (const auto& r : folder.requests) {
        requests.emplace(r.slug, &r);
    }
    const QVariant sessionData = QVariant::fromValue(static_cast<QObject*>(session));
    const QIcon folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
    QList<QTreeWidgetItem*> children;
    for (const auto& slug : core::displayOrder(folder)) {
        core::ItemPath path = prefix;
        path.push_back(slug);
        auto* item = new QTreeWidgetItem;
        item->setData(0, kSessionRole, sessionData);
        item->setData(0, kPathRole, toStringList(path));
        if (const auto f = folders.find(slug); f != folders.end()) {
            item->setText(0, QString::fromStdString(f->second->name));
            item->setIcon(0, folderIcon);
            item->setData(0, kKindRole, static_cast<int>(Kind::Folder));
            fill(item, session, *f->second, path);
        } else if (const auto r = requests.find(slug); r != requests.end()) {
            item->setText(0, requestLabel(*r->second));
            item->setData(0, detail::kMethodRole,
                          QString::fromStdString(r->second->request.method));
            item->setData(0, kKindRole, static_cast<int>(Kind::Request));
        }
        children << item;
    }
    parent->addChildren(children);
}

void CollectionTree::rebuild(CollectionSession* session) {
    QTreeWidgetItem* root = rootFor(session);
    if (root == nullptr) {
        return;
    }
    QSet<QStringList> expanded;
    walk(root, [&](QTreeWidgetItem* item) {
        if (item != root && item->isExpanded()) {
            expanded.insert(item->data(0, kPathRole).toStringList());
        }
    });
    const QTreeWidgetItem* current = currentItem();
    const bool currentInside = current != nullptr && sessionOf(current) == session;
    const QStringList currentPath =
        currentInside ? current->data(0, kPathRole).toStringList() : QStringList{};

    setUpdatesEnabled(false);
    qDeleteAll(root->takeChildren());
    root->setText(0, QString::fromStdString(session->collection().name));
    fill(root, session, session->collection().root, {});
    walk(root, [&](QTreeWidgetItem* item) {
        const QStringList path = item->data(0, kPathRole).toStringList();
        if (item != root && expanded.contains(path)) {
            item->setExpanded(true);
        }
        if (currentInside && path == currentPath) {
            setCurrentItem(item);
        }
    });
    setUpdatesEnabled(true);
    updateActions();
}

void CollectionTree::refreshRequest(CollectionSession* session, const core::ItemPath& path) {
    QTreeWidgetItem* item = itemFor(session, path);
    const core::RequestItem* request = core::findRequest(session->collection(), path);
    if (item != nullptr && request != nullptr && kindOf(item) == Kind::Request) {
        item->setText(0, requestLabel(*request));
        item->setData(0, detail::kMethodRole, QString::fromStdString(request->request.method));
    }
}

void CollectionTree::refreshLabels(CollectionSession* session) {
    QTreeWidgetItem* root = rootFor(session);
    if (root == nullptr) {
        return;
    }
    walk(root, [&](QTreeWidgetItem* item) {
        if (kindOf(item) == Kind::Request) {
            const auto* request = core::findRequest(session->collection(), pathOf(item));
            if (request != nullptr) {
                item->setText(0, requestLabel(*request));
                item->setData(0, detail::kMethodRole,
                              QString::fromStdString(request->request.method));
            }
        }
    });
}

std::optional<core::ItemPath> CollectionTree::newRequest(CollectionSession* session,
                                                         const core::ItemPath& folder,
                                                         const QString& name) {
    if (session == nullptr || name.trimmed().isEmpty()) {
        return std::nullopt;
    }
    auto path = session->addRequest(folder, name.trimmed());
    if (!path) {
        emit statusMessage("Could not add the request: the folder no longer exists");
        return std::nullopt;
    }
    if (QTreeWidgetItem* item = itemFor(session, *path)) {
        setCurrentItem(item);
    }
    emit requestActivated(session, *path);
    return path;
}

std::optional<core::ItemPath> CollectionTree::newFolder(CollectionSession* session,
                                                        const core::ItemPath& parent,
                                                        const QString& name) {
    if (session == nullptr || name.trimmed().isEmpty()) {
        return std::nullopt;
    }
    auto path = session->addFolder(parent, name.trimmed());
    if (!path) {
        emit statusMessage("Could not add the folder: its parent no longer exists");
        return std::nullopt;
    }
    if (QTreeWidgetItem* item = itemFor(session, *path)) {
        setCurrentItem(item);
    }
    return path;
}

std::optional<core::ItemPath>
CollectionTree::newResource(CollectionSession* session, const core::ItemPath& parent,
                            const core::GeneratedResource& generated) {
    if (session == nullptr) {
        return std::nullopt;
    }
    const core::Collection& c = session->collection();
    const core::Folder* target = core::findFolder(c, parent);
    if (target == nullptr) {
        emit statusMessage("Could not add the resource: its folder no longer exists");
        return std::nullopt;
    }
    const auto declares = [&](const core::Folder& f) {
        return std::ranges::any_of(f.variables, [&](const core::Variable& v) {
            return v.name == generated.variable.name;
        });
    };
    // With a version folder the variable is that folder's (it wins over the environment).
    const bool declared =
        generated.versionFolder ||
        std::ranges::any_of(
            c.variables,
            [&](const core::Variable& v) { return v.name == generated.variable.name; }) ||
        std::ranges::any_of(c.environments, [&](const core::Environment& env) {
            return std::ranges::any_of(env.variables, [&](const core::Variable& v) {
                return v.name == generated.variable.name;
            });
        });
    std::vector<core::Variable> variables;
    if (!declared) {
        variables.push_back(generated.variable);
    }
    std::optional<core::ItemPath> path;
    if (generated.versionFolder) {
        const auto existing = std::ranges::find_if(target->folders, [&](const core::Folder& f) {
            return f.name == *generated.versionFolder;
        });
        if (existing != target->folders.end()) {
            core::ItemPath versionPath = parent;
            versionPath.push_back(existing->slug);
            std::vector<core::Variable> folderVariables = existing->variables;
            const bool add = !declares(*existing);
            path = session->importFolder(versionPath, generated.resource, variables);
            if (path && add) {
                folderVariables.push_back(generated.variable);
                if (!session->updateFolderVariables(versionPath, std::move(folderVariables))) {
                    emit statusMessage(
                        QString("Added the resource, but could not declare \"%1\" on its folder")
                            .arg(QString::fromStdString(generated.variable.name)));
                }
            }
        } else {
            core::Folder version;
            version.name = *generated.versionFolder;
            version.slug = core::slugify(version.name);
            version.variables = {generated.variable};
            version.folders = {generated.resource};
            version.order = {generated.resource.slug};
            const auto added = session->importFolder(parent, std::move(version), variables);
            if (added) {
                path = *added;
                path->push_back(generated.resource.slug);
            }
        }
    } else {
        path = session->importFolder(parent, generated.resource, variables);
    }
    if (!path) {
        emit statusMessage("Could not add the resource: its folder no longer exists");
        return std::nullopt;
    }
    if (QTreeWidgetItem* item = itemFor(session, *path)) {
        for (QTreeWidgetItem* up = item; up != nullptr; up = up->parent()) {
            up->setExpanded(true);
        }
        setCurrentItem(item);
        scrollToItem(item);
    }
    return path;
}

std::optional<core::ItemPath> CollectionTree::renameItem(CollectionSession* session,
                                                         const core::ItemPath& path,
                                                         const QString& newName) {
    if (session == nullptr || path.empty() || newName.trimmed().isEmpty()) {
        return std::nullopt;
    }
    auto renamed = session->renameItem(path, newName.trimmed());
    if (!renamed) {
        emit statusMessage("Could not rename " + describe(path) + ": it no longer exists");
    }
    return renamed;
}

std::optional<core::ItemPath> CollectionTree::duplicateItem(CollectionSession* session,
                                                            const core::ItemPath& path) {
    if (session == nullptr || path.empty()) {
        return std::nullopt;
    }
    const bool isFolder = core::findFolder(session->collection(), path) != nullptr;
    auto copy = isFolder ? session->duplicateFolder(path) : session->duplicateRequest(path);
    if (!copy) {
        emit statusMessage("Could not duplicate " + describe(path) + ": it no longer exists");
        return copy;
    }
    if (QTreeWidgetItem* item = itemFor(session, *copy)) {
        setCurrentItem(item);
        scrollToItem(item);
    }
    return copy;
}

std::optional<core::ItemPath> CollectionTree::moveItem(CollectionSession* session,
                                                       const core::ItemPath& path,
                                                       const core::ItemPath& newParent,
                                                       std::size_t index) {
    if (session == nullptr || path.empty()) {
        return std::nullopt;
    }
    auto moved = session->moveItem(path, newParent, index);
    if (!moved) {
        emit statusMessage("Could not move " + describe(path));
        return std::nullopt;
    }
    if (QTreeWidgetItem* item = itemFor(session, *moved)) {
        for (QTreeWidgetItem* p = item->parent(); p != nullptr; p = p->parent()) {
            p->setExpanded(true);
        }
        setCurrentItem(item);
        scrollToItem(item);
    }
    return moved;
}

bool CollectionTree::deleteItem(CollectionSession* session, const core::ItemPath& path) {
    if (session == nullptr || path.empty()) {
        return false;
    }
    const bool removed = session->removeItem(path);
    if (!removed) {
        emit statusMessage("Could not delete " + describe(path) + ": it no longer exists");
    }
    return removed;
}

// ---- drag and drop ------------------------------------------------------------------------

QStringList CollectionTree::mimeTypes() const { return {QString::fromLatin1(kMimeType)}; }

QMimeData* CollectionTree::mimeData(const QList<QTreeWidgetItem*>& items) const {
    if (items.size() != 1 || sessionOf(items.front()) == nullptr ||
        kindOf(items.front()) == Kind::Root) {
        return nullptr;
    }
    const QTreeWidgetItem* item = items.front();
    auto* mime = new QMimeData;
    mime->setData(kMimeType, encode(DragPayload{
                                 .pid = QCoreApplication::applicationPid(),
                                 .tree = reinterpret_cast<quintptr>(this),
                                 .session = reinterpret_cast<quintptr>(sessionOf(item)),
                                 .path = item->data(0, kPathRole).toStringList(),
                             }));
    return mime;
}

Qt::DropActions CollectionTree::supportedDropActions() const { return Qt::MoveAction; }

void CollectionTree::startDrag(Qt::DropActions supportedActions) {
    QTreeWidgetItem* item = currentItem();
    if (item == nullptr || kindOf(item) == Kind::Root || !(supportedActions & Qt::MoveAction)) {
        return;
    }
    QMimeData* mime = mimeData({item});
    if (mime == nullptr) {
        return;
    }
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    const QRect rect = visualItemRect(item);
    if (rect.isValid()) {
        drag->setPixmap(viewport()->grab(rect));
        drag->setHotSpot(viewport()->mapFromGlobal(QCursor::pos()) - rect.topLeft());
    }
    // The drop moves the item through the session and the tree is rebuilt from
    // `structureChanged`: whatever exec returns, no row is removed here.
    drag->exec(Qt::MoveAction, Qt::MoveAction);
    setDropIndicator({});
}

std::optional<CollectionTree::DropTarget> CollectionTree::dropTargetAt(const QMimeData* mime,
                                                                       const QPoint& pos) const {
    const auto payload = decode(mime);
    if (!payload || payload->pid != QCoreApplication::applicationPid() ||
        payload->tree != reinterpret_cast<quintptr>(this)) {
        return std::nullopt;
    }
    QTreeWidgetItem* item = itemAt(pos);
    CollectionSession* session = sessionOf(item);
    // Compared as numbers: the dragged session is only trusted once it is this row's.
    if (session == nullptr || reinterpret_cast<quintptr>(session) != payload->session) {
        return std::nullopt;
    }
    const QRect rect = visualItemRect(item);
    const int margin = qBound(2, rect.height() / 4, 12);
    enum class Place : std::uint8_t { Above, On, Below };
    Place place = Place::On;
    if (kindOf(item) != Kind::Root) {
        if (pos.y() < rect.top() + margin) {
            place = Place::Above;
        } else if (pos.y() > rect.bottom() - margin || kindOf(item) == Kind::Request) {
            place = Place::Below;
        }
    }
    DropTarget target;
    target.session = session;
    target.path = toItemPath(payload->path);
    const int right = viewport()->width() - 1;
    if (place == Place::On) {
        target.newParent = pathOf(item);
        target.index = std::numeric_limits<std::size_t>::max(); // the end
        target.indicator = rect;
    } else if (place == Place::Below && kindOf(item) == Kind::Folder && item->isExpanded() &&
               item->childCount() > 0) {
        // The line below an open folder is the line above its first child: inside, first.
        target.newParent = pathOf(item);
        const QRect first = visualItemRect(item->child(0));
        target.indicator = QRect(QPoint(first.left(), first.top()), QPoint(right, first.top()));
    } else {
        QTreeWidgetItem* parent = item->parent();
        target.newParent = pathOf(parent);
        const int row = parent->indexOfChild(item) + (place == Place::Below ? 1 : 0);
        const QStringList dragged = payload->path;
        for (int i = 0; i < row; ++i) {
            if (parent->child(i)->data(0, kPathRole).toStringList() != dragged) {
                ++target.index;
            }
        }
        const int y = place == Place::Above ? rect.top() : rect.bottom() + 1;
        target.indicator = QRect(QPoint(rect.left(), y), QPoint(right, y));
    }
    if (!session->canMoveInto(target.path, target.newParent)) {
        return std::nullopt;
    }
    return target;
}

void CollectionTree::setDropIndicator(const QRect& rect) {
    if (rect != dropIndicator_) {
        dropIndicator_ = rect;
        viewport()->update();
    }
}

void CollectionTree::dragEnterEvent(QDragEnterEvent* event) {
    if (!event->mimeData()->hasFormat(kMimeType)) {
        event->ignore();
        return;
    }
    setState(DraggingState); // lets the base class scroll and expand while dragging
    event->setDropAction(Qt::MoveAction);
    event->accept();
}

void CollectionTree::dragMoveEvent(QDragMoveEvent* event) {
    QTreeWidget::dragMoveEvent(event); // auto scroll and auto expand; acceptance is ours
    const auto target = dropTargetAt(event->mimeData(), event->position().toPoint());
    if (!target) {
        setDropIndicator({});
        event->ignore();
        return;
    }
    setDropIndicator(target->indicator);
    event->setDropAction(Qt::MoveAction);
    event->accept();
}

void CollectionTree::dragLeaveEvent(QDragLeaveEvent* event) {
    QTreeWidget::dragLeaveEvent(event);
    setDropIndicator({});
}

void CollectionTree::dropEvent(QDropEvent* event) {
    stopAutoScroll();
    setState(NoState);
    setDropIndicator({});
    const auto target = dropTargetAt(event->mimeData(), event->position().toPoint());
    if (!target) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::MoveAction);
    event->accept();
    moveItem(target->session, target->path, target->newParent, target->index);
}

void CollectionTree::paintEvent(QPaintEvent* event) {
    QTreeWidget::paintEvent(event);
    if (dropIndicator_.isNull()) {
        return;
    }
    // The text colour contrasts with the rows' background under every skin; the highlight
    // colour may not (a selected row).
    QPainter painter(viewport());
    painter.setPen(QPen(palette().color(QPalette::Text), 2));
    if (dropIndicator_.height() <= 1) {
        painter.drawLine(dropIndicator_.topLeft(), dropIndicator_.topRight());
    } else {
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(dropIndicator_.adjusted(1, 1, -1, -1));
    }
}

} // namespace mr::ui
