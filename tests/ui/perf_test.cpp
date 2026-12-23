#include "mr/ui/code_editor.h"
#include "mr/ui/main_window.h"
#include "mr/ui/response_view.h"

#include <QAbstractAnimation>
#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <filesystem>
#include <gtest/gtest.h>
#include <qt_wait.h>
#include <string>

namespace {

#ifdef NDEBUG
constexpr qint64 kStartLimitMs = 1000;
constexpr qint64 kBigBodyLimitMs = 3000;
#else
constexpr qint64 kStartLimitMs = 3000;
constexpr qint64 kBigBodyLimitMs = 3000;
#endif

/// A window on temporary settings and paths, so a test never reads the developer's data.
struct TempWindow {
    QTemporaryDir dir;
    QSettings settings{dir.filePath("s.ini"), QSettings::IniFormat};
    mr::ui::AppPaths paths{.configDir = std::filesystem::path(dir.path().toStdString()) / "c",
                           .dataDir = std::filesystem::path(dir.path().toStdString()) / "d"};
    mr::ui::MainWindow window{paths, &settings};
};

} // namespace

TEST(Perf, MainWindowStartsQuickly) {
    QElapsedTimer clock;
    clock.start();
    TempWindow t;
    t.window.show();
    QCoreApplication::processEvents();
    const qint64 ms = clock.elapsed();
    EXPECT_LT(ms, kStartLimitMs);
}

TEST(Perf, IdleWindowHasNoActiveTimers) {
    TempWindow t;
    t.window.show();
    QTest::qWait(500);
    QStringList active;
    for (QWidget* widget : QApplication::allWidgets()) {
        for (auto* timer : widget->findChildren<QTimer*>()) {
            if (timer->isActive()) {
                active << QString("%1 (%2 ms, single-shot %3) on %4")
                              .arg(timer->objectName())
                              .arg(timer->interval())
                              .arg(timer->isSingleShot())
                              .arg(widget->metaObject()->className());
            }
        }
        for (auto* animation : widget->findChildren<QAbstractAnimation*>()) {
            if (animation->state() == QAbstractAnimation::Running) {
                active << QString("animation on %1").arg(widget->metaObject()->className());
            }
        }
    }
    EXPECT_TRUE(active.isEmpty()) << active.join("; ").toStdString();
}

TEST(Perf, FiftyMegabyteResponseOpens) {
    std::string body = "[";
    const std::string item = R"({"id":12345,"name":"item","tags":["a","b"]},)";
    while (body.size() < std::size_t{50} * 1024 * 1024) {
        body += item;
    }
    body += "{}]";

    mr::core::Response response;
    response.status = 200;
    response.reason = "OK";
    response.headers.push_back({"Content-Type", "application/json", true});
    response.body = std::move(body);

    mr::ui::ResponseView view;
    view.show();
    FIND(editor, mr::ui::CodeEditor, view, "responseEditor");
    FIND(note, QLabel, view, "noteLabel");
    QElapsedTimer clock;
    clock.start();
    view.showResponse(response);
    // The formatter runs off the UI thread; wait for its result (the fallback display) too.
    ASSERT_TRUE(waitFor([&] { return note->text().contains("Showing the first 8 MiB"); },
                        [&] { return note->text(); }, 10000));
    EXPECT_LT(clock.elapsed(), kBigBodyLimitMs);
    EXPECT_FALSE(editor->isHighlighting());

    // The UI thread is free: a 0 ms single-shot fires within 200 ms.
    bool fired = false;
    QTimer::singleShot(0, [&] { fired = true; });
    EXPECT_TRUE(
        waitFor([&] { return fired; }, [] { return QString("single-shot did not fire"); }, 200));
}
