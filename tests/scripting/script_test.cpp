#include "mr/scripting/script.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <gtest/gtest.h>
#include <string>
#include <thread>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

using namespace mr::scripting;
using namespace std::chrono_literals;

namespace {

ScriptRun run(const std::string& code, ScriptLimits limits = {}, const CancelCheck& cancel = {}) {
    return runScript({"Request tests", "tests.js", code}, limits, cancel);
}

#ifdef _WIN32
unsigned __stdcall threadMain(void* arg) {
    (*static_cast<std::function<void()>*>(arg))();
    return 0;
}
#else
void* threadMain(void* arg) {
    (*static_cast<std::function<void()>*>(arg))();
    return nullptr;
}
#endif

/// Runs @p fn on a thread with a 4 MiB stack (what callers of runScript must provide).
void onBigStack(std::function<void()> fn) {
    constexpr unsigned kStack = 4U * 1024U * 1024U;
#ifdef _WIN32
    HANDLE h =
        reinterpret_cast<HANDLE>(_beginthreadex(nullptr, kStack, threadMain, &fn, 0, nullptr));
    ASSERT_NE(h, nullptr);
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kStack);
    pthread_t t;
    ASSERT_EQ(pthread_create(&t, &attr, threadMain, &fn), 0);
    pthread_join(t, nullptr);
    pthread_attr_destroy(&attr);
#endif
}

} // namespace

TEST(Script, ConsoleIsCaptured) {
    const auto r = run(
        "console.log('a', 1, {b:2}); console.warn('w'); console.info('i'); console.error('e');");
    ASSERT_FALSE(r.error);
    ASSERT_EQ(r.console.size(), 4U);
    EXPECT_EQ(r.console[0].text, "a 1 {\"b\":2}");
    EXPECT_EQ(r.console[0].level, LogLevel::Log);
    EXPECT_EQ(r.console[0].origin, "Request tests");
    EXPECT_EQ(r.console[1].level, LogLevel::Warn);
    EXPECT_EQ(r.console[2].level, LogLevel::Info);
    EXPECT_EQ(r.console[3].level, LogLevel::Error);
}

TEST(Script, ConsoleFallsBackToString) {
    const auto r =
        run("const a = {}; a.self = a; console.log(a, undefined, null, () => 1, Symbol('s'));");
    ASSERT_FALSE(r.error);
    ASSERT_EQ(r.console.size(), 1U);
    EXPECT_NE(r.console[0].text.find("[object Object] undefined null"), std::string::npos);
}

TEST(Script, ConsoleLimits) {
    auto r = run("console.log('x'.repeat(20000));");
    ASSERT_EQ(r.console.size(), 1U);
    EXPECT_EQ(r.console[0].text.size(), 10000U);
    r = run("for (let i = 0; i < 1500; i++) console.log(i);");
    ASSERT_EQ(r.console.size(), 1001U);
    EXPECT_EQ(r.console[999].text, "999");
    EXPECT_EQ(r.console[1000].text, "\xE2\x80\xA6 console output truncated");
}

TEST(Script, UncaughtErrorHasLine) {
    const auto r = run("let a = 1;\nlet b = 2;\nnotDefined + 1;\n");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->line, 3);
    EXPECT_EQ(r.error->message.rfind("ReferenceError", 0), 0U);
    EXPECT_EQ(r.error->origin, "Request tests");
}

TEST(Script, SyntaxErrorAndThrownValues) {
    auto r = run("let = = 1;");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message.rfind("SyntaxError", 0), 0U);
    r = run("throw 'boom';");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Uncaught boom");
}

TEST(Script, FreshContextEachRun) {
    ASSERT_FALSE(run("globalThis.x = 1;").error);
    const auto r = run("console.log(typeof x);");
    ASSERT_FALSE(r.error);
    ASSERT_EQ(r.console.size(), 1U);
    EXPECT_EQ(r.console[0].text, "undefined");
}

TEST(Script, WallTimeLimitStops) {
    const auto start = std::chrono::steady_clock::now();
    const auto r = run("while(true){}", {200ms, 64U * 1024U * 1024U});
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message,
              "Script stopped after 0.2 s (limit in Tools \xE2\x80\xBA Preferences)");
}

TEST(Script, WallTimeMessageUsesSeconds) {
    const auto r = run("while(true){}", {1500ms, 64U * 1024U * 1024U});
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message,
              "Script stopped after 1.5 s (limit in Tools \xE2\x80\xBA Preferences)");
}

TEST(Script, EndlessPromiseChainStops) {
    const auto r =
        run("function f(){ Promise.resolve().then(f); } f();", {200ms, 64U * 1024U * 1024U});
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message.rfind("Script stopped after 0.2 s", 0), 0U);
}

TEST(Script, MemoryLimitStops) {
    const auto r = run("let a = []; for (;;) a.push('x'.repeat(1e6));", {5s, 8U * 1024U * 1024U});
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Script ran out of memory (8 MB limit)");
}

TEST(Script, DeepRecursionIsAnError) {
    ScriptRun r;
    onBigStack([&r] { r = run("function f(){f()} f()"); });
    ASSERT_TRUE(r.error);
    EXPECT_NE(r.error->message.find("stack overflow"), std::string::npos) << r.error->message;
}

TEST(Script, CancelStopsScript) {
    std::atomic<bool> cancel{false};
    std::thread canceller([&cancel] {
        std::this_thread::sleep_for(50ms);
        cancel = true;
    });
    const auto start = std::chrono::steady_clock::now();
    const auto r = run("while(true){}", {}, [&cancel] { return cancel.load(); });
    canceller.join();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 350ms);
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Cancelled");
}

TEST(Script, SandboxHasNoHostAccess) {
    const auto r = run(R"(
for (const n of ['require','process','fetch','XMLHttpRequest','std','os','setTimeout','setInterval','WebAssembly','load','readFile','print']) {
  console.log(n + ':' + typeof globalThis[n]);
}
import('x').then(() => console.log('import:resolved'), () => console.log('import:rejected'));
)");
    ASSERT_FALSE(r.error) << r.error->message;
    for (std::size_t i = 0; i + 1 < r.console.size(); ++i) {
        EXPECT_NE(r.console[i].text.find(":undefined"), std::string::npos) << r.console[i].text;
    }
    ASSERT_EQ(r.console.size(), 13U);
    EXPECT_EQ(r.console.back().text, "import:rejected");
}

TEST(Script, PromisesSettle) {
    const auto r = run("Promise.resolve().then(()=>console.log('later')); console.log('now');");
    ASSERT_FALSE(r.error);
    ASSERT_EQ(r.console.size(), 2U);
    EXPECT_EQ(r.console[0].text, "now");
    EXPECT_EQ(r.console[1].text, "later");
}

TEST(Script, ErrorInPromiseJobIsReported) {
    const auto r = run("Promise.resolve().then(()=>{ console.log('a'); }); "
                       "Promise.resolve().then(()=>{ throw new Error('bad'); });");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Error: bad");
    EXPECT_EQ(r.error->line, 1);
}

TEST(Script, InvalidUtf8SourceIsRejected) {
    for (const char* bad : {"console.log('\xFF');", "\xC0\x80", "\xED\xA0\x80", "abc\xE2\x82"}) {
        const auto r = run(bad);
        ASSERT_TRUE(r.error) << bad;
        EXPECT_EQ(r.error->message, "tests.js is not valid UTF-8");
    }
    EXPECT_FALSE(run("console.log('\xE2\x82\xAC \xF0\x9F\x98\x80');").error);
}

TEST(Script, HandledRejectionIsNotAnError) {
    const auto r =
        run("const p = Promise.reject(new Error('x')); p.catch(() => console.log('caught'));");
    EXPECT_FALSE(r.error);
}
