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
