#include "collection_wiring.h"
#include "mr/core/collection.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/app_state.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/history_store.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolTip>
#include <atomic>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <string>
#include <test_server.h>
#include <ui_helpers.h>

namespace {

using mr::ui::CodeEditor;
using mr::ui::MainWindow;

void clickSend(QPushButton* button) { QTest::mouseClick(button, Qt::LeftButton); }

} // namespace

TEST(MainWindow, StatusBarHasNoOfflineLabel) {
    MainWindow window;
    EXPECT_EQ(window.findChild<QLabel*>("offlineLabel"), nullptr);
    EXPECT_NE(window.findChild<QLabel*>("fileLabel"), nullptr);
    EXPECT_NE(window.findChild<QLabel*>("statusEnvironment"), nullptr);
}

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
    std::atomic<int> received{0};
    TestServer server;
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
    std::mutex mutex;
    std::string body;
    std::string contentType;
    TestServer server;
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
    QAction* action = sendAction(window);
    ASSERT_NE(action, nullptr);
    EXPECT_EQ(action->text(), "&Send");
    url->setText(QString::fromStdString(server.url("/slow")));
    clickSend(send);
    ASSERT_TRUE(
        waitFor([&] { return action->text() == "&Cancel"; }, [&] { return action->text(); }));
    clickSend(send);
    ASSERT_TRUE(
        waitFor([&] { return action->text() == "&Send"; }, [&] { return action->text(); }, 1000));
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

namespace {

namespace core = mr::core;

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// A window over app files and settings in a temp folder, with the collection "Pets" open and
/// its request "One" in a tab.
class EndOfSession {
  public:
    explicit EndOfSession(const std::string& url) {
        EXPECT_TRUE(tmp.isValid());
        paths = {.configDir = std::filesystem::path((tmp.path() + "/config").toStdU16String()),
                 .dataDir = std::filesystem::path((tmp.path() + "/data").toStdU16String())};
        iniPath = tmp.path() + "/settings.ini";
        dir = tmp.path() + "/pets";
        settings = std::make_unique<QSettings>(iniPath, QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        session = window->createCollection(dir, "Pets");
        EXPECT_NE(session, nullptr);
        if (session == nullptr) {
            return;
        }
        const auto path = session->addRequest({}, "One");
        EXPECT_TRUE(path.has_value());
        one = path.value_or(core::ItemPath{});
        core::RequestItem item = *core::findRequest(session->collection(), one);
        item.request.url = url;
        session->updateRequest(one, item);
        EXPECT_TRUE(session->flush());
        auto* tabs = window->findChild<mr::ui::RequestTabs*>("requestTabs");
        editor = tabs->openItem(mr::ui::CollectionWiring::key(dir), one,
                                *core::findRequest(session->collection(), one));
        EXPECT_NE(editor, nullptr);
    }

    /// Changes the URL of "One" in the session (an edit not saved yet).
    void editUrl(const std::string& url) const {
        core::RequestItem item = *core::findRequest(session->collection(), one);
        item.request.url = url;
        session->updateRequest(one, item);
    }

    [[nodiscard]] QPushButton* sendButton() const {
        return editor->findChild<QPushButton*>("sendButton");
    }

    QTemporaryDir tmp;
    mr::ui::AppPaths paths;
    QString iniPath;
    QString dir;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    mr::ui::CollectionSession* session = nullptr;
    mr::ui::RequestEditor* editor = nullptr;
    core::ItemPath one;
};

} // namespace

/// At the end of the desktop session (logout, shutdown) everything is written at once, without the
/// event loop running again: pending edits, the cookie jars, the history and the open tabs.
TEST(MainWindow, CommitDataSavesPendingEdits) {
    TestServer server;
    server.server().Get("/c", [](const httplib::Request&, httplib::Response& res) {
        res.set_header("Set-Cookie", "jar=1; Max-Age=3600; Path=/");
        res.set_content("ok", "text/plain");
    });
    EndOfSession end(server.url("/c"));
    ASSERT_NE(end.editor, nullptr);
    QPushButton* send = end.sendButton();
    clickSend(send);
    auto* status = end.editor->findChild<QLabel*>("statusLabel");
    ASSERT_NE(status, nullptr);
    ASSERT_TRUE(waitForContains([&] { return status->text(); }, "200"));
    ASSERT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
    end.editUrl(server.url("/edited"));
    ASSERT_TRUE(end.session->hasPendingSave());

    EXPECT_TRUE(end.window->commitDataForTest(mr::ui::SessionSave::Ending, true));

    EXPECT_TRUE(readFile(end.dir + "/one.request.yaml").contains("/edited"));
    EXPECT_FALSE(end.session->hasPendingSave());
    const QStringList jars = QDir(end.tmp.path() + "/data/cookies").entryList(QDir::Files);
    EXPECT_FALSE(jars.isEmpty());
    const auto* history = end.window->findChild<mr::ui::HistoryStore*>();
    ASSERT_NE(history, nullptr);
    EXPECT_TRUE(readFile(QString::fromStdU16String(history->file().u16string())).contains("/c"));
    QSettings again(end.iniPath, QSettings::IniFormat);
    const mr::ui::SavedState state = mr::ui::AppState(again).load();
    EXPECT_EQ(state.collections.size(), 1);
    ASSERT_EQ(state.tabs.size(), 1);
    EXPECT_EQ(state.tabs.front().itemPath, "one");
}

/// A send still running does not hold up the end of the desktop session, and the edits made
/// meanwhile are written.
TEST(MainWindow, CommitDataDuringASendStillSaves) {
    TestServer server;
    server.server().Get("/slow", [&server](const httplib::Request&, httplib::Response& res) {
        server.sleepInterruptibly(std::chrono::seconds(10));
        res.set_content("late", "text/plain");
    });
    EndOfSession end(server.url("/slow"));
    ASSERT_NE(end.editor, nullptr);
    QPushButton* send = end.sendButton();
    clickSend(send);
    ASSERT_TRUE(waitFor([&] { return send->text() == "Cancel"; }, [&] { return send->text(); }));
    end.editUrl(server.url("/edited"));
    QElapsedTimer timer;
    timer.start();
    EXPECT_TRUE(end.window->commitDataForTest(mr::ui::SessionSave::Ending, true));
    EXPECT_LT(timer.elapsed(), 3000);
    EXPECT_TRUE(readFile(end.dir + "/one.request.yaml").contains("/edited"));
}

/// A save that fails at close is shown while the window can still say so: Cancel keeps the
/// window open, Quit Anyway closes it.
TEST(MainWindow, FailedSaveAtCloseAsks) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    EndOfSession end("http://127.0.0.1:1/one");
    ASSERT_NE(end.session, nullptr);
    // collection.yaml becomes a link to a copy outside the collection: it loads, but the app never
    // writes through it.
    const QString yaml = end.dir + "/collection.yaml";
    const QString outside = end.tmp.path() + "/outside.yaml";
    ASSERT_TRUE(QFile::rename(yaml, outside));
    ASSERT_TRUE(QFile::link(outside, yaml));
    // A new request changes the collection's order, which lives in collection.yaml.
    ASSERT_TRUE(end.session->addRequest({}, "Two").has_value());
    ASSERT_TRUE(end.session->hasPendingSave());
    const QString expected =
        "Could not save Pets: Refusing to write through a symbolic link: collection.yaml";

    // Answers the box with the button labelled `button` once it shows; records its text.
    QString shown;
    const auto answer = [&](const QString& button) {
        auto* timer = new QTimer(end.window.get());
        timer->setInterval(20);
        QObject::connect(timer, &QTimer::timeout, [&shown, button, timer, &end] {
            auto* box = end.window->findChild<QMessageBox*>("saveFailedDialog");
            if (box == nullptr || !box->isVisible()) {
                return;
            }
            timer->stop();
            timer->deleteLater();
            shown = box->text();
            for (QAbstractButton* b : box->buttons()) {
                if (b->text() == button) {
                    b->click();
                    return;
                }
            }
            box->reject();
        });
        timer->start();
    };

    answer("Cancel");
    EXPECT_FALSE(end.window->close());
    EXPECT_EQ(shown.toStdString(), expected.toStdString());
    EXPECT_TRUE(end.window->isVisible());

    shown.clear();
    answer("Quit Anyway");
    EXPECT_TRUE(end.window->close());
    EXPECT_EQ(shown.toStdString(), expected.toStdString());
    EXPECT_FALSE(end.window->isVisible());
#endif
}

namespace {

/// Keeps `QEvent::Quit` from reaching the application object, where it would stop every event
/// loop the tests start later. Installed before the window's own filter, it runs after it
/// (filters run newest first), so the window still sees the quit.
class SwallowQuit : public QObject {
  public:
    SwallowQuit() { qApp->installEventFilter(this); }
    ~SwallowQuit() override { qApp->removeEventFilter(this); }
    SwallowQuit(const SwallowQuit&) = delete;
    SwallowQuit& operator=(const SwallowQuit&) = delete;
    SwallowQuit(SwallowQuit&&) = delete;
    SwallowQuit& operator=(SwallowQuit&&) = delete;

    bool eventFilter(QObject* watched, QEvent* event) override {
        return watched == qApp && event->type() == QEvent::Quit;
    }

    /// What ends the desktop session after `commitData` agreed: the application's quit, through
    /// its event filters, then the window closes (as `QGuiApplication` closes every window).
    static bool quit(MainWindow& window) {
        QEvent event(QEvent::Quit);
        QCoreApplication::sendEvent(qApp, &event);
        return window.close();
    }
};

} // namespace

/// After Quit Anyway at the end of the desktop session (or failures logged without asking), the
/// window closed by the quit that ends it (Qt quits the app after commitData) does not show
/// "Could not save" a second time.
TEST(MainWindow, NoSecondSaveFailedBoxAfterQuitAnywayAtLogout) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    for (const bool mayAsk : {true, false}) {
        SCOPED_TRACE(mayAsk ? "asked" : "logged");
        EndOfSession end("http://127.0.0.1:1/one");
        ASSERT_NE(end.session, nullptr);
        const QString yaml = end.dir + "/collection.yaml";
        const QString outside = end.tmp.path() + "/outside.yaml";
        ASSERT_TRUE(QFile::rename(yaml, outside));
        ASSERT_TRUE(QFile::link(outside, yaml));
        ASSERT_TRUE(end.session->addRequest({}, "Two").has_value());

        // Counts every box shown and answers it with Quit Anyway, so a failure cannot hang.
        int shown = 0;
        auto* timer = new QTimer(end.window.get());
        timer->setInterval(20);
        QObject::connect(timer, &QTimer::timeout, [&shown, &end] {
            auto* box = end.window->findChild<QMessageBox*>("saveFailedDialog");
            if (box == nullptr || !box->isVisible()) {
                return;
            }
            ++shown;
            for (QAbstractButton* b : box->buttons()) {
                if (b->text() == "Quit Anyway") {
                    b->click();
                    return;
                }
            }
        });
        timer->start();

        const SwallowQuit swallow; // before `commitData` installs the window's filter
        EXPECT_TRUE(end.window->commitDataForTest(mr::ui::SessionSave::Ending, mayAsk));
        EXPECT_EQ(shown, mayAsk ? 1 : 0);
        EXPECT_TRUE(SwallowQuit::quit(*end.window));
        EXPECT_EQ(shown, mayAsk ? 1 : 0);
        EXPECT_FALSE(end.window->isVisible());
        timer->stop();
    }
#endif
}

namespace {

/// A collection of `EndOfSession` whose save fails (collection.yaml is a link, which the app never
/// writes through), with every "Could not save" box answered by the button labelled `answer`; the
/// boxes shown are recorded.
class FailingSave {
  public:
    FailingSave() {
        if (end.session == nullptr) {
            return;
        }
        const QString yaml = end.dir + "/collection.yaml";
        const QString outside = end.tmp.path() + "/outside.yaml";
        EXPECT_TRUE(QFile::rename(yaml, outside));
        EXPECT_TRUE(QFile::link(outside, yaml));
        EXPECT_TRUE(end.session->addRequest({}, "Two").has_value());
        auto* timer = new QTimer(end.window.get());
        timer->setInterval(20);
        QObject::connect(timer, &QTimer::timeout, [this] {
            auto* box = end.window->findChild<QMessageBox*>("saveFailedDialog");
            if (box == nullptr || !box->isVisible() || box->property("answered").toBool()) {
                return;
            }
            box->setProperty("answered", true);
            texts << box->text();
            informative << box->informativeText();
            defaults << (box->defaultButton() != nullptr ? box->defaultButton()->text() : "");
            escapes << (box->escapeButton() != nullptr ? box->escapeButton()->text() : "");
            QStringList labels;
            QAbstractButton* chosen = nullptr;
            for (QAbstractButton* b : box->buttons()) {
                labels << b->text();
                if (b->text() == answer) {
                    chosen = b;
                }
            }
            labels.sort();
            buttons << labels.join(',');
            if (chosen != nullptr) {
                chosen->click();
            } else {
                box->reject();
            }
        });
        timer->start();
    }

    EndOfSession end{"http://127.0.0.1:1/one"};
    /// The button each box is answered with.
    QString answer = "Cancel";
    /// The text and the button labels (sorted, joined with commas) of each box shown.
    QStringList texts;
    QStringList buttons;
    /// The informative text, default button and Escape button of each box shown.
    QStringList informative;
    QStringList defaults;
    QStringList escapes;
    const QString expected =
        "Could not save Pets: Refusing to write through a symbolic link: collection.yaml";
};

} // namespace

/// Where a session checkpoint (the desktop saves its session, nothing quits) cannot be told from a
/// logout (X11), a failing save offers Continue Without Saving (with a line on logging out) and
/// Cancel, the default and Escape button, never Quit Anyway; going on keeps the app running, and
/// the next quit asks again with Quit Anyway.
TEST(MainWindow, CheckpointWithFailingSaveOffersContinue) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    FailingSave failing;
    ASSERT_NE(failing.end.session, nullptr);
    failing.answer = "Continue Without Saving";
    EXPECT_TRUE(failing.end.window->commitDataForTest(mr::ui::SessionSave::MaybeCheckpoint, true));
    ASSERT_EQ(failing.texts.size(), 1);
    EXPECT_EQ(failing.texts.front().toStdString(), failing.expected.toStdString());
    EXPECT_EQ(failing.buttons.front().toStdString(), "Cancel,Continue Without Saving");
    EXPECT_EQ(failing.informative.front().toStdString(),
              "If you are logging out, the app quits without these edits.");
    EXPECT_EQ(failing.defaults.front().toStdString(), "Cancel");
    EXPECT_EQ(failing.escapes.front().toStdString(), "Cancel");
    EXPECT_TRUE(failing.end.window->isVisible());

    failing.answer = "Cancel";
    EXPECT_FALSE(failing.end.window->close());
    ASSERT_EQ(failing.texts.size(), 2) << "the quit after a checkpoint did not ask";
    EXPECT_EQ(failing.texts.back().toStdString(), failing.expected.toStdString());
    EXPECT_EQ(failing.buttons.back().toStdString(), "Cancel,Quit Anyway");
    EXPECT_TRUE(failing.informative.back().isEmpty());
    EXPECT_EQ(failing.defaults.back().toStdString(), "Cancel");
    EXPECT_EQ(failing.escapes.back().toStdString(), "Cancel");
    EXPECT_TRUE(failing.end.window->isVisible());
#endif
}

/// A logout agrees to quit despite a failed save (logged without asking, or Quit Anyway); when
/// another program then cancels the logout, the next ordinary quit with the save still failing
/// shows the box.
TEST(MainWindow, CancelledLogoutStillWarnsAtNextQuit) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    for (const bool mayAsk : {false, true}) {
        SCOPED_TRACE(mayAsk ? "asked" : "logged");
        FailingSave failing;
        ASSERT_NE(failing.end.session, nullptr);
        failing.answer = "Quit Anyway";
        EXPECT_TRUE(failing.end.window->commitDataForTest(mr::ui::SessionSave::Ending, mayAsk));
        const qsizetype asked = mayAsk ? 1 : 0;
        ASSERT_EQ(failing.texts.size(), asked);
        // The logout was cancelled: no quit follows. The user quits later.
        failing.answer = "Cancel";
        EXPECT_FALSE(failing.end.window->close());
        ASSERT_EQ(failing.texts.size(), asked + 1) << "the next quit did not warn";
        EXPECT_EQ(failing.texts.back().toStdString(), failing.expected.toStdString());
        EXPECT_TRUE(failing.end.window->isVisible());
    }
#endif
}
