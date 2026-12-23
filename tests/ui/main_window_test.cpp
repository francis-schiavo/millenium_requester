#include "mr/ui/code_editor.h"
#include "mr/ui/main_window.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTemporaryDir>
#include <QTest>
#include <QToolTip>
#include <atomic>
#include <gtest/gtest.h>
#include <mutex>
#include <qt_wait.h>
#include <test_server.h>

namespace {

using mr::ui::CodeEditor;
using mr::ui::MainWindow;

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

    ASSERT_TRUE(waitForContains([&] { return status->text(); }, "200 OK"));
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
    ASSERT_TRUE(waitForContains([&] { return status->text(); }, "200 OK"));

    url->setText("http://127.0.0.1:1/");
    clickSend(send);
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "127.0.0.1"));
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
    ASSERT_TRUE(waitForContains([&] { return message->text(); }, "Cancelled", 1000));
}

TEST(MainWindow, ShowsBinaryBodyAsHex) {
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

    ASSERT_TRUE(waitFor([&] { return editor->toPlainText().startsWith("00000000  ff fe 00 01 "); },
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

    ASSERT_TRUE(waitForContains([&] { return status->text(); }, "200 OK"));
    std::scoped_lock lock(mutex);
    EXPECT_EQ(body, R"({"a":1})");
    EXPECT_EQ(contentType, "application/json");
}

TEST(MainWindow, SendActionTextFollowsBusyState) {
    TestServer server;
    server.server().Get("/slow", [&server](const httplib::Request&, httplib::Response& res) {
        server.sleepInterruptibly(std::chrono::seconds(2));
        res.set_content("late", "text/plain");
    });
    MainWindow window;
    window.show();
    FIND(url, QLineEdit, window, "urlEdit");
    FIND(send, QPushButton, window, "sendButton");
    QAction* sendAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->shortcut() == QKeySequence("Ctrl+Return")) {
            sendAction = action;
        }
    }
    ASSERT_NE(sendAction, nullptr);
    EXPECT_EQ(sendAction->text(), "&Send");
    url->setText(QString::fromStdString(server.url("/slow")));
    clickSend(send);
    ASSERT_TRUE(waitFor([&] { return sendAction->text() == "&Cancel"; },
                        [&] { return sendAction->text(); }));
    clickSend(send);
    ASSERT_TRUE(waitFor([&] { return sendAction->text() == "&Send"; },
                        [&] { return sendAction->text(); }, 1000));
}

TEST(MainWindow, ThirdPartyNoticesNextToBinaryThenInShareDoc) {
    QTemporaryDir root;
    ASSERT_TRUE(root.isValid());
    const QDir dir(root.path());
    ASSERT_TRUE(dir.mkpath("bin"));
    ASSERT_TRUE(dir.mkpath("share/doc/millenium-requester"));
    const QString appDir = dir.filePath("bin");
    EXPECT_EQ(mr::ui::thirdPartyNoticesPath(appDir), QString()); // none installed
    const auto touch = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly);
    };
    const QString shareDoc = dir.filePath("share/doc/millenium-requester/THIRD_PARTY_NOTICES.txt");
    ASSERT_TRUE(touch(shareDoc));
    EXPECT_EQ(QDir::cleanPath(mr::ui::thirdPartyNoticesPath(appDir)), shareDoc); // Linux layout
    const QString nextToBinary = dir.filePath("bin/THIRD_PARTY_NOTICES.txt");
    ASSERT_TRUE(touch(nextToBinary));
    EXPECT_EQ(QDir::cleanPath(mr::ui::thirdPartyNoticesPath(appDir)),
              nextToBinary); // Windows first
}

TEST(MainWindow, AboutShowsVersionLicenceAndNoticesFallback) {
    MainWindow window;
    window.show();
    FIND(about, QAction, window, "aboutAction");
    about->trigger();
    FIND(box, QMessageBox, window, "aboutBox");
    EXPECT_TRUE(box->text().contains(MR_EXPECTED_VERSION));
    EXPECT_TRUE(box->informativeText().contains("MIT licence"));
    EXPECT_TRUE(box->informativeText().contains(QString("Qt %1").arg(qVersion())));
    FIND(button, QPushButton, *box, "thirdPartyButton");
    EXPECT_EQ(button->text(), "Third-party licences…");
    button->click();
    EXPECT_TRUE(box->isVisible()); // the About box stays open
    FIND(text, QPlainTextEdit, window, "noticesText");
    EXPECT_EQ(text->toPlainText(), "Third-party notices are not included in this build.");
}

TEST(MainWindow, LongStatusMessageDoesNotWidenWindow) {
    MainWindow window;
    window.show();
    FIND(message, QLabel, window, "statusMessage");
    message->setText("Short message");
    QApplication::processEvents();
    const int minimumBefore = window.minimumSizeHint().width();
    const int widthBefore = window.width();

    const QString longText = QString("x").repeated(5000);
    message->setText(longText);
    QTest::qWait(100);
    EXPECT_EQ(window.minimumSizeHint().width(), minimumBefore);
    EXPECT_EQ(window.width(), widthBefore);
    EXPECT_EQ(message->text(), longText); // the label keeps the full text

    // The elided label shows the full text as its tooltip.
    const QPoint pos = message->rect().center();
    const QPoint global = message->mapToGlobal(pos);
    QToolTip::showText(global, "stale");
    QHelpEvent event(QEvent::ToolTip, pos, global);
    QCoreApplication::sendEvent(message, &event);
    EXPECT_TRUE(QToolTip::isVisible());
    EXPECT_EQ(QToolTip::text(), longText);
    QToolTip::hideText();
}
