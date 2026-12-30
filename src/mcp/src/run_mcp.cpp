#include "mr/mcp/run_mcp.h"

#include "mr/mcp/protocol.h"
#include "stdio_loop.h"
#include "tools.h"

#include <QSettings>
#include <QString>

#ifndef MR_APP_VERSION
#error "MR_APP_VERSION must be defined by the build (PROJECT_VERSION)"
#endif

namespace mr::mcp {

int runMcp(const QString& dir) {
    QSettings settings;
    McpContext context(dir, &settings);
    Server server(MR_APP_VERSION);
    addTools(server, context);
    return runStdio(server);
}

} // namespace mr::mcp
