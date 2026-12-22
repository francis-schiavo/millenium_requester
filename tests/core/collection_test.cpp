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
