/// @file
/// Internal: the stdin/stdout loop of the MCP server.
#pragma once

#include <QByteArray>
#include <QObject>

namespace mr::mcp {

class Server;

/// Carries what the stdin thread read to the main thread (its signals are queued across threads).
class StdinRelay : public QObject {
    Q_OBJECT
  signals:
    /// One complete input line.
    void lineRead(QByteArray line);
    /// stdin closed.
    void finished();
};

/// Reads stdin on a worker thread and answers each line on the main thread (the thread of the
/// `QCoreApplication`, which must exist), one JSON reply per line on stdout, flushed at once.
/// Returns 0 when stdin closes.
int runStdio(Server& server);

} // namespace mr::mcp
