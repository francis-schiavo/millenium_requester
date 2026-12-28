#include <chrono>
#include <gtest/gtest.h>
#include <mr/core/collection.h>
#include <string>
#include <vector>

using namespace mr::core;

namespace {
RequestItem req(std::string slug, std::string name) {
    RequestItem r;
    r.slug = std::move(slug);
    r.name = std::move(name);
    return r;
}
Folder folder(std::string slug, std::string name) {
    Folder f;
    f.slug = std::move(slug);
    f.name = std::move(name);
    return f;
}
using Slugs = std::vector<std::string>;
} // namespace

TEST(Collection, SlugifyMakesFileSafeNames) {
    EXPECT_EQ(slugify("Create pet"), "create-pet");
    EXPECT_EQ(slugify("a/b\\c:d*e?"), "a-b-c-d-e");
    EXPECT_EQ(slugify("  --Hello__World--  "), "hello-world");
    EXPECT_EQ(slugify("Créer"), "cr-er");
    EXPECT_EQ(slugify("***"), "untitled");
    EXPECT_EQ(slugify("CON"), "con-item");
    EXPECT_EQ(slugify("lpt9"), "lpt9-item");
    EXPECT_EQ(slugify("console"), "console");
    EXPECT_EQ(slugify(std::string(200, 'a')).size(), 60u);
}

TEST(Collection, UniqueSlugAppendsCounter) {
    Folder f;
    f.requests = {req("create-pet", "Create pet"), req("create-pet-2", "Create pet")};
    EXPECT_EQ(uniqueSlug(f, "Create pet"), "create-pet-3");
    EXPECT_EQ(uniqueSlug(f, "Other"), "other");
    f.folders = {folder("other", "Other")};
    EXPECT_EQ(uniqueSlug(f, "Other"), "other-2");
}

TEST(Collection, UniqueSlugIgnoresCase) {
    Folder f;
    f.requests = {req("Health", "Health")};
    EXPECT_EQ(uniqueSlug(f, "health"), "health-2");
}

TEST(Collection, DisplayOrderFollowsOrderThenNames) {
    Folder f;
    f.folders = {folder("a", "a")};
    f.requests = {req("b", "b"), req("c", "c")};
    f.order = {"b", "ghost"};
    EXPECT_EQ(displayOrder(f), (Slugs{"b", "a", "c"}));
}

TEST(Collection, DisplayOrderOfTenThousandItemsIsFast) {
    Folder f = folder("f", "F");
    for (int i = 0; i < 10000; ++i) {
        f.requests.push_back(req("r" + std::to_string(i), "R" + std::to_string(i)));
    }
    Slugs expected;
    for (int i = 9999; i >= 0; --i) {
        expected.push_back("r" + std::to_string(i));
    }
    f.order = expected;
    for (int i = 0; i < 100; ++i) {
        f.order.push_back("unknown" + std::to_string(i));
    }
    const auto start = std::chrono::steady_clock::now();
    const auto result = displayOrder(f);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(result, expected);
    EXPECT_LT(elapsed, std::chrono::milliseconds(500));
}

TEST(Collection, AddRequestAppendsToOrder) {
    Collection c;
    c.root.folders = {folder("pets", "Pets")};
    auto p = addRequest(c, {"pets"}, "List pets", {});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"pets", "list-pets"}));
    const Folder* pets = findFolder(c, {"pets"});
    ASSERT_NE(pets, nullptr);
    EXPECT_EQ(pets->order.back(), "list-pets");
    EXPECT_NE(findRequest(c, *p), nullptr);
}

TEST(Collection, AddToMissingFolderFails) {
    Collection c;
    EXPECT_EQ(addRequest(c, {"nope"}, "x", {}), std::nullopt);
    EXPECT_EQ(addFolder(c, {"nope"}, "x"), std::nullopt);
}

TEST(Collection, RenameKeepsPositionAndChangesSlug) {
    Collection c;
    c.root.requests = {req("a", "a"), req("b", "b"), req("c", "c")};
    c.root.order = {"a", "b", "c"};
    auto p = renameItem(c, {"b"}, "Zed");
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"zed"}));
    EXPECT_EQ(c.root.order, (Slugs{"a", "zed", "c"}));
    ASSERT_NE(findRequest(c, {"zed"}), nullptr);
    EXPECT_EQ(findRequest(c, {"zed"})->name, "Zed");
    EXPECT_EQ(findRequest(c, {"b"}), nullptr);
}

TEST(Collection, RenameToSameNameKeepsSlug) {
    Collection c;
    c.root.requests = {req("create-pet", "Create pet")};
    c.root.order = {"create-pet"};
    auto p = renameItem(c, {"create-pet"}, "Create pet");
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"create-pet"}));
    EXPECT_EQ(c.root.order, (Slugs{"create-pet"}));
}

TEST(Collection, DuplicatePlacesCopyAfterOriginal) {
    Collection c;
    c.root.requests = {req("a", "A"), req("b", "B")};
    c.root.requests[0].request.url = "http://x";
    c.root.order = {"a", "b"};
    auto p = duplicateRequest(c, {"a"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"a-copy"}));
    const RequestItem* copy = findRequest(c, *p);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(copy->name, "A copy");
    EXPECT_EQ(copy->request, findRequest(c, {"a"})->request);
    EXPECT_EQ(c.root.order, (Slugs{"a", "a-copy", "b"}));
}

TEST(Collection, RemoveDeletesItemAndOrderEntry) {
    Collection c;
    c.root.folders = {folder("f", "F")};
    c.root.requests = {req("a", "A")};
    c.root.order = {"f", "a"};
    EXPECT_TRUE(removeItem(c, {"a"}));
    EXPECT_EQ(c.root.order, (Slugs{"f"}));
    EXPECT_TRUE(c.root.requests.empty());
    EXPECT_TRUE(removeItem(c, {"f"}));
    EXPECT_TRUE(c.root.order.empty());
    EXPECT_FALSE(removeItem(c, {"f"}));
    EXPECT_FALSE(removeItem(c, {}));
}

TEST(Collection, RenameHandNamedItemToItsLowerCaseSlug) {
    Collection c;
    c.root.folders.push_back(folder("Zoo", "Zoo"));
    c.root.order = {"Zoo"};
    auto p = renameItem(c, {"Zoo"}, "zoo");
    ASSERT_TRUE(p);
    EXPECT_EQ(*p, ItemPath{"zoo"});
    EXPECT_EQ(c.root.order, std::vector<std::string>{"zoo"});
}

TEST(Collection, SlugCutOnDashIsTrimmed) {
    const std::string slug = slugify(std::string(59, 'a') + " b");
    EXPECT_EQ(slug, std::string(59, 'a'));
    EXPECT_NE(slug.back(), '-');
}

TEST(Collection, RenameCollidingWithSiblingGetsCounter) {
    Collection c;
    c.root.requests = {req("a", "A"), req("b", "B")};
    c.root.order = {"a", "b"};
    auto p = renameItem(c, {"b"}, "A");
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"a-2"}));
    EXPECT_EQ(c.root.order, (Slugs{"a", "a-2"}));
    EXPECT_NE(findRequest(c, {"a"}), nullptr);
    EXPECT_EQ(findRequest(c, {"a-2"})->name, "A");
}

TEST(Collection, DuplicateMissingFromOrderIsAppended) {
    Collection c;
    c.root.requests = {req("a", "A"), req("b", "B")};
    c.root.order = {"b"};
    auto p = duplicateRequest(c, {"a"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(c.root.order, (Slugs{"b", "a-copy"}));
}

TEST(Collection, DuplicateFolderCopiesTreeAfterOriginal) {
    Collection c;
    Folder pets = folder("pets", "Pets");
    pets.preRequestScript = "pre();";
    pets.testScript = "test();";
    pets.auth.kind = AuthKind::Bearer;
    Folder inner = folder("inner", "Inner");
    inner.requests = {req("a", "A")};
    inner.order = {"a"};
    pets.folders = {inner};
    pets.requests = {req("b", "B")};
    pets.order = {"b", "inner"};
    c.root.folders = {pets, folder("z", "Z")};
    c.root.order = {"pets", "z"};
    auto p = duplicateFolder(c, {"pets"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"pets-copy"}));
    EXPECT_EQ(c.root.order, (Slugs{"pets", "pets-copy", "z"}));
    const Folder* copy = findFolder(c, *p);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(copy->name, "Pets copy");
    Folder expected = *findFolder(c, {"pets"});
    expected.slug = "pets-copy";
    expected.name = "Pets copy";
    EXPECT_EQ(*copy, expected);
    EXPECT_NE(findRequest(c, {"pets-copy", "inner", "a"}), nullptr);
}

TEST(Collection, DuplicateFolderAvoidsSiblingSlug) {
    Collection c;
    c.root.folders = {folder("pets", "Pets"), folder("pets-copy", "Pets copy")};
    c.root.order = {"pets", "pets-copy"};
    auto p = duplicateFolder(c, {"pets"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"pets-copy-2"}));
    EXPECT_EQ(c.root.order, (Slugs{"pets", "pets-copy-2", "pets-copy"}));
}

TEST(Collection, DuplicateFolderRefusesRootAndMissing) {
    Collection c;
    c.root.requests = {req("a", "A")};
    c.root.order = {"a"};
    EXPECT_FALSE(duplicateFolder(c, {}).has_value());
    EXPECT_FALSE(duplicateFolder(c, {"nope"}).has_value());
    EXPECT_FALSE(duplicateFolder(c, {"a"}).has_value()); // a request, not a folder
    EXPECT_EQ(c.root.order, (Slugs{"a"}));
}

TEST(Collection, DuplicateFolderMissingFromOrderIsAppended) {
    Collection c;
    c.root.folders = {folder("f", "F")};
    c.root.requests = {req("b", "B")};
    c.root.order = {"b"};
    auto p = duplicateFolder(c, {"f"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(c.root.order, (Slugs{"b", "f-copy"}));
}

TEST(Collection, DuplicateNestedFolder) {
    Collection c;
    Folder outer = folder("outer", "Outer");
    Folder inner = folder("inner", "Inner");
    inner.requests = {req("a", "A")};
    inner.order = {"a"};
    outer.folders = {inner};
    outer.order = {"inner"};
    c.root.folders = {outer};
    c.root.order = {"outer"};
    auto p = duplicateFolder(c, {"outer", "inner"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"outer", "inner-copy"}));
    EXPECT_NE(findRequest(c, {"outer", "inner-copy", "a"}), nullptr);
    EXPECT_EQ(findFolder(c, {"outer"})->order, (Slugs{"inner", "inner-copy"}));
}

TEST(Collection, DisplayOrderDedupesAndSortsCaseInsensitivelyFoldersFirst) {
    Folder f;
    f.folders = {folder("zeta", "Zeta"), folder("alpha", "alpha")};
    f.requests = {req("beta", "Beta"), req("apple", "apple"), req("listed", "Listed")};
    f.order = {"listed", "listed", "ghost", "listed"};
    EXPECT_EQ(displayOrder(f), (Slugs{"listed", "alpha", "zeta", "apple", "beta"}));
}

TEST(Collection, RemoveNestedItem) {
    Collection c;
    Folder outer = folder("outer", "Outer");
    Folder inner = folder("inner", "Inner");
    inner.requests = {req("a", "A"), req("b", "B")};
    inner.order = {"a", "b"};
    outer.folders = {inner};
    outer.order = {"inner"};
    c.root.folders = {outer};
    c.root.order = {"outer"};
    EXPECT_TRUE(removeItem(c, {"outer", "inner", "a"}));
    const Folder* in = findFolder(c, {"outer", "inner"});
    ASSERT_NE(in, nullptr);
    EXPECT_EQ(in->order, (Slugs{"b"}));
    EXPECT_EQ(in->requests.size(), 1u);
    EXPECT_FALSE(removeItem(c, {"outer", "inner", "a"}));
    EXPECT_FALSE(removeItem(c, {"outer", "nope", "b"}));
    EXPECT_TRUE(removeItem(c, {"outer", "inner"}));
    EXPECT_TRUE(findFolder(c, {"outer"})->order.empty());
}

TEST(Collection, MoveWithinFolder) {
    Collection c;
    c.root.requests = {req("a", "A"), req("b", "B"), req("c", "C")};
    const auto path = moveItem(c, {"c"}, {}, 0);
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (ItemPath{"c"}));
    EXPECT_EQ(displayOrder(c.root), (Slugs{"c", "a", "b"}));
    EXPECT_EQ(c.root.order, (Slugs{"c", "a", "b"}));
}

TEST(Collection, MoveToSamePlaceChangesNothing) {
    Collection c;
    c.root.requests = {req("a", "A"), req("b", "B"), req("c", "C")};
    const Collection copy = c;
    ASSERT_TRUE(moveItem(c, {"b"}, {}, 1).has_value());
    EXPECT_EQ(copy, c);
}

TEST(Collection, MoveIntoOtherFolder) {
    Collection c;
    c.root.folders = {folder("f", "F")};
    c.root.requests = {req("x", "X"), req("y", "Y")};
    c.root.order = {"x", "y", "f"};
    c.root.folders[0].requests = {req("p", "P")};
    const auto path = moveItem(c, {"x"}, {"f"}, 0);
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (ItemPath{"f", "x"}));
    EXPECT_EQ(c.root.order, (Slugs{"y", "f"}));
    EXPECT_EQ(c.root.folders[0].order, (Slugs{"x", "p"}));
    ASSERT_NE(findRequest(c, {"f", "x"}), nullptr);
    EXPECT_EQ(findRequest(c, {"x"}), nullptr);
}

TEST(Collection, MoveKeepsNameOnSlugClash) {
    Collection c;
    c.root.folders = {folder("f", "F")};
    c.root.folders[0].requests = {req("X", "Other")};
    c.root.requests = {req("x", "Mine")};
    const auto path = moveItem(c, {"x"}, {"f"}, 1);
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, (ItemPath{"f", "x-2"}));
    EXPECT_EQ(findRequest(c, *path)->name, "Mine");
    EXPECT_EQ(c.root.folders[0].order, (Slugs{"X", "x-2"}));
}

TEST(Collection, FolderCannotMoveIntoItself) {
    Collection c;
    c.root.folders = {folder("f", "F")};
    c.root.folders[0].folders = {folder("g", "G")};
    EXPECT_FALSE(canMoveInto(c, {"f"}, {"f", "g"}));
    EXPECT_FALSE(canMoveInto(c, {"f"}, {"f"}));
    EXPECT_FALSE(moveItem(c, {"f"}, {"f", "g"}, 0).has_value());
    EXPECT_TRUE(canMoveInto(c, {"f"}, {}));
    EXPECT_FALSE(canMoveInto(c, {"nope"}, {}));
    EXPECT_FALSE(canMoveInto(c, {"f"}, {"nope"}));
}

TEST(Collection, MoveClampsIndex) {
    Collection c;
    c.root.requests = {req("a", "A"), req("b", "B"), req("c", "C")};
    ASSERT_TRUE(moveItem(c, {"a"}, {}, 99).has_value());
    EXPECT_EQ(displayOrder(c.root), (Slugs{"b", "c", "a"}));
}
