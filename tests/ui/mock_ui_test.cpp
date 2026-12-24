#include "mock_controller.h"
#include "mr/http/mock_server.h"
#include "mr/ui/main_window.h"

#include <QAction>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>
#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>

namespace {

using mr::http::MockServer;
using mr::ui::MainWindow;

/// A port nothing listens on right now: the one the system picks for a throwaway server.
std::uint16_t freePort() {
    MockServer probe;
    const auto started = probe.start(0);
    EXPECT_TRUE(started.ok) << started.error;
    const std::uint16_t port = probe.port();
    probe.stop();
    return port;
}

/// Whether a server can bind 127.0.0.1:`port` (it is released again at once).
bool portIsFree(std::uint16_t port) {
    MockServer probe;
    const bool ok = probe.start(port).ok;
    probe.stop();
    return ok;
}

/// A temp INI settings file and helpers for a window on it.
class MockUi : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        iniPath = tmp.path() + "/settings.ini";
    }

    /// A fresh, shown window on its own QSettings over the INI file.
    std::unique_ptr<MainWindow> makeWindow() {
        settings = std::make_unique<QSettings>(iniPath, QSettings::IniFormat);
        auto window = std::make_unique<MainWindow>(settings.get());
        window->show();
        return window;
    }

    /// Stores `port` as the mock server port preference.
    void setPort(std::uint16_t port) const {
        QSettings ini(iniPath, QSettings::IniFormat);
        ini.setValue(mr::ui::detail::kMockPortKey, port);
    }

    QTemporaryDir tmp;
    QString iniPath;
    std::unique_ptr<QSettings> settings;
};

QString mockText(std::uint16_t port) {
    return QString("Mock server: http://127.0.0.1:%1").arg(port);
}

} // namespace

TEST_F(MockUi, StartStopFromMenu) {
    const std::uint16_t port = freePort();
    setPort(port);
    auto window = makeWindow();
    FIND(action, QAction, *window, "actionMockServer");
    FIND(label, QLabel, *window, "mockStatus");
    EXPECT_TRUE(action->isCheckable());
    EXPECT_EQ(action->text(), QString("Mock Server"));
    EXPECT_TRUE(action->shortcut().isEmpty());
    EXPECT_FALSE(action->isChecked());
    EXPECT_TRUE(label->isHidden());

    QElapsedTimer timer;
    timer.start();
    action->trigger();
    EXPECT_LT(timer.elapsed(), 100) << "starting must not block the UI";
    EXPECT_TRUE(action->isChecked());
    EXPECT_FALSE(label->isHidden());
    EXPECT_EQ(label->text(), mockText(port));

    FIND(url, QLineEdit, *window, "urlEdit");
    FIND(send, QPushButton, *window, "sendButton");
    FIND(status, QLabel, *window, "statusLabel");
    url->setText(QString("http://127.0.0.1:%1/json").arg(port));
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitForContains([&] { return status->text(); }, "200 OK"));

    timer.restart();
    action->trigger();
    EXPECT_LT(timer.elapsed(), 1000) << "stopping must be prompt";
    EXPECT_FALSE(action->isChecked());
    EXPECT_TRUE(label->isHidden());
    EXPECT_TRUE(portIsFree(port));
}

TEST_F(MockUi, PortInUse) {
    MockServer other;
    ASSERT_TRUE(other.start(0).ok);
    const std::uint16_t port = other.port();
    setPort(port);
    auto window = makeWindow();
    FIND(action, QAction, *window, "actionMockServer");
    FIND(label, QLabel, *window, "mockStatus");
    FIND(message, QLabel, *window, "statusMessage");

    action->trigger();
    EXPECT_FALSE(action->isChecked());
    EXPECT_TRUE(label->isHidden());
    EXPECT_EQ(message->text(), QString("Port %1 is in use; change it in Preferences").arg(port));
    // Also in a warning box over the window, so it cannot be missed.
    auto* box = window->findChild<QMessageBox*>("mockServerError");
    ASSERT_NE(box, nullptr);
    EXPECT_TRUE(box->isVisible());
    EXPECT_EQ(box->parentWidget(), window.get());
    EXPECT_EQ(box->icon(), QMessageBox::Warning);
    EXPECT_EQ(box->text(), QString("Port %1 is in use; change it in Preferences").arg(port));
    box->close();
    ASSERT_TRUE(
        waitFor([&] { return window->findChild<QMessageBox*>("mockServerError") == nullptr; },
                [] { return QString("box still there"); }));
    auto* controller = window->findChild<mr::ui::detail::MockController*>();
    ASSERT_NE(controller, nullptr);
    EXPECT_FALSE(controller->isRunning());

    // Once the port is free, the same action starts the server.
    other.stop();
    action->trigger();
    EXPECT_TRUE(action->isChecked());
    EXPECT_EQ(label->text(), mockText(port));
}

TEST_F(MockUi, PortPreference) {
    {
        QSettings ini(iniPath, QSettings::IniFormat);
        EXPECT_EQ(mr::ui::detail::mockServerPort(ini), mr::http::kMockDefaultPort);
        ini.setValue(mr::ui::detail::kMockPortKey, 80);
        EXPECT_EQ(mr::ui::detail::mockServerPort(ini), 1024);
        ini.setValue(mr::ui::detail::kMockPortKey, 0);
        EXPECT_EQ(mr::ui::detail::mockServerPort(ini), 1024);
        ini.setValue(mr::ui::detail::kMockPortKey, 70000);
        EXPECT_EQ(mr::ui::detail::mockServerPort(ini), 65535);
        ini.setValue(mr::ui::detail::kMockPortKey, "abc");
        EXPECT_EQ(mr::ui::detail::mockServerPort(ini), mr::http::kMockDefaultPort);
        ini.remove(mr::ui::detail::kMockPortKey);
    }
    const std::uint16_t first = freePort();
    auto window = makeWindow();
    FIND(prefs, QAction, *window, "preferencesAction");
    FIND(action, QAction, *window, "actionMockServer");
    FIND(label, QLabel, *window, "mockStatus");

    prefs->trigger();
    QWidget* dialog = nullptr;
    ASSERT_TRUE(waitFor(
        [&] { return (dialog = window->findChild<QWidget*>("preferencesDialog")) != nullptr; },
        [] { return QString("no dialog"); }));
    FIND(spin, QSpinBox, *dialog, "mockPortSpin");
    EXPECT_EQ(spin->minimum(), 1024);
    EXPECT_EQ(spin->maximum(), 65535);
    EXPECT_EQ(spin->value(), 8086);
    spin->setValue(first);
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    ASSERT_NE(buttons, nullptr);
    QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return window->findChild<QWidget*>("preferencesDialog") == nullptr; },
                        [] { return QString("dialog still open"); }));
    EXPECT_EQ(settings->value(mr::ui::detail::kMockPortKey).toInt(), first);

    action->trigger();
    ASSERT_TRUE(action->isChecked());
    EXPECT_EQ(label->text(), mockText(first));

    // A running server keeps its port until it is restarted.
    const std::uint16_t second = freePort();
    settings->setValue(mr::ui::detail::kMockPortKey, second);
    EXPECT_EQ(label->text(), mockText(first));
    EXPECT_FALSE(portIsFree(first));
    action->trigger();
    action->trigger();
    ASSERT_TRUE(action->isChecked());
    EXPECT_EQ(label->text(), mockText(second));
    EXPECT_TRUE(portIsFree(first));
}

TEST_F(MockUi, NeverStartsByItself) {
    const bool defaultWasFree = portIsFree(mr::http::kMockDefaultPort);
    {
        auto window = makeWindow();
        FIND(action, QAction, *window, "actionMockServer");
        FIND(label, QLabel, *window, "mockStatus");
        EXPECT_FALSE(action->isChecked());
        EXPECT_TRUE(label->isHidden());
        if (defaultWasFree) {
            EXPECT_TRUE(portIsFree(mr::http::kMockDefaultPort));
        }
        // Started and quit: the next run still starts with the server off.
        const std::uint16_t port = freePort();
        settings->setValue(mr::ui::detail::kMockPortKey, port);
        action->trigger();
        ASSERT_TRUE(action->isChecked());
        window->close();
    }
    auto restored = makeWindow();
    FIND(action, QAction, *restored, "actionMockServer");
    FIND(label, QLabel, *restored, "mockStatus");
    EXPECT_FALSE(action->isChecked());
    EXPECT_TRUE(label->isHidden());
    auto* controller = restored->findChild<mr::ui::detail::MockController*>();
    ASSERT_NE(controller, nullptr);
    EXPECT_FALSE(controller->isRunning());
    EXPECT_TRUE(portIsFree(mr::ui::detail::mockServerPort(*settings)));
}

TEST_F(MockUi, StopsOnQuit) {
    const std::uint16_t port = freePort();
    setPort(port);
    auto window = makeWindow();
    FIND(action, QAction, *window, "actionMockServer");
    action->trigger();
    ASSERT_TRUE(action->isChecked());
    EXPECT_FALSE(portIsFree(port));

    QElapsedTimer timer;
    timer.start();
    EXPECT_TRUE(window->close());
    EXPECT_LT(timer.elapsed(), 1000);
    EXPECT_TRUE(portIsFree(port));
}
