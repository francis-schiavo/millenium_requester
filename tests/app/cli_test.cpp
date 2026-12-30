#include "cli.h"

#include <gtest/gtest.h>

using mr::app::CliAction;
using mr::app::parseCli;

TEST(Cli, ParsesOptions) {
    EXPECT_EQ(parseCli({}), CliAction::Run);
    EXPECT_EQ(parseCli({"--version"}), CliAction::PrintVersion);
    EXPECT_EQ(parseCli({"--smoke-test"}), CliAction::SmokeTest);
    EXPECT_EQ(parseCli({"--nope"}), CliAction::Usage);
    EXPECT_EQ(parseCli({"--version", "--smoke-test"}), CliAction::Usage);
}

TEST(Cli, VersionTextCarriesProjectVersion) {
    EXPECT_EQ(mr::app::versionText(), QString("Millenium Requester ") + MR_EXPECTED_VERSION);
}

TEST(Cli, UsageMentionsOptions) {
    EXPECT_TRUE(mr::app::usageText().contains("--version"));
    EXPECT_TRUE(mr::app::usageText().contains("--smoke-test"));
}

TEST(Cli, McpNeedsDir) {
    EXPECT_EQ(parseCli({"--mcp"}), CliAction::Usage);
    EXPECT_EQ(mr::app::parseCliArgs({"--mcp"}).action, CliAction::Usage);
    EXPECT_EQ(parseCli({"--mcp", "a", "b"}), CliAction::Usage);
}

TEST(Cli, McpWithDir) {
    const auto parsed = mr::app::parseCliArgs({"--mcp", "/tmp/pets"});
    EXPECT_EQ(parsed.action, CliAction::Mcp);
    EXPECT_EQ(parsed.dir, "/tmp/pets");
    EXPECT_TRUE(mr::app::usageText().contains("--mcp <collection-dir>"));
}
