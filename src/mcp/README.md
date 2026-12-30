# mr_mcp

**Owns:** the built-in MCP server that `millenium_requester --mcp <collection-dir>` runs for an AI
agent over stdin/stdout. `mr_mcp_protocol` (Qt-free: `protocol.h`) holds the newline-delimited
JSON-RPC 2.0 framing, the MCP methods (`initialize`, `ping`, `tools/list`, `tools/call`) and the
tool registry. `mr_mcp` (`run_mcp.h`) holds the stdio loop and the tools, which go through
`mr_ui`'s headless `CollectionSession`, the send pipeline and the run order, so what an agent
writes is what the app itself would write.

**Must not:** open a socket; write anything but JSON-RPC lines to stdout; return secret values,
current values, tokens or cookie values; send a request unless the user turned on Preferences ›
Let AI agents send requests.

**Depends on:** `mr_ui`, `mr_storage`, `mr_openapi`, `mr_scripting`, `mr_http`, `mr_core`, Qt 6 Core
and Concurrent, nlohmann/json. Rules, tools and messages: [docs/mcp.md](../../docs/mcp.md).

**Test:** `ctest --preset dev -R 'Protocol|Server|Tools|Mcp'` (`McpEndToEnd` runs the app binary).
