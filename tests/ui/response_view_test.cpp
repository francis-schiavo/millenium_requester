#include "mr/ui/appearance.h"
#include "mr/ui/code_editor.h"
#include "mr/ui/request_editor.h"
#include "mr/ui/response_view.h"
#include "response_format.h"
#include "send_prepare.h"

#include <QBuffer>
#include <QClipboard>
#include <QComboBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <qt_wait.h>
#include <string>
#include <test_server.h>

namespace {

namespace core = mr::core;
using mr::ui::CodeEditor;
using mr::ui::RequestEditor;
using mr::ui::ResponseView;

core::Response makeResponse(int status, const std::string& body, const std::string& type = "") {
    core::Response response;
    response.status = status;
    response.reason = status == 200 ? "OK" : (status == 301 ? "Moved Permanently" : "Not Found");
    response.httpVersion = "HTTP/2";
    if (!type.empty()) {
        response.headers.push_back({"Content-Type", type, true});
    }
    response.body = body;
    using std::chrono::microseconds;
    response.timings = {microseconds(1500), microseconds(2500), microseconds(3500),
                        microseconds(12000), microseconds(25000)};
    return response;
}

std::string pngBytes() {
    QImage image(1, 1, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

std::string bigJson(std::size_t minBytes) {
    std::string json = "[";
    for (std::size_t i = 0; json.size() < minBytes; ++i) {
        json += (i == 0 ? "" : ",") + std::string("{\"id\":") + std::to_string(i) +
                ",\"name\":\"item\"}";
    }
    return json + "]";
}

/// Answers every "Highlight anyway?" question of `view` with yes and counts them.
struct AlwaysHighlight {
    int asked = 0;
    QString last;
    explicit AlwaysHighlight(ResponseView& view) {
        view.setHighlightConfirmation([this](const QString& question) {
            ++asked;
            last = question;
            return true;
        });
    }
};

} // namespace

TEST(ResponseView, StatusIsColouredByClass) {
    ResponseView view;
    FIND(status, QLabel, view, "statusLabel");
    view.showResponse(makeResponse(200, "x"));
    EXPECT_TRUE(status->text().contains("#008000")) << status->text().toStdString();
    EXPECT_TRUE(status->text().contains("200 OK"));
    view.showResponse(makeResponse(301, "x"));
    EXPECT_TRUE(status->text().contains("#000080")) << status->text().toStdString();
    view.showResponse(makeResponse(404, "x"));
    EXPECT_TRUE(status->text().contains("#c00000")) << status->text().toStdString();
    view.showResponse(makeResponse(500, "x"));
    EXPECT_TRUE(status->text().contains("#c00000"));
}

TEST(ResponseView, TimingTooltipListsPhases) {
    ResponseView view;
    FIND(time, QLabel, view, "timeLabel");
    view.showResponse(makeResponse(200, "x"));
    EXPECT_EQ(time->text(), "25 ms");
    const QString tip = time->toolTip();
    EXPECT_TRUE(tip.contains("DNS: 1.5 ms")) << tip.toStdString();
    EXPECT_TRUE(tip.contains("Connect: 2.5 ms"));
    EXPECT_TRUE(tip.contains("TLS: 3.5 ms"));
    EXPECT_TRUE(tip.contains("First byte: 12.0 ms"));
    EXPECT_TRUE(tip.contains("Total: 25.0 ms"));
}

TEST(ResponseView, SizeIsHumanReadable) {
    ResponseView view;
    FIND(size, QLabel, view, "sizeLabel");
    view.showResponse(makeResponse(200, std::string(512, 'a')));
    EXPECT_EQ(size->text(), "512 B");
    view.showResponse(makeResponse(200, std::string(1229, 'a')));
    EXPECT_EQ(size->text(), "1.2 KB");
    view.showResponse(makeResponse(200, std::string(3500000, 'a')));
    EXPECT_EQ(size->text(), "3.3 MB");
}

TEST(ResponseView, HttpVersionShown) {
    ResponseView view;
    FIND(version, QLabel, view, "versionLabel");
    view.showResponse(makeResponse(200, "x"));
    EXPECT_EQ(version->text(), "HTTP/2");
}

TEST(ResponseView, JsonDefaultsToPretty) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    view.showResponse(makeResponse(200, R"({"a":[1,2]})", "application/json; charset=utf-8"));
    EXPECT_EQ(mode->currentText(), "Pretty");
    EXPECT_EQ(editor->toPlainText(), QString("{\n  \"a\": [\n    1,\n    2\n  ]\n}"));
    EXPECT_TRUE(editor->isHighlighting());
}

TEST(ResponseView, RawToggleShowsBytesAsSent) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    view.showResponse(makeResponse(200, R"({"a":1})", "application/json"));
    mode->setCurrentText("Raw");
    EXPECT_EQ(editor->toPlainText(), QString(R"({"a":1})"));
    mode->setCurrentText("Pretty");
    EXPECT_EQ(editor->toPlainText(), QString("{\n  \"a\": 1\n}"));
}

TEST(ResponseView, BinaryDefaultsToHex) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    view.showResponse(
        makeResponse(200, std::string("\xff\xfe\x00\x41", 4), "application/octet-stream"));
    EXPECT_EQ(mode->currentText(), "Hex");
    EXPECT_TRUE(editor->toPlainText().startsWith("00000000  ff fe 00 41 "))
        << editor->toPlainText().toStdString();
    EXPECT_TRUE(editor->toPlainText().contains("...A"));
}

TEST(ResponseView, MultiByteCharacterAtTheLimitIsNotBinary) {
    // "é" (2 bytes) straddling the 64 KiB cut must not make a text body binary.
    std::string body(mr::ui::detail::kHexBytes - 1, 'a');
    body += "\xc3\xa9";
    body += std::string(100, 'b');
    EXPECT_FALSE(mr::ui::detail::looksBinary(body));
    EXPECT_TRUE(mr::ui::detail::looksBinary(std::string("ab\xff", 3)));
}

TEST(ResponseView, ImageDefaultsToPreview) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(image, QLabel, view, "imageLabel");
    view.showResponse(makeResponse(200, pngBytes(), "image/png"));
    ASSERT_TRUE(waitFor([&] { return !image->pixmap().isNull(); }, [&] { return image->text(); }));
    EXPECT_EQ(mode->currentText(), "Image");
    EXPECT_EQ(image->pixmap().width(), 1);
}

TEST(ResponseView, BrokenImageShowsMessage) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(note, QLabel, view, "noteLabel");
    FIND(editor, CodeEditor, view, "responseEditor");
    view.showResponse(makeResponse(200, "this is not a png", "image/png"));
    ASSERT_TRUE(waitForContains([&] { return note->text(); }, "Cannot display image"));
    EXPECT_EQ(mode->currentText(), "Hex");
    EXPECT_TRUE(editor->toPlainText().contains("this is not a png") ||
                editor->toPlainText().contains("this is not a"));
    EXPECT_EQ(mode->findText("Image"), -1);
}

TEST(ResponseView, LargeBodyIsPlainUntilForced) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(force, QPushButton, view, "forceHighlightButton");
    const AlwaysHighlight yes(view);
    view.show();
    const std::string json = bigJson(3 * 1024 * 1024);
    view.showResponse(makeResponse(200, json, "application/json"));
    EXPECT_EQ(mode->currentText(), "Raw");
    EXPECT_FALSE(editor->isHighlighting());
    EXPECT_TRUE(force->isVisible());
    // The single 3 MB line is broken for display only; without the breaks it is the body.
    EXPECT_EQ(QString(editor->toPlainText()).remove('\n').toUtf8().size(),
              static_cast<qsizetype>(json.size()));

    QTest::mouseClick(force, Qt::LeftButton);
    ASSERT_TRUE(waitFor(
        [&] {
            return mode->currentText() == "Pretty" && editor->isHighlighting() &&
                   editor->toPlainText().startsWith("[\n  {");
        },
        [&] { return editor->toPlainText().left(40); }, 20000));
    EXPECT_FALSE(force->isVisible());
}

TEST(ResponseView, WrapLongLinesBreaksOnlyLongRuns) {
    const QString shortText = "ab\ncd\n";
    EXPECT_EQ(mr::ui::detail::wrapLongLines(shortText), shortText);
    const QString longRun(mr::ui::detail::kMaxLineChars * 2 + 5, 'x');
    QList<int> continuation;
    const QString wrapped = mr::ui::detail::wrapLongLines(longRun + "\nend", &continuation);
    EXPECT_EQ(wrapped.size(), longRun.size() + 4 + 2);
    EXPECT_EQ(continuation, (QList<int>{1, 2}));
    for (const QString& line : wrapped.split('\n')) {
        EXPECT_LE(line.size(), mr::ui::detail::kMaxLineChars);
    }
}

TEST(ResponseView, WrapLongLinesNeverSplitsSurrogatePairs) {
    // Put an emoji (two UTF-16 units) across the 16 K boundary.
    QString text(mr::ui::detail::kMaxLineChars - 1, 'x');
    text += QString::fromUtf8("\xF0\x9F\x98\x80");
    text += QString(10, 'y');
    const QString wrapped = mr::ui::detail::wrapLongLines(text);
    EXPECT_EQ(QString(wrapped).remove('\n'), text);
    for (const QString& part : wrapped.split('\n')) {
        EXPECT_FALSE(!part.isEmpty() && part.back().isHighSurrogate());
        EXPECT_FALSE(!part.isEmpty() && part.front().isLowSurrogate());
    }
}

TEST(ResponseView, HugeSingleLineBodyIsWrappedForDisplayAndCopiesOriginal) {
    ResponseView view;
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(note, QLabel, view, "noteLabel");
    view.show();
    const std::string body(std::size_t{5} * 1024 * 1024, 'a');
    view.showResponse(makeResponse(200, body, "text/plain"));
    EXPECT_TRUE(note->text().contains("Long lines are wrapped for display"));
    EXPECT_TRUE(editor->toPlainText().contains('\n'));
    // A selection across the first wrap point copies the original characters.
    QTextCursor cursor(editor->document());
    cursor.setPosition(mr::ui::detail::kMaxLineChars - 10);
    cursor.setPosition(mr::ui::detail::kMaxLineChars + 11, QTextCursor::KeepAnchor);
    editor->setTextCursor(cursor);
    editor->copy();
    EXPECT_EQ(QGuiApplication::clipboard()->text(), QString(20, 'a'));
}

TEST(ResponseView, LongLineIsWrappedEvenWhenTheLimitIsRaised) {
    QTemporaryDir dir;
    QSettings settings(dir.filePath("s.ini"), QSettings::IniFormat);
    settings.setValue(mr::ui::kHighlightLimitKey, 6);
    mr::ui::applyHighlightLimit(*qApp, settings);
    ResponseView view;
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(note, QLabel, view, "noteLabel");
    view.show();
    std::string json = "[\"" + std::string(std::size_t{5} * 1024 * 1024, 'a') + "\"]";
    view.showResponse(makeResponse(200, json, "text/plain"));
    const bool wrapped = note->text().contains("wrapped");
    QSettings defaults(dir.filePath("d.ini"), QSettings::IniFormat);
    mr::ui::applyHighlightLimit(*qApp, defaults); // back to the default for later tests
    // A 5 MB single line stalls the UI whether or not highlighting is allowed: it is wrapped, and
    // the note says so.
    EXPECT_TRUE(wrapped);
    EXPECT_TRUE(editor->toPlainText().contains('\n'));
}

TEST(ResponseView, ErrorClearsTheView) {
    ResponseView view;
    FIND(status, QLabel, view, "statusLabel");
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(table, QTableWidget, view, "responseHeadersTable");
    view.showResponse(makeResponse(200, "x", "text/plain"));
    EXPECT_EQ(table->rowCount(), 1);
    view.showError("boom");
    EXPECT_TRUE(status->text().isEmpty());
    EXPECT_EQ(editor->toPlainText(), "boom");
    EXPECT_EQ(table->rowCount(), 0);
}

TEST(ResponseView, TruncatedResponseSaysSo) {
    ResponseView view;
    QStringList messages;
    QObject::connect(&view, &ResponseView::statusMessage, [&](const QString& m) { messages << m; });
    core::Response response = makeResponse(200, "abc", "text/plain");
    response.truncated = true;
    view.showResponse(response);
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0], "Response truncated at 200 MB");
    FIND(note, QLabel, view, "noteLabel");
    EXPECT_TRUE(note->text().contains("Response truncated at 200 MB"));
}

TEST(ResponseView, LargeBinaryResponseStaysResponsive) {
    TestServer server;
    server.server().Get("/big", [](const httplib::Request&, httplib::Response& res) {
        std::string body(50 * 1024 * 1024, '\0');
        res.set_content(std::move(body), "application/octet-stream");
    });
    RequestEditor editor;
    editor.show();
    FIND(url, QLineEdit, editor, "urlEdit");
    FIND(send, QPushButton, editor, "sendButton");
    FIND(note, QLabel, editor, "noteLabel");
    FIND(size, QLabel, editor, "sizeLabel");
    url->setText(QString::fromStdString(server.url("/big")));

    // A 20 ms ticker: the longest gap between two ticks is how long the UI thread was blocked.
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    long long maxGapMs = 0;
    QTimer ticker;
    ticker.setInterval(20);
    QObject::connect(&ticker, &QTimer::timeout, [&] {
        const auto now = std::chrono::steady_clock::now();
        maxGapMs = std::max<long long>(
            maxGapMs, std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count());
        last = now;
    });
    ticker.start();
    QTest::mouseClick(send, Qt::LeftButton);
    ASSERT_TRUE(waitForContains([&] { return note->text(); }, "Showing the first 64 KiB of 50.0 MB",
                                10000));
    ticker.stop();
    EXPECT_EQ(size->text(), "50.0 MB");
    EXPECT_LT(maxGapMs, 500);
}

TEST(ResponseView, CopyAsCurlPutsResolvedCommandOnClipboard) {
    RequestEditor editor;
    editor.setSendContextProvider([] {
        mr::ui::SendContext context;
        context.auth.kind = core::AuthKind::Bearer;
        context.auth.token = "tok";
        context.options.followRedirects = true;
        return context;
    });
    FIND(url, QLineEdit, editor, "urlEdit");
    url->setText("http://example.test/pets");
    QString status;
    QObject::connect(&editor, &RequestEditor::statusMessage, [&](const QString& m) { status = m; });
    editor.copyAsCurl();
    const QString text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.startsWith("curl 'http://example.test/pets'")) << text.toStdString();
    EXPECT_TRUE(text.contains("Authorization: Bearer tok")) << text.toStdString();
    EXPECT_TRUE(text.contains("--location")) << text.toStdString();
    EXPECT_EQ(status, "Copied as curl");
}

TEST(ResponseView, CopyAsCurlOfHeadWithBodyLeavesBodyOut) {
    RequestEditor editor;
    core::RequestItem item;
    item.slug = "r";
    item.name = "r";
    item.request.method = "HEAD";
    item.request.url = "http://example.test/x";
    item.request.body.kind = core::BodyKind::Json;
    item.request.body.text = "{}";
    editor.setItem(item);
    QString status;
    QObject::connect(&editor, &RequestEditor::statusMessage, [&](const QString& m) { status = m; });
    editor.copyAsCurl();
    const QString text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.contains("--head")) << text.toStdString();
    EXPECT_FALSE(text.contains("--data-raw")) << text.toStdString();
    EXPECT_EQ(status, QString("Copied as curl \xE2\x80\x94 HEAD sends no body; body left out"));
}

TEST(ResponseView, CopyAsCurlHasDefaultTimeout) {
    RequestEditor editor;
    FIND(url, QLineEdit, editor, "urlEdit");
    url->setText("http://example.test/pets");
    editor.copyAsCurl();
    QString text = QGuiApplication::clipboard()->text();
    const QString defaultTimeout =
        QString("--max-time %1").arg(mr::ui::detail::kDefaultTimeoutMs / 1000.0);
    EXPECT_TRUE(text.contains(defaultTimeout)) << text.toStdString();

    editor.setSendContextProvider([] {
        mr::ui::SendContext context;
        context.options.timeoutMs = 1500;
        return context;
    });
    editor.copyAsCurl();
    text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.contains("--max-time 1.5")) << text.toStdString();
}

TEST(ResponseView, CopyAsCurlKeepsUnresolvedVariables) {
    RequestEditor editor;
    FIND(url, QLineEdit, editor, "urlEdit");
    url->setText("http://{{host}}/{{path}}");
    QString status;
    QObject::connect(&editor, &RequestEditor::statusMessage, [&](const QString& m) { status = m; });
    editor.copyAsCurl();
    EXPECT_TRUE(QGuiApplication::clipboard()->text().contains("{{host}}"));
    EXPECT_EQ(status, "Copied as curl (unresolved: host, path)");
}

TEST(ResponseView, CurlFollowsRedirectsByDefault) {
    RequestEditor editor;
    FIND(url, QLineEdit, editor, "urlEdit");
    url->setText("http://example.test/pets");
    editor.copyAsCurl();
    QString text = QGuiApplication::clipboard()->text();
    EXPECT_TRUE(text.contains("--location")) << text.toStdString();
    EXPECT_FALSE(text.contains("--insecure")) << text.toStdString();

    editor.setSendContextProvider([] {
        mr::ui::SendContext context;
        context.options.followRedirects = false;
        return context;
    });
    editor.copyAsCurl();
    text = QGuiApplication::clipboard()->text();
    EXPECT_FALSE(text.contains("--location")) << text.toStdString();
}

TEST(ResponseView, TimeLabelShowsOneDecimalUnderTenMilliseconds) {
    ResponseView view;
    FIND(time, QLabel, view, "timeLabel");
    core::Response response = makeResponse(200, "x");
    response.timings.total = std::chrono::microseconds(400);
    view.showResponse(response);
    EXPECT_EQ(time->text(), "0.4 ms");
    response.timings.total = std::chrono::microseconds(9400);
    view.showResponse(response);
    EXPECT_EQ(time->text(), "9.4 ms");
    response.timings.total = std::chrono::microseconds(10000);
    view.showResponse(response);
    EXPECT_EQ(time->text(), "10 ms");
    response.timings.total = std::chrono::microseconds(25400);
    view.showResponse(response);
    EXPECT_EQ(time->text(), "25 ms");
}

TEST(ResponseView, HighlightAnywayShowsProgressBeforeHighlighting) {
    ResponseView view;
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(force, QPushButton, view, "forceHighlightButton");
    FIND(note, QLabel, view, "noteLabel");
    const AlwaysHighlight yes(view);
    view.show();
    view.showResponse(makeResponse(200, bigJson(3 * 1024 * 1024), "application/json"));
    EXPECT_EQ(force->toolTip(), "May take a few seconds for large bodies");
    QTest::mouseClick(force, Qt::LeftButton);
    // Nothing has been processed yet: the label says what is about to happen and the editor is
    // still plain.
    EXPECT_EQ(note->text(), "Highlighting…");
    EXPECT_FALSE(editor->isHighlighting());
    ASSERT_TRUE(
        waitFor([&] { return editor->isHighlighting(); }, [&] { return note->text(); }, 20000));
    EXPECT_NE(note->text(), "Highlighting…");
    EXPECT_FALSE(force->isVisible());
}

namespace {

/// What `runUntil` saw.
struct StallReport {
    /// True when `done` held before the time ran out.
    bool done = false;
    /// The longest gap between two 10 ms probe ticks: the longest UI-thread stall.
    qint64 longestGap = 0;
    /// From the call until `done` held (or the time ran out).
    qint64 total = 0;
};

/// Runs an event loop, as the app does, until `done` holds (at most `timeoutMs`). A 10 ms probe
/// checks `done` and times the gaps between its ticks. Unlike `QTest::qWaitFor`, which sleeps
/// 10 ms between passes, nothing here slows queued work down.
StallReport runUntil(const std::function<bool()>& done, qint64 timeoutMs = 120000) {
    StallReport report;
    QElapsedTimer total;
    total.start();
    QElapsedTimer step;
    step.start();
    QEventLoop loop;
    QTimer probe;
    probe.setInterval(10);
    QObject::connect(&probe, &QTimer::timeout, &loop, [&] {
        report.longestGap = std::max(report.longestGap, step.restart());
        if (done()) {
            report.done = true;
            loop.quit();
        } else if (total.elapsed() > timeoutMs) {
            loop.quit();
        }
    });
    probe.start();
    loop.exec();
    probe.stop();
    report.longestGap = std::max(report.longestGap, step.elapsed());
    report.total = total.elapsed();
    return report;
}

/// How far highlighting got in `editor`: "block <first unformatted> of <count>".
std::string highlightProgress(const CodeEditor& editor) {
    int first = -1;
    int count = 0;
    for (QTextBlock block = editor.document()->begin(); block.isValid(); block = block.next()) {
        if (first < 0 && block.layout()->formats().isEmpty() && block.length() > 1) {
            first = count;
        }
        ++count;
    }
    return "highlighting reached block " + std::to_string(first < 0 ? count : first) + " of " +
           std::to_string(count) + (editor.isHighlightDone() ? " (done)" : " (running)");
}

/// Checks a run that highlights in slices: it finished, and no UI stall took more than a third of
/// the whole time (one pass on the UI thread makes the stall about the whole time; stalls under
/// 50 ms always pass) or 2 s.
void expectNoStall(const StallReport& report, const CodeEditor& editor) {
    ::testing::Test::RecordProperty("longest_gap_ms", static_cast<int>(report.longestGap));
    ::testing::Test::RecordProperty("total_ms", static_cast<int>(report.total));
    ASSERT_TRUE(report.done) << "not highlighted after " << report.total << " ms; "
                             << highlightProgress(editor);
    // A stall under 50 ms always passes: the probe ticks every ~10 ms (~16 ms on Windows), so on a
    // short run the ratio alone would rest on one or two ticks. One pass on the UI thread still
    // fails: its stall is the whole run, over 100 ms for the smallest body here.
    EXPECT_TRUE(report.longestGap < 50 || report.longestGap * 3 < report.total)
        << "longest stall " << report.longestGap << " ms of " << report.total << " ms";
    EXPECT_LT(report.longestGap, 2000) << "of " << report.total << " ms";
}

/// True when the first block of `editor` starts with `prefix` (cheaper than `toPlainText`).
bool startsWith(const CodeEditor& editor, const QString& prefix) {
    return editor.document()->firstBlock().text().startsWith(prefix);
}

/// True when `editor` highlights and has finished: its first block carries formats (a
/// highlighting pass has run) and no slice is left.
bool highlighted(const CodeEditor& editor) {
    return editor.isHighlighting() && editor.isHighlightDone() &&
           !editor.document()->begin().layout()->formats().isEmpty();
}

/// Longest text block of `editor`'s document, in characters.
int longestBlock(const CodeEditor& editor) {
    int longest = 0;
    for (QTextBlock block = editor.document()->begin(); block.isValid(); block = block.next()) {
        longest = std::max(longest, block.length());
    }
    return longest;
}

} // namespace

TEST(ResponseView, TwoMbSingleLineJsonDoesNotStall) {
    // A stall here took many seconds; shared CI runners (macOS above all) can take over 500 ms for
    // one honest step, so each step gets the 2 s cap the other stall tests use.
    constexpr qint64 kStepMs = 2000;
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    view.show();
    const std::string json = bigJson(std::size_t{2} * 1024 * 1024 - 64); // within the 2 MB limit
    QElapsedTimer clock;
    clock.start();
    view.showResponse(makeResponse(200, json, "application/json"));
    EXPECT_LT(clock.elapsed(), kStepMs) << "showResponse";
    ASSERT_EQ(mode->currentText(), "Pretty");
    // The pretty form lands from a worker; time each UI-thread step until it is shown.
    qint64 longestStep = 0;
    QElapsedTimer step;
    step.start();
    QTimer ticker;
    ticker.setInterval(1);
    QObject::connect(&ticker, &QTimer::timeout,
                     [&] { longestStep = std::max(longestStep, step.restart()); });
    ticker.start();
    ASSERT_TRUE(waitFor([&] { return editor->toPlainText().startsWith("[\n  {"); },
                        [&] { return editor->toPlainText().left(40); }, 20000));
    ticker.stop();
    EXPECT_LT(std::max(longestStep, step.elapsed()), kStepMs) << "pretty landing";

    clock.restart();
    mode->setCurrentIndex(mode->findText("Raw"));
    EXPECT_LT(clock.elapsed(), kStepMs) << "Raw";
    EXPECT_LE(longestBlock(*editor), static_cast<int>(mr::ui::detail::kMaxLineChars) + 1);
    // Without the display-only breaks the text is the body.
    EXPECT_EQ(QString(editor->toPlainText()).remove('\n').toUtf8().size(),
              static_cast<qsizetype>(json.size()));
}

TEST(ResponseView, LargeStringInPrettyIsWrapped) {
    qApp->setProperty("mr.highlightLimitBytes", static_cast<qulonglong>(8) * 1024 * 1024);
    const std::shared_ptr<void> resetLimit(nullptr, [](void*) {
        qApp->setProperty("mr.highlightLimitBytes", QVariant()); // back to the default
    });
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(note, QLabel, view, "noteLabel");
    view.show();
    const std::string json = "{\"s\":\"" + std::string(std::size_t{3} * 1024 * 1024, 'x') +
                             "\",\"pad\":\"" + std::string(std::size_t{1} * 1024 * 1024, 'y') +
                             "\"}";
    QElapsedTimer clock;
    clock.start();
    view.showResponse(makeResponse(200, json, "application/json"));
    EXPECT_LT(clock.elapsed(), 2000) << "showResponse"; // see kStepMs above
    ASSERT_EQ(mode->currentText(), "Pretty");
    ASSERT_TRUE(waitFor([&] { return editor->toPlainText().startsWith("{\n  \"s\": \"xxx"); },
                        [&] { return editor->toPlainText().left(40); }, 30000));
    EXPECT_LE(longestBlock(*editor), static_cast<int>(mr::ui::detail::kWrapLongLinesBytes));
    EXPECT_LE(longestBlock(*editor), static_cast<int>(mr::ui::detail::kMaxLineChars) + 1);
    EXPECT_TRUE(note->text().contains("Long lines are wrapped for display"))
        << note->text().toStdString();
}

TEST(ResponseView, CutInsideACharacterMovesBack) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(note, QLabel, view, "noteLabel");
    view.show();
    // "€" is three bytes; the 8 MiB cut lands after its first byte.
    std::string body(mr::ui::detail::kMaxDisplayBytes - 1, 'a');
    body += "\xE2\x82\xAC";
    body += std::string(100, 'b');
    view.showResponse(makeResponse(200, body, "text/plain"));
    mode->setCurrentIndex(mode->findText("Raw"));
    const QString text = editor->toPlainText();
    ASSERT_FALSE(text.isEmpty());
    EXPECT_FALSE(text.contains(QChar(0xFFFD)));
    EXPECT_EQ(text.back(), QChar('a'));
    EXPECT_FALSE(note->text().contains("Invalid UTF-8")) << note->text().toStdString();
    EXPECT_TRUE(note->text().contains("Showing the first 8 MiB")) << note->text().toStdString();
}

TEST(ResponseView, InvalidUtf8IsNoted) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(note, QLabel, view, "noteLabel");
    view.show();
    view.showResponse(makeResponse(200,
                                   "ab\xFF"
                                   "cd",
                                   "text/plain"));
    mode->setCurrentIndex(mode->findText("Raw"));
    EXPECT_EQ(editor->toPlainText(), QString("ab") + QChar(0xFFFD) + "cd");
    EXPECT_EQ(note->text(), QString("Invalid UTF-8 shown as \xEF\xBF\xBD"));
    // A body that ends inside a character is invalid too.
    view.showResponse(makeResponse(200, "ab\xE2\x82", "text/plain"));
    mode->setCurrentIndex(mode->findText("Raw"));
    EXPECT_EQ(note->text(), QString("Invalid UTF-8 shown as \xEF\xBF\xBD"));
    // A clean body, even one holding U+FFFD itself, has no note.
    view.showResponse(makeResponse(200, "ok \xEF\xBF\xBD", "text/plain"));
    mode->setCurrentIndex(mode->findText("Raw"));
    EXPECT_EQ(note->text(), "");
}

TEST(ResponseFormat, WrapNeverSplitsCrLf) {
    // The `\r` of a CR LF pair sits at the wrap column (the last character of the first piece).
    const QString text = QString(mr::ui::detail::kMaxLineChars - 1, 'x') + "\r\n" +
                         QString(mr::ui::detail::kMaxLineChars * 2, 'y') + "\r\nend";
    QList<int> continuation;
    const QString wrapped = mr::ui::detail::wrapLongLines(text, &continuation);
    EXPECT_EQ(wrapped.count("\r\n"), 2);
    EXPECT_FALSE(wrapped.contains("\r\n\n")) << "a break between CR and LF";
    for (qsizetype i = 0; i < wrapped.size(); ++i) {
        if (wrapped[i] == '\r') {
            ASSERT_LT(i + 1, wrapped.size());
            EXPECT_EQ(wrapped[i + 1], QChar('\n')) << "CR split from its LF at " << i;
        }
    }
    EXPECT_FALSE(continuation.isEmpty());
    EXPECT_EQ(QString(wrapped).remove('\n'), QString(text).remove('\n'));
}

TEST(ResponseView, ForcedHighlightAsksFirst) {
    ResponseView view;
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(force, QPushButton, view, "forceHighlightButton");
    FIND(mode, QComboBox, view, "bodyModeCombo");
    view.show();
    QString question;
    bool answer = false;
    view.setHighlightConfirmation([&](const QString& asked) {
        question = asked;
        return answer;
    });
    view.showResponse(makeResponse(200, bigJson(std::size_t{3} * 1024 * 1024), "application/json"));
    QTest::mouseClick(force, Qt::LeftButton);
    EXPECT_EQ(question,
              "Highlighting 3.0 MB may pause the app for a few seconds. Highlight anyway?");
    // No: nothing is scheduled; the view stays as it was, also after the event loop ran.
    FIND(note, QLabel, view, "noteLabel");
    EXPECT_TRUE(force->isEnabled());
    EXPECT_NE(note->text(), "Highlighting…");
    QCoreApplication::processEvents();
    EXPECT_EQ(mode->currentText(), "Raw");
    EXPECT_FALSE(editor->isHighlighting());
    EXPECT_TRUE(force->isVisible());
    answer = true;
    QTest::mouseClick(force, Qt::LeftButton);
    ASSERT_TRUE(waitFor([&] { return editor->isHighlighting(); },
                        [&] { return editor->toPlainText().left(40); }, 20000));
}

TEST(ResponseView, HighlightingTwoMbRawDoesNotStall) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    // Not shown: painting is not what this measures.
    // Clearly within the 2 MB limit, also with the display-only breaks: it is highlighted.
    const std::string json = bigJson(std::size_t{2} * 1024 * 1024 - 4096);
    view.showResponse(makeResponse(200, json, "application/json"));
    ASSERT_TRUE(waitFor([&] { return startsWith(*editor, "["); },
                        [&] { return editor->document()->firstBlock().text().left(40); }, 20000));
    // Timed from the Raw text in place, so the time is the highlighting's alone (building the
    // text and painting 16,384-character lines are Qt costs that a highlighter cannot slice).
    mode->setCurrentIndex(mode->findText("Raw"));
    ASSERT_TRUE(startsWith(*editor, "[{"));
    const StallReport report = runUntil([&] { return highlighted(*editor); });
    expectNoStall(report, *editor);
    EXPECT_TRUE(editor->isHighlighting());
    // Highlighted for real: some text has a format.
    bool formatted = false;
    for (QTextBlock block = editor->document()->begin(); block.isValid() && !formatted;
         block = block.next()) {
        formatted = !block.layout()->formats().isEmpty();
    }
    EXPECT_TRUE(formatted);
}

TEST(ResponseView, HighlightingSixMbRawDoesNotStall) {
    qApp->setProperty("mr.highlightLimitBytes", static_cast<qulonglong>(8) * 1024 * 1024);
    const std::shared_ptr<void> resetLimit(nullptr, [](void*) {
        qApp->setProperty("mr.highlightLimitBytes", QVariant()); // back to the default
    });
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    // Not shown: painting is not what this measures.
    // With the limit at 8 MB, 6 MB is highlighted: one pass would stall for seconds.
    const std::string json = bigJson(std::size_t{6} * 1024 * 1024);
    view.showResponse(makeResponse(200, json, "application/json"));
    ASSERT_TRUE(waitFor([&] { return startsWith(*editor, "["); },
                        [&] { return editor->document()->firstBlock().text().left(40); }, 30000));
    // Timed from the Raw text in place, so the time is the highlighting's alone (building the
    // text and painting 16,384-character lines are Qt costs that a highlighter cannot slice).
    mode->setCurrentIndex(mode->findText("Raw"));
    ASSERT_TRUE(startsWith(*editor, "[{"));
    const StallReport report = runUntil([&] { return highlighted(*editor); });
    expectNoStall(report, *editor);
    EXPECT_TRUE(editor->isHighlighting());
    // Highlighted for real: some text has a format.
    bool formatted = false;
    for (QTextBlock block = editor->document()->begin(); block.isValid() && !formatted;
         block = block.next()) {
        formatted = !block.layout()->formats().isEmpty();
    }
    EXPECT_TRUE(formatted);
}

TEST(ResponseView, HighlightingLargePrettyDoesNotStall) {
    qApp->setProperty("mr.highlightLimitBytes", static_cast<qulonglong>(8) * 1024 * 1024);
    const std::shared_ptr<void> resetLimit(nullptr, [](void*) {
        qApp->setProperty("mr.highlightLimitBytes", QVariant()); // back to the default
    });
    ResponseView view;
    FIND(editor, CodeEditor, view, "responseEditor");
    view.show();
    const std::string json = bigJson(std::size_t{4} * 1024 * 1024);
    view.showResponse(makeResponse(200, json, "application/json"));
    const StallReport report =
        runUntil([&] { return startsWith(*editor, "[") && highlighted(*editor); });
    expectNoStall(report, *editor);
}

TEST(ResponseView, BreaksForDisplayDoNotCountTowardTheLimit) {
    ResponseView view;
    FIND(mode, QComboBox, view, "bodyModeCombo");
    FIND(editor, CodeEditor, view, "responseEditor");
    FIND(force, QPushButton, view, "forceHighlightButton");
    view.show();
    // Exactly at the limit: the inserted breaks would push the text over it.
    std::string json = "[\"" + std::string(std::size_t{2} * 1024 * 1024 - 4, 'a') + "\"]";
    ASSERT_EQ(json.size(), std::size_t{2} * 1024 * 1024);
    view.showResponse(makeResponse(200, json, "application/json"));
    mode->setCurrentIndex(mode->findText("Raw"));
    EXPECT_FALSE(force->isVisible());
    EXPECT_TRUE(editor->isHighlighting());
}
