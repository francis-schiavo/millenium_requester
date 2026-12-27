#include "mock_controller.h"

#include "mr/http/mock_server.h"

#include <QObject>
#include <QSettings>
#include <QString>
#include <QVariant>
#include <algorithm>
#include <cstdint>

namespace mr::ui::detail {

std::uint16_t mockServerPort(const QSettings& settings) {
    bool ok = false;
    const qlonglong value = settings.value(kMockPortKey).toLongLong(&ok);
    if (!ok) {
        return http::kMockDefaultPort;
    }
    return static_cast<std::uint16_t>(std::clamp<qlonglong>(value, kMockMinPort, kMockMaxPort));
}

MockController::MockController(QSettings* settings, QObject* parent)
    : QObject(parent), settings_(settings) {
    setObjectName("mockController");
}

MockController::~MockController() { server_.stop(); }

bool MockController::start() {
    if (server_.isRunning()) {
        return true;
    }
    const std::uint16_t port =
        settings_ != nullptr ? mockServerPort(*settings_) : http::kMockDefaultPort;
    const http::MockStart started = server_.start(port);
    if (!started.ok) {
        emit runningChanged(false, QString::fromStdString(started.error));
        return false;
    }
    emit runningChanged(true, runningText(server_.port()));
    return true;
}

void MockController::stop() {
    if (!server_.isRunning()) {
        return;
    }
    server_.stop();
    emit runningChanged(false, QString());
}

bool MockController::isRunning() const { return server_.isRunning(); }

std::uint16_t MockController::port() const { return server_.port(); }

QString MockController::runningText(std::uint16_t port) {
    return QString("Mock server: http://127.0.0.1:%1").arg(port);
}

} // namespace mr::ui::detail
