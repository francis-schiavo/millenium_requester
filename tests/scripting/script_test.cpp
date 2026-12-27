#include "mr/scripting/script.h"
#include "script_detail.h"

#include <atomic>
#include <chrono>
#include <clocale>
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
    const auto r = run("while(true){}", {200ms, std::size_t{64} * 1024 * 1024});
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message,
              "Script stopped after 0.2 s (limit in Tools \xE2\x80\xBA Preferences)");
}

TEST(Script, WallTimeMessageUsesSeconds) {
    const auto r = run("while(true){}", {1500ms, std::size_t{64} * 1024 * 1024});
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message,
              "Script stopped after 1.5 s (limit in Tools \xE2\x80\xBA Preferences)");
}

TEST(Script, EndlessPromiseChainStops) {
    const auto r = run("function f(){ Promise.resolve().then(f); } f();",
                       {200ms, std::size_t{64} * 1024 * 1024});
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message.rfind("Script stopped after 0.2 s", 0), 0U);
}

TEST(Script, MemoryLimitStops) {
    const auto r =
        run("let a = []; for (;;) a.push('x'.repeat(1e6));", {5s, std::size_t{8} * 1024 * 1024});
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

TEST(Script, ThrownObjectCannotRunCodeWithoutLimits) {
    const auto start = std::chrono::steady_clock::now();
    const auto r = run("throw {toJSON(){ let a=[]; for(;;) a.push('x'.repeat(1e7)); }};",
                       {300ms, std::size_t{8} * 1024 * 1024});
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Uncaught exception (non-Error object)");
    const auto g = run("const e = new Error('x'); Object.defineProperty(e, 'message', {get(){ let "
                       "a=[]; for(;;) a.push('x'.repeat(1e7)); }}); throw e;",
                       {300ms, std::size_t{8} * 1024 * 1024});
    ASSERT_TRUE(g.error);
    EXPECT_EQ(g.error->message, "Error");
}

TEST(Script, NonErrorThrowsAndRejectionsAreReadable) {
    const auto message = [](const char* code) {
        const auto r = run(code);
        return r.error ? r.error->message : std::string("<no error>");
    };
    EXPECT_EQ(message("throw 42;"), "Uncaught 42");
    EXPECT_EQ(message("throw {a:1};"), "Uncaught {\"a\":1}");
    EXPECT_EQ(message("throw [1,'x\\n',null,{b:[true]}];"),
              "Uncaught [1,\"x\\n\",null,{\"b\":[true]}]");
    EXPECT_EQ(message("throw {u:undefined,f(){},n:NaN};"), "Uncaught {\"n\":null}");
    EXPECT_EQ(message("throw {s:'\\ud800\\u0001\"'};"), "Uncaught {\"s\":\"\\ud800\\u0001\\\"\"}");
    EXPECT_EQ(message("let o = {}; for (let i = 0; i < 1000; i++) o = {o}; throw o;"),
              "Uncaught exception (non-Error object)");
    EXPECT_EQ(message("throw {a:new Array(1e6).fill(7)};").size(), std::size_t{10'000} + 9);
    EXPECT_EQ(message("Promise.reject(42);"), "Unhandled promise rejection: 42");
    EXPECT_EQ(message("Promise.reject({a:1});"), "Unhandled promise rejection: {\"a\":1}");
    // Not plain data (cycles, getters, toJSON, class instances): a fixed text, no user code.
    EXPECT_EQ(message("const o = {}; o.o = o; throw o;"), "Uncaught exception (non-Error object)");
    EXPECT_EQ(message("throw {get a(){ return 1; }};"), "Uncaught exception (non-Error object)");
    EXPECT_EQ(message("Object.prototype.toJSON = () => 1; throw {a:1};"),
              "Uncaught exception (non-Error object)");
    EXPECT_EQ(message("Promise.reject(new Map());"),
              "Unhandled promise rejection: (non-Error object)");
}

TEST(Script, SmallAllocationsReportOutOfMemory) {
    const ScriptLimits limits{5s, std::size_t{8} * 1024 * 1024};
    for (const char* code :
         {"let a=[]; for(;;) a.push({});", "let a=[]; for(;;) a.push([1]);",
          "let a={}; for(let i=0;;i++) a['k'+i]=i;", "let s=''; for(;;) s+='ab'+s.length;"}) {
        const auto r = run(code, limits);
        ASSERT_TRUE(r.error) << code;
        EXPECT_EQ(r.error->message, "Script ran out of memory (8 MB limit)") << code;
    }
}

TEST(Script, CompileRunningOutOfMemoryFailsCleanly) {
    // The memory limit may be hit at any allocation of a compile (eval, new Function): the
    // ballast moves that point. QuickJS must fail the compile cleanly, never read or patch byte
    // code it could not write (cmake/patch_quickjs.cmake).
    std::string body;
    for (int i = 0; i < 150; ++i) {
        const std::string n = std::to_string(i);
        body += "{ let v" + n + " = [" + n + ", 'a', {k: x, ['c' + " + n + "]: x?.y?.[0]}];\n";
        body += "  class C" + n + " extends Object { #p = " + n +
                "; static s = 1; constructor() { super(); this.q = `t${x}`; } "
                "get g() { return this.#p; } }\n";
        body +=
            "  for (const [a, b] of Object.entries({a: " + n + "})) { if (a === 'z') break; }\n";
        body += "  try { if (v" + n + ".length > 9) throw new Error('e'); } catch { v" + n +
                " = null; } finally { x = x ?? 1; }\n";
        body += "  const f" + n + " = async function* (...r) { yield* r; await null; };\n";
        body += "  switch (x) { case " + n + ": x++; break; default: x = (x | 0) + 1; }\n}\n";
    }
    std::string literal; // body as a single-quoted JavaScript string
    for (const char c : body) {
        if (c == '\\' || c == '\'') {
            literal += '\\';
            literal += c;
        } else if (c == '\n') {
            literal += "\\n";
        } else {
            literal += c;
        }
    }
    const ScriptLimits limits{20s, std::size_t{2} * 1024 * 1024};
    for (int kb = 0; kb <= 1900; kb += 10) {
        const std::string code = "const body = '" + literal +
                                 "';\nconst src = '(function (x) {' + body + '})';\n"
                                 "const ballast = 'x'.repeat(" +
                                 std::to_string(kb) +
                                 " * 1024);\nconst keep = [];\n"
                                 "for (;;) { keep.push(eval(src)); keep.push(new Function('x', "
                                 "body)); }\n";
        const auto r = run(code, limits);
        ASSERT_TRUE(r.error) << kb;
        EXPECT_EQ(r.error->message, "Script ran out of memory (2 MB limit)") << kb;
    }
}

TEST(Script, CaughtOutOfMemoryStillStops) {
    const auto r = run("try { let a=[]; for(;;) a.push({}); } catch (e) {} console.log('after');",
                       {5s, std::size_t{8} * 1024 * 1024});
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Script ran out of memory (8 MB limit)");
}

TEST(Script, UserErrorsAreNotRelabelled) {
    auto r = run("throw new Error('out of memory');");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Error: out of memory");
    r = run("throw new TypeError('Maximum call stack size exceeded');");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "TypeError: Maximum call stack size exceeded");
}

TEST(Script, NativeCallLoopHonoursTimeAndCancel) {
    const char* code = "for(;;) JSON.stringify(new Array(1e6).fill(1));";
    auto start = std::chrono::steady_clock::now();
    auto r = run(code, {200ms, std::size_t{64} * 1024 * 1024});
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1500ms);
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message,
              "Script stopped after 0.2 s (limit in Tools \xE2\x80\xBA Preferences)");

    std::atomic<bool> cancel{false};
    std::thread canceller([&cancel] {
        std::this_thread::sleep_for(50ms);
        cancel = true;
    });
    start = std::chrono::steady_clock::now();
    r = run(code, {}, [&cancel] { return cancel.load(); });
    canceller.join();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1500ms);
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Cancelled");
}

TEST(Script, TimeoutAndCancelCannotBeCaught) {
    auto r = run("try { while(true){} } catch (e) {} console.log('after');",
                 {200ms, std::size_t{64} * 1024 * 1024});
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message.rfind("Script stopped after 0.2 s", 0), 0U);
    EXPECT_TRUE(r.console.empty());
    std::atomic<bool> cancel{false};
    std::thread canceller([&cancel] {
        std::this_thread::sleep_for(50ms);
        cancel = true;
    });
    r = run("try { while(true){} } catch (e) {} console.log('after');", {},
            [&cancel] { return cancel.load(); });
    canceller.join();
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Cancelled");
    EXPECT_TRUE(r.console.empty());
}

TEST(Script, FormatSeconds) {
    using mr::scripting::detail::formatSeconds;
    EXPECT_EQ(formatSeconds(5000ms), "5");
    EXPECT_EQ(formatSeconds(200ms), "0.2");
    EXPECT_EQ(formatSeconds(1500ms), "1.5");
    EXPECT_EQ(formatSeconds(0ms), "0");
    EXPECT_EQ(formatSeconds(60000ms), "60");
    EXPECT_EQ(formatSeconds(249ms), "0.2");
}

TEST(Script, TimeoutMessageIgnoresLocale) {
    const std::string saved = std::setlocale(LC_NUMERIC, nullptr);
    bool set = false;
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "pt_BR.UTF-8"}) {
        if (std::setlocale(LC_NUMERIC, name) != nullptr) {
            set = true;
            break;
        }
    }
    if (!set) {
        GTEST_SKIP() << "no non-C locale installed";
    }
    const auto r = run("while(true){}", {200ms, std::size_t{64} * 1024 * 1024});
    std::setlocale(LC_NUMERIC, saved.c_str());
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message,
              "Script stopped after 0.2 s (limit in Tools \xE2\x80\xBA Preferences)");
}

TEST(Script, SyntaxErrorReportsItsLine) {
    const auto r = run("let a = 1;\nlet b = 2;\nlet = = 3;\n");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message.rfind("SyntaxError", 0), 0U);
    EXPECT_EQ(r.error->line, 3);
}

TEST(Script, LongBuiltInCallLoopStopsSoonAfterTheLimit) {
    // Each indexOf scans 3 MB without allocating; the interrupt check (every 100 operations, see
    // cmake/patch_quickjs.cmake) must come round within a few dozen calls. It took 19 s with a
    // check every 1,000 operations.
    const auto start = std::chrono::steady_clock::now();
    const auto r = run("const s = 'x'.repeat(3e6); for (;;) s.indexOf('y');",
                       {1s, std::size_t{64} * 1024 * 1024});
    EXPECT_LT(std::chrono::steady_clock::now() - start, 5s);
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message,
              "Script stopped after 1 s (limit in Tools \xE2\x80\xBA Preferences)");
}
