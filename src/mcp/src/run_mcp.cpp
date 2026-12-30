#include "mr/mcp/run_mcp.h"

#include "mr/mcp/protocol.h"
#include "stdio_loop.h"

#include <QString>

#ifndef MR_APP_VERSION
#error "MR_APP_VERSION must be defined by the build (PROJECT_VERSION)"
#endif

namespace mr::mcp {

int runMcp(const QString& dir) {
    (void)dir; // the tools that use it come with the read and write tools
    Server server(MR_APP_VERSION);
    return runStdio(server);
}

} // namespace mr::mcp
