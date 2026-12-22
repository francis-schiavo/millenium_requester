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

/// The child of `window` named `name`, or null.
template <typename T> T* childOrNull(MainWindow& window, const char* name) {
    return window.findChild<T*>(name);
}

/// Declares `auto* var` for the child of `window` named `name`; a missing widget fails only the
/// calling test (ASSERT semantics, so it must be used directly in a void test body).
// NOLINTBEGIN(bugprone-macro-parentheses): `var` is a declarator name
#define FIND(var, Type, window, name)                                                              \
    auto* var = childOrNull<Type>((window), (name));                                               \
    ASSERT_NE(var, nullptr) << "missing widget " << (name)
// NOLINTEND(bugprone-macro-parentheses)

/// Spins the event loop until `pred` holds, at most `timeoutMs`. On timeout the failure carries
/// `describe()` (the observed state). Unlike QTRY_*, a timeout fails the GoogleTest test.
template <typename Pred, typename Describe>
::testing::AssertionResult waitFor(Pred pred, Describe describe, int timeoutMs = 5000) {
    if (QTest::qWaitFor(pred, timeoutMs)) {
        return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure()
           << "timed out after " << timeoutMs << " ms; observed: " << describe().toStdString();
}

/// Waits until `label` text contains `needle`.
::testing::AssertionResult waitForContains(const QLabel* label, const QString& needle,
                                           int timeoutMs = 5000) {
    return waitFor([&] { return label->text().contains(needle); }, [&] { return label->text(); },
                   timeoutMs);
}

void clickSend(QPushButton* button) { QTest::mouseClick(button, Qt::LeftButton); }

} // namespace

TEST(MainWindow, SendsGetAndShowsPrettyJson) {
    TestServer server;
    server.server().Get("/pets", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(R"({"id":1})", "application/json");
    });
    MainWindow window;
    window.show();
    FIND(url, QLineEdit, window, "urlEdit");
    FIND(send, QPushButton, window, "sendButton");
    FIND(status, QLabel, window, "statusLabel");
    FIND(editor, CodeEditor, window, "responseEditor");
    url->setText(QString::fromStdString(server.url("/pets")));
    clickSend(send);

    ASSERT_TRUE(waitForContains(status, "200 OK"));
    EXPECT_EQ(editor->toPlainText(), QString("{\n  \"id\": 1\n}"));
}

TEST(MainWindow, ShowsErrorWhenServerUnreachable) {
    TestServer server;
    server.server().Get("/pets", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(R"({"id":1})", "application/json");
    });
    MainWindow window;
    window.show();
    FIND(url, QLineEdit, window, "urlEdit");
    FIND(send, QPushButton, window, "sendButton");
    FIND(status, QLabel, window, "statusLabel");
    FIND(message, QLabel, window, "statusMessage");
    FIND(editor, CodeEditor, window, "responseEditor");

    // A prior successful response must not linger after a failure.
    url->setText(QString::fromStdString(server.url("/pets")));
    clickSend(send);
    ASSERT_TRUE(waitForContains(status, "200 OK"));

    url->setText("http://127.0.0.1:1/");
    clickSend(send);
    ASSERT_TRUE(waitForContains(message, "127.0.0.1"));
    ASSERT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
    EXPECT_TRUE(editor->toPlainText().contains("127.0.0.1")) << editor->toPlainText().toStdString();
    EXPECT_FALSE(status->text().contains("200 OK")) << status->text().toStdString();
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
    FIND(url, QLineEdit, window, "urlEdit");
    FIND(send, QPushButton, window, "sendButton");
    FIND(message, QLabel, window, "statusMessage");
    url->setText(QString::fromStdString(server.url("/pets") + "?k={{missing}}"));
    clickSend(send);

    ASSERT_TRUE(waitFor([&] { return message->text() == "Unresolved variable: missing"; },
                        [&] { return message->text(); }));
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
    FIND(url, QLineEdit, window, "urlEdit");
    FIND(send, QPushButton, window, "sendButton");
    FIND(message, QLabel, window, "statusMessage");
    url->setText(QString::fromStdString(server.url("/slow")));
    clickSend(send);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Cancel"; }, [&] { return send->text(); }));

    clickSend(send);
    ASSERT_TRUE(
        waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }, 1000));
    ASSERT_TRUE(waitForContains(message, "Cancelled", 1000));
}

TEST(MainWindow, ShowsBinaryBodySummary) {
    TestServer server;
    server.server().Get("/bin", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(std::string("\xff\xfe\x00\x01", 4), "application/octet-stream");
    });
    MainWindow window;
    window.show();
    FIND(url, QLineEdit, window, "urlEdit");
    FIND(send, QPushButton, window, "sendButton");
    FIND(editor, CodeEditor, window, "responseEditor");
    url->setText(QString::fromStdString(server.url("/bin")));
    clickSend(send);

    ASSERT_TRUE(waitFor([&] { return editor->toPlainText() == "Binary body, 4 bytes"; },
                        [&] { return editor->toPlainText(); }));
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
    FIND(method, QComboBox, window, "methodCombo");
    FIND(url, QLineEdit, window, "urlEdit");
    FIND(json, QRadioButton, window, "bodyKindJson");
    FIND(bodyEditor, CodeEditor, window, "bodyEditor");
    FIND(send, QPushButton, window, "sendButton");
    FIND(status, QLabel, window, "statusLabel");
    method->setCurrentText("POST");
    url->setText(QString::fromStdString(server.url("/echo")));
    json->setChecked(true);
    bodyEditor->setPlainText(R"({"a":1})");
    clickSend(send);

    ASSERT_TRUE(waitForContains(status, "200 OK"));
    std::scoped_lock lock(mutex);
    EXPECT_EQ(body, R"({"a":1})");
    EXPECT_EQ(contentType, "application/json");
}
