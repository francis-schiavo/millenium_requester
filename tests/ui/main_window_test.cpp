#include "mr/ui/code_editor.h"
#include "mr/ui/main_window.h"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTest>
#include <atomic>
#include <gtest/gtest.h>
#include <mutex>
#include <test_server.h>

namespace {

using mr::ui::CodeEditor;
using mr::ui::MainWindow;

template <typename T> T* child(MainWindow& window, const char* name) {
    T* widget = window.findChild<T*>(name);
    EXPECT_NE(widget, nullptr) << name;
    return widget;
}

QString statusMessage(MainWindow& w) { return child<QLabel>(w, "statusMessage")->text(); }

} // namespace

TEST(MainWindow, SendsGetAndShowsPrettyJson) {
    TestServer server;
    server.server().Get("/pets", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(R"({"id":1})", "application/json");
    });
    MainWindow window;
    window.show();
    child<QLineEdit>(window, "urlEdit")->setText(QString::fromStdString(server.url("/pets")));
    QTest::mouseClick(child<QPushButton>(window, "sendButton"), Qt::LeftButton);

    auto* status = child<QLabel>(window, "statusLabel");
    QTRY_VERIFY_WITH_TIMEOUT(status->text().contains("200 OK"), 5000);
    EXPECT_EQ(child<CodeEditor>(window, "responseEditor")->toPlainText(),
              QString("{\n  \"id\": 1\n}"));
}

TEST(MainWindow, ShowsErrorWhenServerUnreachable) {
    MainWindow window;
    window.show();
    child<QLineEdit>(window, "urlEdit")->setText("http://127.0.0.1:1/");
    auto* send = child<QPushButton>(window, "sendButton");
    QTest::mouseClick(send, Qt::LeftButton);

    QTRY_VERIFY_WITH_TIMEOUT(statusMessage(window).contains("127.0.0.1"), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(send->text(), QString("Send"), 5000);
}

TEST(MainWindow, RefusesToSendWithUnresolvedVariable) {
    TestServer server;
    std::atomic<int> received{0};
    server.server().Get("/pets", [&received](const httplib::Request&, httplib::Response& res) {
        ++received;
        res.set_content("x", "text/plain");
    });
    MainWindow window;
    window.show();
    child<QLineEdit>(window, "urlEdit")->setText("{{baseUrl}}/pets");
    QTest::mouseClick(child<QPushButton>(window, "sendButton"), Qt::LeftButton);

    QTRY_COMPARE_WITH_TIMEOUT(statusMessage(window), QString("Unresolved variable: baseUrl"), 5000);
    QTest::qWait(200);
    EXPECT_EQ(received.load(), 0);
}

TEST(MainWindow, SendButtonTogglesToCancel) {
    TestServer server;
    server.server().Get("/slow", [&server](const httplib::Request&, httplib::Response& res) {
        server.sleepInterruptibly(std::chrono::seconds(2));
        res.set_content("late", "text/plain");
    });
    MainWindow window;
    window.show();
    child<QLineEdit>(window, "urlEdit")->setText(QString::fromStdString(server.url("/slow")));
    auto* send = child<QPushButton>(window, "sendButton");
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(send->text(), QString("Cancel"), 5000);

    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(send->text(), QString("Send"), 1000);
    EXPECT_TRUE(statusMessage(window).contains("Cancelled"));
}

TEST(MainWindow, ShowsBinaryBodySummary) {
    TestServer server;
    server.server().Get("/bin", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(std::string("\xff\xfe\x00\x01", 4), "application/octet-stream");
    });
    MainWindow window;
    window.show();
    child<QLineEdit>(window, "urlEdit")->setText(QString::fromStdString(server.url("/bin")));
    QTest::mouseClick(child<QPushButton>(window, "sendButton"), Qt::LeftButton);

    auto* editor = child<CodeEditor>(window, "responseEditor");
    QTRY_COMPARE_WITH_TIMEOUT(editor->toPlainText(), QString("Binary body, 4 bytes"), 5000);
}

TEST(MainWindow, PostsJsonBody) {
    TestServer server;
    std::mutex mutex;
    std::string body;
    std::string contentType;
    server.server().Post("/echo", [&](const httplib::Request& req, httplib::Response& res) {
        {
            std::scoped_lock lock(mutex);
            body = req.body;
            contentType = req.get_header_value("Content-Type");
        }
        res.set_content(req.body, "application/json");
    });
    MainWindow window;
    window.show();
    child<QComboBox>(window, "methodCombo")->setCurrentText("POST");
    child<QLineEdit>(window, "urlEdit")->setText(QString::fromStdString(server.url("/echo")));
    child<QRadioButton>(window, "bodyKindJson")->setChecked(true);
    child<CodeEditor>(window, "bodyEditor")->setPlainText(R"({"a":1})");
    QTest::mouseClick(child<QPushButton>(window, "sendButton"), Qt::LeftButton);

    auto* status = child<QLabel>(window, "statusLabel");
    QTRY_VERIFY_WITH_TIMEOUT(status->text().contains("200 OK"), 5000);
    std::scoped_lock lock(mutex);
    EXPECT_EQ(body, R"({"a":1})");
    EXPECT_EQ(contentType, "application/json");
}
