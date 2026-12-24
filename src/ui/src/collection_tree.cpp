#include "mr/ui/collection_tree.h"

#include "method_colors.h"
#include "method_delegate.h"
#include "mr/ui/collection_session.h"

#include <QHeaderView>
#include <QSet>
#include <QStringList>
#include <QStyle>
#include <unordered_map>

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
    auto copy = session->duplicateRequest(path);
    if (!copy) {
        emit statusMessage("Could not duplicate " + describe(path) + ": it no longer exists");
    }
    return copy;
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

} // namespace mr::ui
