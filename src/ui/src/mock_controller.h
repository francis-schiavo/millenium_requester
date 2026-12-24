/// @file
/// Tools › Mock Server: starts and stops the in-app mock server on the port preference.
#pragma once

#include "mr/http/mock_server.h"

#include <QObject>
#include <QString>
#include <cstdint>

class QSettings;

namespace mr::ui::detail {

/// Settings key of the mock server port (1024 to 65535, default 8086).
inline constexpr auto kMockPortKey = "mock/port";
/// Lowest port the `Mock server port` preference allows.
inline constexpr int kMockMinPort = 1024;
/// Highest port the `Mock server port` preference allows.
inline constexpr int kMockMaxPort = 65535;

/// The mock server port from `settings`, clamped to 1024..65535; 8086 when unset or not a number.
std::uint16_t mockServerPort(const QSettings& settings);

/// Owns the app's `http::MockServer`. The server never starts by itself: only `start` (Tools ›
/// Mock Server) starts it, on the port in `settings` at that moment; it stops on `stop` and when
/// the controller is destroyed. Lives on the UI thread; `start` binds and spawns the server's
/// thread and returns at once, `stop` returns within about a second.
class MockController : public QObject {
    Q_OBJECT
  public:
    /// A stopped controller reading the port from `settings` (may be null: the default port; must
    /// outlive the controller).
    explicit MockController(QSettings* settings, QObject* parent = nullptr);

    /// Stops the server.
    ~MockController() override;

    MockController(const MockController&) = delete;
    MockController& operator=(const MockController&) = delete;
    MockController(MockController&&) = delete;
    MockController& operator=(MockController&&) = delete;

    /// Starts the server on the port preference. Emits `runningChanged(true, "Mock server:
    /// http://127.0.0.1:<port>")` on success, else `runningChanged(false, <error>)` (for a busy
    /// port `Port <port> is in use; change it in Preferences`). Returns whether it runs; true at
    /// once when it already runs.
    bool start();

    /// Stops the server and emits `runningChanged(false, "")`; does nothing when it is stopped.
    void stop();

    /// Whether the server is running.
    [[nodiscard]] bool isRunning() const;

    /// The port the server listens on; 0 when stopped.
    [[nodiscard]] std::uint16_t port() const;

    /// The status bar text for a server on `port`: `Mock server: http://127.0.0.1:<port>`.
    static QString runningText(std::uint16_t port);

  signals:
    /// The server started (`running`, `message` the status bar text) or stopped (`message`
    /// empty) or failed to start (not `running`, `message` the reason).
    void runningChanged(bool running, const QString& message);

  private:
    QSettings* settings_;
    http::MockServer server_;
};

} // namespace mr::ui::detail
