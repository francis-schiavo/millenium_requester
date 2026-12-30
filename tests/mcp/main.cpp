#include <QCoreApplication>
#include <QStandardPaths>
#include <gtest/gtest.h>

/// The MCP tests need only a core application, as `--mcp` does.
int main(int argc, char* argv[]) {
    QStandardPaths::setTestModeEnabled(true);
    const QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
