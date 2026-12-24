// The manual's route table (chapter 13) against the routes the mock server lists in its 404, so the
// two cannot drift apart.
#include "mock_test_helpers.h"

#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using mock_test::bodyJson;
using mock_test::call;
using mock_test::req;

const std::string kChapter = std::string(MR_MANUAL_DIR) + "/13-samples-and-mock-server.md";

/// The routes in the first column of the table under `## Routes`, in order (every `` `...` ``).
std::vector<std::string> chapterRoutes(const std::string& markdown) {
    std::istringstream in(markdown);
    std::vector<std::string> routes;
    bool inSection = false;
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("## ")) {
            inSection = line == "## Routes";
            continue;
        }
        if (!inSection || !line.starts_with("| `")) {
            continue;
        }
        const auto cellEnd = line.find(" |", 1);
        const std::string cell = line.substr(1, cellEnd - 1);
        for (std::size_t open = cell.find('`'); open != std::string::npos;) {
            const auto close = cell.find('`', open + 1);
            if (close == std::string::npos) {
                break;
            }
            routes.push_back(cell.substr(open + 1, close - open - 1));
            open = cell.find('`', close + 1);
        }
    }
    return routes;
}

TEST(MockDocs, RouteTableMatchesTheServer) {
    std::ifstream file(kChapter, std::ios::binary);
    ASSERT_TRUE(file) << kChapter;
    const std::string markdown{std::istreambuf_iterator<char>(file),
                               std::istreambuf_iterator<char>()};
    const auto documented = chapterRoutes(markdown);
    ASSERT_FALSE(documented.empty()) << "no route table under ## Routes";

    const auto res = call(req("GET", "/no-such-route"));
    ASSERT_EQ(res.status, 404);
    const auto listed = bodyJson(res).at("routes").get<std::vector<std::string>>();

    EXPECT_EQ(documented, listed) << "the table must list the 404's routes, in its order";
    EXPECT_EQ(std::set<std::string>(documented.begin(), documented.end()).size(), documented.size())
        << "a route is listed twice";
}

} // namespace
