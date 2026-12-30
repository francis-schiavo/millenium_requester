/// @file
/// `millenium_requester --mcp <collection-dir>`: the MCP server over stdin and stdout.
#pragma once

#include <QString>

namespace mr::mcp {

/// Serves MCP for the collection in `dir` on stdin/stdout until stdin closes; returns the exit
/// code (0). Needs a `QCoreApplication` (no GUI). stdout carries only JSON-RPC lines; anything
/// else goes to stderr.
int runMcp(const QString& dir);

} // namespace mr::mcp
