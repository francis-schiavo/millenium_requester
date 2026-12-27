#include "collection_wiring.h"
#include "field_table.h"
#include "mr/storage/app_data.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/cookie_jars.h"
#include "mr/ui/cookies_dialog.h"
#include "mr/ui/main_window.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/request_tabs.h"

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QFile>
#include <QGuiApplication>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <memory>
#include <mutex>
#include <qt_wait.h>
#include <string>
#include <test_server.h>
#include <vector>

namespace {

namespace core = mr::core;
using mr::ui::AppPaths;
using mr::ui::CollectionSession;
using mr::ui::CollectionWiring;
using mr::ui::CookieJars;
using mr::ui::CookiesDialog;
using mr::ui::MainWindow;
using mr::ui::RequestEditor;
using mr::ui::RequestTabs;

constexpr std::int64_t kFarFuture = 4102444800; // 2100-01-01

std::filesystem::path pathOf(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

core::Cookie cookie(std::string name, std::string value, std::int64_t expires = kFarFuture) {
    core::Cookie c;
    c.domain = "127.0.0.1";
    c.name = std::move(name);
    c.value = std::move(value);
    c.expires = expires;
    return c;
}

class Cookies : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        paths = {.configDir = pathOf(tmp.path() + "/config"),
                 .dataDir = pathOf(tmp.path() + "/data")};
        server.server().Get("/login", [](const httplib::Request&, httplib::Response& res) {
            res.set_header("Set-Cookie", "sid=abc; Path=/; Max-Age=3600");
            res.set_header("Set-Cookie", "tmp=1; Path=/");
            res.set_content("ok", "text/plain");
        });
        server.server().Get("/echo", [this](const httplib::Request& req, httplib::Response& res) {
            {
                const std::scoped_lock lock(mutex);
                seen.clear();
                const auto range = req.headers.equal_range("Cookie");
                for (auto it = range.first; it != range.second; ++it) {
                    seen += (seen.empty() ? "" : "|") + it->second;
                }
            }
            res.set_content("ok", "text/plain");
        });
    }

    /// The Cookie header(s) the server saw, as a sorted "; "-joined set: libcurl's order of
    /// cookies with equal paths differs between platforms.
    std::string seenCookie() {
        std::string text;
        {
            const std::scoped_lock lock(mutex);
            text = seen;
        }
        std::vector<std::string> parts;
        for (std::size_t start = 0; start <= text.size() && !text.empty();) {
            const std::size_t end = text.find("; ", start);
            parts.push_back(text.substr(start, end == std::string::npos ? end : end - start));
            start = end == std::string::npos ? text.size() + 1 : end + 2;
        }
        std::ranges::sort(parts);
        std::string joined;
        for (const std::string& part : parts) {
            joined += (joined.empty() ? "" : "; ") + part;
        }
        return joined;
    }

    void makeWindow() {
        settings = std::make_unique<QSettings>(tmp.path() + "/settings.ini", QSettings::IniFormat);
        window = std::make_unique<MainWindow>(paths, settings.get());
        window->show();
        tabs = window->findChild<RequestTabs*>("requestTabs");
        ASSERT_NE(tabs, nullptr);
        jars = window->findChild<CookieJars*>();
        ASSERT_NE(jars, nullptr);
    }

    /// A collection "pets" with environments Dev and Prod and one request "One" opened in a tab.
    CollectionSession* openPets(RequestEditor** editorOut) {
        CollectionSession* session = window->createCollection(tmp.path() + "/pets", "pets");
        if (session == nullptr || !session->addEnvironment("Dev") ||
            !session->addEnvironment("Prod")) {
            return nullptr;
        }
        const auto path = session->addRequest({}, "One");
        if (!path) {
            return nullptr;
        }
        const core::RequestItem* item = core::findRequest(session->collection(), *path);
        *editorOut = tabs->openItem(CollectionWiring::key(tmp.path() + "/pets"), *path, *item);
        return session;
    }

    void chooseInCombo(const QString& text) {
        auto* combo = window->findChild<QComboBox*>("environmentCombo");
        ASSERT_NE(combo, nullptr);
        const int index = combo->findText(text);
        ASSERT_GE(index, 0) << text.toStdString();
        combo->setCurrentIndex(index);
    }

    void sendTo(RequestEditor* editor, const std::string& path) {
        editor->findChild<QLineEdit*>("urlEdit")->setText(QString::fromStdString(server.url(path)));
        auto* send = editor->findChild<QPushButton*>("sendButton");
        QTest::mouseClick(send, Qt::LeftButton);
        EXPECT_TRUE(waitFor([&] { return send->text() == "Send"; }, [&] { return send->text(); }));
    }

    QString petsKey() const { return CollectionWiring::key(tmp.path() + "/pets"); }

    QTemporaryDir tmp;
    AppPaths paths;
    std::mutex mutex;
    std::string seen = "unset";
    TestServer server;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<MainWindow> window;
    RequestTabs* tabs = nullptr;
    CookieJars* jars = nullptr;
};

} // namespace

TEST_F(Cookies, CookiesArePerEnvironment) {
    makeWindow();
    RequestEditor* editor = nullptr;
    ASSERT_NE(openPets(&editor), nullptr);

    chooseInCombo("Dev");
    sendTo(editor, "/login");
    const auto& dev = jars->jarFor(petsKey(), "dev");
    ASSERT_EQ(dev.size(), 2U);
    EXPECT_TRUE(jars->jarFor(petsKey(), "prod").empty());
    EXPECT_TRUE(jars->jarFor(petsKey(), "").empty());
    EXPECT_TRUE(jars->jarFor("", "").empty());

    sendTo(editor, "/echo");
    EXPECT_EQ(seenCookie(), "sid=abc; tmp=1");
    chooseInCombo("Prod");
    sendTo(editor, "/echo");
    EXPECT_EQ(seenCookie(), "");
    chooseInCombo("Dev");
    sendTo(editor, "/echo");
    EXPECT_EQ(seenCookie(), "sid=abc; tmp=1");
}

TEST_F(Cookies, ScratchTabsShareTheNoCollectionJar) {
    makeWindow();
    RequestEditor* scratch = tabs->currentEditor();
    ASSERT_NE(scratch, nullptr);
    sendTo(scratch, "/login");
    EXPECT_EQ(jars->jarFor("", "").size(), 2U);
    sendTo(scratch, "/echo");
    EXPECT_EQ(seenCookie(), "sid=abc; tmp=1");
}

TEST_F(Cookies, CopyAsCurlIncludesTheJarsCookies) {
    makeWindow();
    RequestEditor* editor = nullptr;
    ASSERT_NE(openPets(&editor), nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    editor->copyAsCurl();
    const QString curl = QGuiApplication::clipboard()->text();
    // The order is libcurl's; both cookies are in one Cookie header.
    EXPECT_TRUE(curl.contains("--header 'Cookie: ")) << curl.toStdString();
    EXPECT_TRUE(curl.contains("sid=abc")) << curl.toStdString();
    EXPECT_TRUE(curl.contains("tmp=1")) << curl.toStdString();
    chooseInCombo("Prod");
    editor->copyAsCurl();
    EXPECT_FALSE(QGuiApplication::clipboard()->text().contains("Cookie:"));
}

TEST_F(Cookies, ClearAllEmptiesTheJarFile) {
    makeWindow();
    RequestEditor* editor = nullptr;
    ASSERT_NE(openPets(&editor), nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    jars->flush();
    const auto file = jars->fileFor(petsKey(), "dev");
    std::string error;
    ASSERT_EQ(mr::storage::loadCookieJar(file, error).size(), 1U) << error; // sid; tmp is session

    CookiesDialog dialog(jars, petsKey(), "dev", "pets / dev");
    auto* table = dialog.findChild<QTableWidget*>("cookieTable");
    ASSERT_NE(table, nullptr);
    ASSERT_EQ(table->rowCount(), 2);
    EXPECT_EQ(table->horizontalHeaderItem(4)->text(), "Expires");
    bool sawSession = false;
    for (int row = 0; row < table->rowCount(); ++row) {
        sawSession = sawSession || table->item(row, 4)->text() == "Session";
    }
    EXPECT_TRUE(sawSession);
    dialog.clearAll();
    EXPECT_EQ(table->rowCount(), 0);
    EXPECT_TRUE(jars->jarFor(petsKey(), "dev").empty());
    EXPECT_TRUE(mr::storage::loadCookieJar(file, error).empty());
    EXPECT_EQ(error, "");
    sendTo(editor, "/echo");
    EXPECT_EQ(seenCookie(), "");
}

TEST_F(Cookies, DeleteRemovesTheSelectedCookie) {
    makeWindow();
    jars->merge("", "", {}, {cookie("a", "1"), cookie("b", "2"), cookie("c", "3")});
    CookiesDialog dialog(jars, "", "", "no collection");
    auto* table = dialog.findChild<QTableWidget*>("cookieTable");
    ASSERT_NE(table, nullptr);
    ASSERT_EQ(table->rowCount(), 3);
    table->selectRow(1);
    dialog.deleteSelected();
    ASSERT_EQ(table->rowCount(), 2);
    EXPECT_EQ(table->item(0, 2)->text(), "a");
    EXPECT_EQ(table->item(1, 2)->text(), "c");
    EXPECT_EQ(jars->jarFor("", "").size(), 2U);
}

TEST_F(Cookies, CookiesSurviveRestart) {
    makeWindow();
    RequestEditor* editor = nullptr;
    ASSERT_NE(openPets(&editor), nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    const auto file = jars->fileFor(petsKey(), "dev");
    // Saved one second after the change, without any flush.
    ASSERT_TRUE(
        waitFor([&] { return std::filesystem::exists(file); }, [] { return QString(); }, 4000));
    window.reset();
    makeWindow();
    CollectionSession* reopened = window->openCollection(tmp.path() + "/pets");
    ASSERT_NE(reopened, nullptr);
    const auto& back = jars->jarFor(petsKey(), "dev");
    ASSERT_EQ(back.size(), 1U); // the session cookie is gone
    EXPECT_EQ(back[0].name, "sid");
    EXPECT_EQ(back[0].value, "abc");
}

TEST_F(Cookies, UnreadableJarFileIsKeptAndReportedOnce) {
    makeWindow();
    const auto file = jars->fileFor("", "");
    std::filesystem::create_directories(file.parent_path());
    {
        QFile out(QString::fromStdU16String(file.u16string()));
        ASSERT_TRUE(out.open(QIODevice::WriteOnly));
        out.write("{ broken");
    }
    int problems = 0;
    QObject::connect(jars, &CookieJars::problem, [&](const QString&) { ++problems; });
    EXPECT_TRUE(jars->jarFor("", "").empty());
    jars->merge("", "", {}, {cookie("a", "1")});
    jars->merge("", "", {}, {cookie("b", "2")});
    jars->flush();
    EXPECT_EQ(problems, 1);
    EXPECT_EQ(jars->jarFor("", "").size(), 2U); // works in memory
    QFile in(QString::fromStdU16String(file.u16string()));
    ASSERT_TRUE(in.open(QIODevice::ReadOnly));
    EXPECT_EQ(in.readAll(), QByteArray("{ broken"));
}

TEST_F(Cookies, MergeKeepsOtherCookiesAndRemovesExpiredOnes) {
    makeWindow();
    jars->merge("", "", {}, {cookie("a", "1"), cookie("b", "2")});
    // A response that replaces `a`, sets `c` and no longer lists `b` (the server expired it).
    jars->merge("", "", {cookie("a", "1"), cookie("b", "2")}, {cookie("a", "9"), cookie("c", "3")});
    const auto& jar = jars->jarFor("", "");
    ASSERT_EQ(jar.size(), 2U);
    EXPECT_EQ(jar[0].value, "9");
    EXPECT_EQ(jar[1].name, "c");
    // A cookie another request added meanwhile survives a response that never saw it.
    jars->merge("", "", {}, {cookie("d", "4")});
    jars->merge("", "", {cookie("a", "9")}, {cookie("a", "10")});
    EXPECT_EQ(jars->jarFor("", "").size(), 3U);
}

TEST_F(Cookies, ConcurrentSendsKeepRotatedCookie) {
    makeWindow();
    jars->merge("", "", {}, {cookie("sid", "old"), cookie("keep", "1")});
    // Request A rotated sid; request B (sent before that) comes back later with the old value.
    jars->merge("", "", {cookie("sid", "old"), cookie("keep", "1")},
                {cookie("sid", "new"), cookie("keep", "1")});
    jars->merge("", "", {cookie("sid", "old"), cookie("keep", "1")},
                {cookie("sid", "old"), cookie("keep", "1")});
    const auto& jar = jars->jarFor("", "");
    ASSERT_EQ(jar.size(), 2U);
    EXPECT_EQ(jar[0].value, "new");
    // A deletion by one request is not undone by another that still carries the cookie.
    jars->merge("", "", {cookie("sid", "new"), cookie("keep", "1")}, {cookie("keep", "1")});
    jars->merge("", "", {cookie("sid", "new"), cookie("keep", "1")},
                {cookie("sid", "new"), cookie("keep", "1")});
    ASSERT_EQ(jars->jarFor("", "").size(), 1U);
    EXPECT_EQ(jars->jarFor("", "")[0].name, "keep");
}

TEST_F(Cookies, OwnCookieHeaderAndJarAreBothSentAndCopied) {
    makeWindow();
    RequestEditor* editor = nullptr;
    ASSERT_NE(openPets(&editor), nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    // Add the request's own Cookie header through the headers table.
    auto* headers = editor->findChild<mr::ui::FieldTable*>("headersTable");
    ASSERT_NE(headers, nullptr);
    headers->setRows({{.enabled = true, .cells = {"Cookie", "mine=1"}, .isFile = false}});
    sendTo(editor, "/echo");
    const std::string sent = seenCookie();
    EXPECT_NE(sent.find("mine=1"), std::string::npos) << sent;
    EXPECT_NE(sent.find("sid=abc"), std::string::npos) << sent;
    editor->copyAsCurl();
    const QString curl = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(curl.contains("Cookie: mine=1")) << curl.toStdString();
    EXPECT_TRUE(curl.contains("sid=abc")) << curl.toStdString();
}

TEST_F(Cookies, ClearOnAnUnreadableJarSaysWhyNothingWasSaved) {
    makeWindow();
    const auto file = jars->fileFor("", "");
    std::filesystem::create_directories(file.parent_path());
    {
        QFile out(QString::fromStdU16String(file.u16string()));
        ASSERT_TRUE(out.open(QIODevice::WriteOnly));
        out.write("{ broken");
    }
    EXPECT_TRUE(jars->jarFor("", "").empty());
    QStringList problems;
    QObject::connect(jars, &CookieJars::problem, [&](const QString& m) { problems << m; });
    jars->clear("", "");
    ASSERT_EQ(problems.size(), 1);
    EXPECT_TRUE(problems[0].contains("left alone")) << problems[0].toStdString();
}

TEST_F(Cookies, CookieDeletedDuringASendStaysDeleted) {
    makeWindow();
    jars->merge("", "", {}, {cookie("a", "1"), cookie("b", "2")});
    const auto sent = jars->jarFor("", "");
    jars->removeAt("", "", 0); // the user deletes `a` in the dialog while the send is in flight
    jars->merge("", "", sent, sent); // the response echoes the jar it was sent
    ASSERT_EQ(jars->jarFor("", "").size(), 1U);
    EXPECT_EQ(jars->jarFor("", "")[0].name, "b");
}

TEST_F(Cookies, RenamingAnEnvironmentMovesItsJar) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openPets(&editor);
    ASSERT_NE(session, nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    ASSERT_EQ(jars->jarFor(petsKey(), "dev").size(), 2U);
    jars->flush();
    const auto oldFile = jars->fileFor(petsKey(), "dev");
    ASSERT_TRUE(std::filesystem::exists(oldFile));

    ASSERT_TRUE(session->renameEnvironment("dev", "Staging"));
    EXPECT_FALSE(std::filesystem::exists(oldFile));
    EXPECT_TRUE(std::filesystem::exists(jars->fileFor(petsKey(), "staging")));
    EXPECT_EQ(jars->jarFor(petsKey(), "staging").size(), 2U);
    EXPECT_TRUE(jars->jarFor(petsKey(), "dev").empty());
    sendTo(editor, "/echo");
    EXPECT_EQ(seenCookie(), "sid=abc; tmp=1");
}

TEST_F(Cookies, RenameLeavesAnExistingJarOfTheNewNameAlone) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openPets(&editor);
    ASSERT_NE(session, nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    jars->flush();
    const auto target = jars->fileFor(petsKey(), "staging");
    {
        std::ofstream out(target, std::ios::binary);
        ASSERT_TRUE(out.good());
        out << "stray";
    }
    ASSERT_TRUE(session->renameEnvironment("dev", "Staging"));
    EXPECT_TRUE(std::filesystem::exists(jars->fileFor(petsKey(), "dev")));
    std::ifstream in(target, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(text, "stray");
}

TEST_F(Cookies, RenameChecksTheNewJarAfterFlushingPendingChanges) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openPets(&editor);
    ASSERT_NE(session, nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    jars->flush();
    const auto oldFile = jars->fileFor(petsKey(), "dev");
    ASSERT_TRUE(std::filesystem::exists(oldFile));
    // A jar of the new name that exists only in memory (its save is pending).
    jars->merge(petsKey(), "staging", {}, {cookie("mine", "1")});
    const auto target = jars->fileFor(petsKey(), "staging");
    ASSERT_FALSE(std::filesystem::exists(target));

    jars->rename(petsKey(), "dev", "staging");

    EXPECT_TRUE(std::filesystem::exists(oldFile));
    ASSERT_EQ(jars->jarFor(petsKey(), "staging").size(), 1U);
    EXPECT_EQ(jars->jarFor(petsKey(), "staging").front().name, "mine");
    jars->flush();
    EXPECT_TRUE(std::filesystem::exists(target));
    EXPECT_EQ(jars->jarFor(petsKey(), "dev").size(), 2U);
}

TEST_F(Cookies, RenameReportsAnOldJarFileThatCannotBeRemoved) {
    makeWindow();
    RequestEditor* editor = nullptr;
    CollectionSession* session = openPets(&editor);
    ASSERT_NE(session, nullptr);
    chooseInCombo("Dev");
    sendTo(editor, "/login");
    ASSERT_EQ(jars->jarFor(petsKey(), "dev").size(), 2U); // read into memory
    jars->flush();
    const auto oldFile = jars->fileFor(petsKey(), "dev");
    ASSERT_TRUE(std::filesystem::exists(oldFile));
    // Something that is not empty now stands under the old name: removing it fails.
    std::filesystem::remove(oldFile);
    std::filesystem::create_directory(oldFile);
    {
        std::ofstream out(oldFile / "keep.txt", std::ios::binary);
        ASSERT_TRUE(out.good());
        out << "keep";
    }
    QStringList problems;
    QObject::connect(jars, &CookieJars::problem, [&](const QString& m) { problems << m; });

    ASSERT_TRUE(session->renameEnvironment("dev", "Staging"));

    const QString expected = "The old cookie file " +
                             QString::fromStdU16String(oldFile.u16string()) +
                             " could not be removed; delete it by hand";
    EXPECT_EQ(problems, QStringList{expected});
    EXPECT_TRUE(std::filesystem::exists(oldFile / "keep.txt"));
    EXPECT_TRUE(std::filesystem::exists(jars->fileFor(petsKey(), "staging")));
    EXPECT_EQ(jars->jarFor(petsKey(), "staging").size(), 2U);
}
