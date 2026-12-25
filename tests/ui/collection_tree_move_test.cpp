// Reordering and moving in the collection tree: Move Up / Move Down, drag and drop and the Move
// to Folder dialog.
#include "move_to_folder_dialog.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/collection_tree.h"
#include "mr/ui/main_window.h"
#include "mr/ui/skin.h"

#include <QAction>
#include <QApplication>
#include <QDirIterator>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QImage>
#include <QMap>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>

namespace {

namespace core = mr::core;
using mr::ui::CollectionSession;
using mr::ui::MainWindow;
using Tree = mr::ui::CollectionTree;
using mr::ui::detail::MoveToFolderDialog;

QStringList childTexts(const QTreeWidgetItem* item) {
    QStringList texts;
    for (int i = 0; item != nullptr && i < item->childCount(); ++i) {
        texts << item->child(i)->text(0);
    }
    return texts;
}

/// Reaches the tree's protected drag and drop handlers (as member pointers of the tree).
struct EventAccess : Tree {
    using Tree::dragMoveEvent;
    using Tree::dropEvent;
};

/// Every file below `dir` with its bytes.
QMap<QString, QByteArray> snapshot(const QString& dir) {
    QMap<QString, QByteArray> files;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            files.insert(path, f.readAll());
        }
    }
    return files;
}

/// A window with collection "Shop": folder "a" (requests "one", "two", "three"), folder "b"
/// (folder "c", request "x") and request "top" at the root.
class CollectionTreeMove : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/shop";
        window.show();
        session = window.createCollection(dir, "Shop");
        ASSERT_NE(session, nullptr);
        tree = window.findChild<Tree*>("collectionTree");
        ASSERT_NE(tree, nullptr);
        ASSERT_TRUE(session->addFolder({}, "a").has_value());
        ASSERT_TRUE(session->addFolder({}, "b").has_value());
        ASSERT_TRUE(session->addFolder({"b"}, "c").has_value());
        for (const char* name : {"one", "two", "three"}) {
            ASSERT_TRUE(session->addRequest({"a"}, name).has_value());
        }
        ASSERT_TRUE(session->addRequest({"b"}, "x").has_value());
        ASSERT_TRUE(session->addRequest({}, "top").has_value());
        ASSERT_TRUE(session->flush());
        tree->expandAll();
    }

    [[nodiscard]] QTreeWidgetItem* item(const core::ItemPath& path) const {
        return tree->itemFor(session, path);
    }

    /// The tree's own drag data for the row of `path` in `s`.
    std::unique_ptr<QMimeData> dragOf(CollectionSession* s, const core::ItemPath& path) {
        QTreeWidgetItem* row = tree->itemFor(s, path);
        EXPECT_NE(row, nullptr);
        if (row == nullptr) {
            return nullptr;
        }
        tree->setCurrentItem(row);
        return std::unique_ptr<QMimeData>(tree->model()->mimeData({tree->currentIndex()}));
    }

    /// A point on the row of `target` (first column): `where` 0 near its top edge, 1 its middle,
    /// 2 near its bottom edge.
    [[nodiscard]] QPoint pointOn(QTreeWidgetItem* target, int where) const {
        tree->scrollToItem(target);
        const QRect rect = tree->visualItemRect(target);
        const int x = rect.left() + 4;
        switch (where) {
        case 0:
            return {x, rect.top() + 1};
        case 2:
            return {x, rect.bottom() - 1};
        default:
            return {x, rect.center().y()};
        }
    }

    /// Calls the tree's `dragMoveEvent` with `mime` at `pos` (viewport coordinates; QApplication
    /// does not deliver drag events without a real drag); true when the tree accepts it.
    bool dragMove(const QMimeData* mime, const QPoint& pos) {
        // Qt 6.12 adds a QPointF constructor and deprecates this one; older Qt has only this one.
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        QDragMoveEvent move(pos, Qt::MoveAction, mime, Qt::LeftButton, {});
        QT_WARNING_POP
        move.ignore();
        (tree->*(&EventAccess::dragMoveEvent))(&move);
        return move.isAccepted();
    }

    /// Calls the tree's `dropEvent` with `mime` at `pos`; true when the tree accepts it.
    bool drop(const QMimeData* mime, const QPoint& pos) {
        QDropEvent event(pos, Qt::MoveAction, mime, Qt::LeftButton, {});
        event.ignore();
        (tree->*(&EventAccess::dropEvent))(&event);
        return event.isAccepted();
    }

    /// Opens Move to Folder on the current row and runs `act` on the dialog once it shows.
    void withMoveDialog(const std::function<void(MoveToFolderDialog*)>& act) {
        int dialogs = 0;
        QTimer driver;
        QObject::connect(&driver, &QTimer::timeout, [&] {
            if (auto* dialog =
                    qobject_cast<MoveToFolderDialog*>(QApplication::activeModalWidget())) {
                ++dialogs;
                act(dialog);
                if (dialog->isVisible()) {
                    dialog->reject();
                }
            }
        });
        driver.start(20);
        auto* action = tree->findChild<QAction*>("moveToFolderAction");
        ASSERT_NE(action, nullptr);
        ASSERT_TRUE(action->isEnabled());
        action->trigger();
        driver.stop();
        EXPECT_EQ(dialogs, 1);
    }

  public: // plain names for the fixture's state
    QTemporaryDir tmp;
    QString dir;
    MainWindow window;
    CollectionSession* session = nullptr;
    Tree* tree = nullptr;
};

QStringList rowsOf(QTreeWidget* tree) {
    QStringList texts;
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
        texts << (*it)->text(0);
    }
    return texts;
}

} // namespace

TEST_F(CollectionTreeMove, MoveUpDownActions) {
    FIND(up, QAction, *tree, "moveUpAction");
    FIND(down, QAction, *tree, "moveDownAction");
    FIND(toFolder, QAction, *tree, "moveToFolderAction");
    EXPECT_EQ(up->text().remove('&').section('\t', 0, 0), "Move Up");
    EXPECT_EQ(down->text().remove('&').section('\t', 0, 0), "Move Down");
    EXPECT_EQ(toFolder->text().remove('&'), "Move to Folder...");

    tree->setCurrentItem(tree->topLevelItem(0)); // the collection row
    EXPECT_FALSE(up->isEnabled());
    EXPECT_FALSE(down->isEnabled());
    EXPECT_FALSE(toFolder->isEnabled());

    tree->setCurrentItem(item({"a", "one"}));
    EXPECT_FALSE(up->isEnabled());
    EXPECT_TRUE(down->isEnabled());
    EXPECT_TRUE(toFolder->isEnabled());
    tree->setCurrentItem(item({"a", "three"}));
    EXPECT_TRUE(up->isEnabled());
    EXPECT_FALSE(down->isEnabled());

    tree->setCurrentItem(item({"a", "two"}));
    up->trigger();
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET two", "GET one", "GET three"}));
    EXPECT_EQ(tree->currentItem(), item({"a", "two"}));
    EXPECT_FALSE(up->isEnabled());
    down->trigger();
    down->trigger();
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET one", "GET three", "GET two"}));
    EXPECT_FALSE(down->isEnabled());

    // Alt+Up on the focused tree, and the order is saved.
    tree->setFocus();
    QTest::keyClick(tree, Qt::Key_Up, Qt::AltModifier);
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET one", "GET two", "GET three"}));
    QTest::keyClick(tree, Qt::Key_Down, Qt::AltModifier);
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET one", "GET three", "GET two"}));
    ASSERT_TRUE(session->flush());
    const auto* a = core::findFolder(session->collection(), {"a"});
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(a->order, (std::vector<std::string>{"one", "three", "two"}));

    // Move Up on the first row writes nothing.
    tree->setCurrentItem(item({"a", "one"}));
    const auto before = snapshot(dir);
    QSignalSpy moved(session, &CollectionSession::itemMoved);
    tree->setFocus();
    QTest::keyClick(tree, Qt::Key_Up, Qt::AltModifier);
    EXPECT_EQ(snapshot(dir), before);
    EXPECT_EQ(moved.count(), 0);
}

TEST_F(CollectionTreeMove, DropBetween) {
    auto mime = dragOf(session, {"a", "three"});
    ASSERT_NE(mime, nullptr);
    const QPoint aboveOne = pointOn(item({"a", "one"}), 0);
    EXPECT_TRUE(dragMove(mime.get(), aboveOne));
    EXPECT_TRUE(drop(mime.get(), aboveOne));
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET three", "GET one", "GET two"}));

    // Below a row, into another folder: between "x" and nothing (its end).
    mime = dragOf(session, {"a", "one"});
    EXPECT_TRUE(drop(mime.get(), pointOn(item({"b", "x"}), 2)));
    EXPECT_EQ(childTexts(item({"b"})), (QStringList{"c", "GET x", "GET one"}));
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET three", "GET two"}));
    EXPECT_TRUE(QFile::exists(dir + "/b/one.request.yaml"));
    EXPECT_FALSE(QFile::exists(dir + "/a/one.request.yaml"));

    // Onto the middle of a request: below it.
    mime = dragOf(session, {"top"});
    EXPECT_TRUE(drop(mime.get(), pointOn(item({"a", "three"}), 1)));
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET three", "GET top", "GET two"}));

    // Onto its own place: nothing is written.
    const auto before = snapshot(dir);
    QSignalSpy moved(session, &CollectionSession::itemMoved);
    mime = dragOf(session, {"a", "top"});
    EXPECT_TRUE(drop(mime.get(), pointOn(item({"a", "top"}), 0)));
    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET three", "GET top", "GET two"}));
    EXPECT_EQ(snapshot(dir), before);
    EXPECT_EQ(moved.count(), 0);
}

TEST_F(CollectionTreeMove, DropOnFolder) {
    auto mime = dragOf(session, {"a", "one"});
    ASSERT_NE(mime, nullptr);
    EXPECT_TRUE(dragMove(mime.get(), pointOn(item({"b", "c"}), 1)));
    EXPECT_TRUE(drop(mime.get(), pointOn(item({"b", "c"}), 1)));
    EXPECT_EQ(childTexts(item({"b", "c"})), QStringList{"GET one"});
    EXPECT_TRUE(QFile::exists(dir + "/b/c/one.request.yaml"));

    // A folder onto the collection row: at the end of the root.
    mime = dragOf(session, {"b"});
    EXPECT_TRUE(drop(mime.get(), pointOn(tree->topLevelItem(0), 1)));
    EXPECT_EQ(childTexts(tree->topLevelItem(0)), (QStringList{"a", "GET top", "b"}));
    EXPECT_EQ(childTexts(item({"b", "c"})), QStringList{"GET one"});
}

TEST_F(CollectionTreeMove, DropIntoOwnChildIsRefused) {
    const auto before = snapshot(dir);
    QSignalSpy moved(session, &CollectionSession::itemMoved);
    QSignalSpy changed(session, &CollectionSession::structureChanged);
    auto mime = dragOf(session, {"b"});
    ASSERT_NE(mime, nullptr);
    for (const core::ItemPath& target : {core::ItemPath{"b", "c"}, core::ItemPath{"b"}}) {
        const QPoint on = pointOn(item(target), 1);
        EXPECT_FALSE(dragMove(mime.get(), on));
        EXPECT_FALSE(drop(mime.get(), on));
    }
    // Between the rows inside it, too.
    EXPECT_FALSE(drop(mime.get(), pointOn(item({"b", "x"}), 0)));
    EXPECT_EQ(childTexts(item({"b"})), (QStringList{"c", "GET x"}));
    EXPECT_EQ(snapshot(dir), before);
    EXPECT_EQ(moved.count(), 0);
    EXPECT_EQ(changed.count(), 0);
}

TEST_F(CollectionTreeMove, DropFromOtherCollectionIsRefused) {
    CollectionSession* other = window.createCollection(tmp.path() + "/other", "Other");
    ASSERT_NE(other, nullptr);
    ASSERT_TRUE(other->addFolder({}, "inbox").has_value());
    ASSERT_TRUE(other->flush());
    tree->expandAll();
    const auto before = snapshot(dir);
    const auto otherBefore = snapshot(tmp.path() + "/other");

    auto mime = dragOf(session, {"a", "one"});
    ASSERT_NE(mime, nullptr);
    for (QTreeWidgetItem* target : {tree->itemFor(other, {}), tree->itemFor(other, {"inbox"})}) {
        ASSERT_NE(target, nullptr);
        for (int where : {0, 1, 2}) {
            EXPECT_FALSE(dragMove(mime.get(), pointOn(target, where)));
            EXPECT_FALSE(drop(mime.get(), pointOn(target, where)));
        }
    }
    // And the other way round.
    auto otherMime = dragOf(other, {"inbox"});
    EXPECT_FALSE(drop(otherMime.get(), pointOn(item({"a"}), 1)));
    // A drag of another program (or tree) never matches, even with this tree's format.
    QMimeData foreign;
    foreign.setData("application/x-millenium-requester-tree-item", QByteArray("junk"));
    EXPECT_FALSE(drop(&foreign, pointOn(item({"a"}), 1)));

    EXPECT_EQ(childTexts(item({"a"})), (QStringList{"GET one", "GET two", "GET three"}));
    EXPECT_EQ(childTexts(tree->itemFor(other, {"inbox"})), QStringList{});
    EXPECT_EQ(snapshot(dir), before);
    EXPECT_EQ(snapshot(tmp.path() + "/other"), otherBefore);
}

TEST_F(CollectionTreeMove, MoveToFolderDialogListsOnlyValidTargets) {
    tree->setCurrentItem(item({"b"}));
    QStringList rows;
    QString okText;
    QString title;
    withMoveDialog([&](MoveToFolderDialog* dialog) {
        title = dialog->windowTitle();
        if (auto* list = dialog->findChild<QTreeWidget*>("moveToFolderTree")) {
            rows = rowsOf(list);
        }
        if (auto* ok = dialog->findChild<QPushButton*>("moveToFolderMoveButton")) {
            okText = ok->text();
        }
    });
#ifndef Q_OS_MACOS
    EXPECT_EQ(title, "Move to Folder");
#endif
    EXPECT_EQ(okText, "Move");
    EXPECT_EQ(rows, (QStringList{"Shop", "a"})); // not "b" itself nor "c" inside it
    EXPECT_EQ(childTexts(tree->topLevelItem(0)), (QStringList{"a", "b", "GET top"}));

    tree->setCurrentItem(item({"a", "one"}));
    withMoveDialog([&](MoveToFolderDialog* dialog) {
        if (auto* list = dialog->findChild<QTreeWidget*>("moveToFolderTree")) {
            rows = rowsOf(list);
            // The current parent is not pre-selected, and choosing it disables Move and Enter.
            if (list->currentItem() != nullptr) {
                EXPECT_NE(list->currentItem()->text(0), "a");
            }
            list->setCurrentItem(list->findItems("a", Qt::MatchExactly | Qt::MatchRecursive)[0]);
            if (auto* ok = dialog->findChild<QPushButton*>("moveToFolderMoveButton")) {
                EXPECT_FALSE(ok->isEnabled()); // its current parent
            }
            dialog->accept();
            EXPECT_TRUE(dialog->isVisible()); // Enter on the current parent does nothing
        }
    });
    EXPECT_EQ(rows, (QStringList{"Shop", "a", "b", "c"}));
}

TEST_F(CollectionTreeMove, MoveToFolderMovesToTheEnd) {
    tree->setCurrentItem(item({"a", "one"}));
    withMoveDialog([&](MoveToFolderDialog* dialog) {
        auto* list = dialog->findChild<QTreeWidget*>("moveToFolderTree");
        auto* ok = dialog->findChild<QPushButton*>("moveToFolderMoveButton");
        ASSERT_NE(list, nullptr);
        ASSERT_NE(ok, nullptr);
        const auto found = list->findItems("b", Qt::MatchExactly | Qt::MatchRecursive);
        ASSERT_EQ(found.size(), 1);
        list->setCurrentItem(found.front());
        EXPECT_EQ(dialog->chosen(), (core::ItemPath{"b"}));
        ok->click();
    });
    // At the end, not where sorting by name would put it.
    EXPECT_EQ(childTexts(item({"b"})), (QStringList{"c", "GET x", "GET one"}));
    EXPECT_EQ(tree->currentItem(), item({"b", "one"}));
    EXPECT_TRUE(QFile::exists(dir + "/b/one.request.yaml"));

    // Cancel moves nothing.
    const auto before = snapshot(dir);
    withMoveDialog([](MoveToFolderDialog* dialog) { dialog->reject(); });
    EXPECT_EQ(snapshot(dir), before);
}

TEST_F(CollectionTreeMove, SelectionFollowsTheMovedItem) {
    ASSERT_TRUE(session->addRequest({"b"}, "one").has_value()); // b/one is taken
    ASSERT_TRUE(session->flush());
    item({"b"})->setExpanded(false);
    const auto result = tree->moveItem(session, {"a", "one"}, {"b"}, 0);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value_or(core::ItemPath{}), (core::ItemPath{"b", "one-2"}));
    QTreeWidgetItem* moved = item({"b", "one-2"});
    ASSERT_NE(moved, nullptr);
    EXPECT_EQ(tree->currentItem(), moved);
    EXPECT_EQ(moved->text(0), "GET one"); // the shown name stays
    EXPECT_TRUE(item({"b"})->isExpanded());

    // Dropped: the drop's item becomes current too.
    tree->setCurrentItem(item({"top"}));
    auto mime = dragOf(session, {"b", "one-2"});
    tree->setCurrentItem(item({"top"}));
    EXPECT_TRUE(drop(mime.get(), pointOn(item({"a"}), 1)));
    EXPECT_EQ(tree->currentItem(), item({"a", "one-2"}));
}

TEST_F(CollectionTreeMove, DropIndicatorShowsUnderEverySkin) {
    struct SkinReset {
        SkinReset(const SkinReset&) = delete;
        SkinReset& operator=(const SkinReset&) = delete;
        SkinReset() = default;
        ~SkinReset() { mr::ui::applySkin(*qApp, mr::ui::builtInSkins().front()); }
    } reset;
    auto mime = dragOf(session, {"a", "three"});
    ASSERT_NE(mime, nullptr);
    tree->setCurrentItem(item({"top"}));
    for (const auto& skin : mr::ui::builtInSkins()) {
        mr::ui::applySkin(*qApp, skin);
        QTreeWidgetItem* target = item({"a", "one"});
        ASSERT_TRUE(dragMove(mime.get(), pointOn(target, 0))) << skin.id.toStdString();
        const QRect rect = tree->visualItemRect(target);
        const QImage image = tree->viewport()->grab().toImage();
        const QColor line = image.pixelColor(tree->viewport()->width() - 4, rect.top());
        const QColor text = tree->palette().color(QPalette::Text);
        const QColor base = tree->palette().color(QPalette::Base);
        EXPECT_EQ(line.rgb(), text.rgb()) << skin.id.toStdString();
        EXPECT_NE(text.rgb(), base.rgb()) << skin.id.toStdString();
        // Off any row: no indicator.
        const QRect last = tree->visualItemRect(item({"top"})); // the last row
        ASSERT_LT(last.bottom() + 2, tree->viewport()->height()) << "no room below the rows";
        EXPECT_FALSE(dragMove(mime.get(), {4, last.bottom() + 2}));
        const QImage cleared = tree->viewport()->grab().toImage();
        EXPECT_NE(cleared.pixelColor(tree->viewport()->width() - 4, rect.top()).rgb(), text.rgb())
            << skin.id.toStdString();
    }
}

TEST_F(CollectionTreeMove, DropBelowOpenFolderGoesInside) {
    // "b" is open and has children: below its row is above "c", so first inside "b".
    ASSERT_TRUE(item({"b"})->isExpanded());
    auto mime = dragOf(session, {"top"});
    ASSERT_NE(mime, nullptr);
    EXPECT_TRUE(dragMove(mime.get(), pointOn(item({"b"}), 2)));
    EXPECT_TRUE(drop(mime.get(), pointOn(item({"b"}), 2)));
    EXPECT_EQ(childTexts(item({"b"})), (QStringList{"GET top", "c", "GET x"}));
    EXPECT_TRUE(QFile::exists(dir + "/b/top.request.yaml"));

    // A closed folder: below its row is after it.
    item({"a"})->setExpanded(false);
    mime = dragOf(session, {"b", "top"});
    EXPECT_TRUE(drop(mime.get(), pointOn(item({"a"}), 2)));
    EXPECT_EQ(childTexts(tree->topLevelItem(0)), (QStringList{"a", "GET top", "b"}));

    // An open folder below itself is refused (it cannot go inside itself).
    const auto before = snapshot(dir);
    mime = dragOf(session, {"b"});
    EXPECT_FALSE(dragMove(mime.get(), pointOn(item({"b"}), 2)));
    EXPECT_FALSE(drop(mime.get(), pointOn(item({"b"}), 2)));
    EXPECT_EQ(snapshot(dir), before);
}
