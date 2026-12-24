#include <chrono>
#include <clocale>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <gtest/gtest.h>
#include <locale>
#include <memory>
#include <mr/core/functions.h>
#include <optional>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace mr::core;

namespace {

// 2026-12-24T15:04:05.123Z
constexpr std::int64_t kFixedMs = 1798124645123;

FunctionContext fixedContext(std::vector<std::string> folders = {"Pets", "Store", "Petstore"}) {
    FunctionContext context;
    context.folderNames = std::move(folders);
    context.now = std::chrono::system_clock::time_point(std::chrono::milliseconds(kFixedMs));
    auto counter = std::make_shared<std::uint64_t>(0);
    context.random = [counter] { return ++*counter * 0x9E3779B97F4A7C15ULL; };
    return context;
}

std::string value(std::string_view text, const FunctionContext& context = fixedContext()) {
    const auto result = callFunction(text, context);
    EXPECT_TRUE(result.value.has_value()) << text << ": " << result.error;
    EXPECT_TRUE(result.error.empty()) << text;
    return result.value.value_or("");
}

std::string error(std::string_view text, const FunctionContext& context = fixedContext()) {
    const auto result = callFunction(text, context);
    EXPECT_FALSE(result.value.has_value()) << text;
    return result.error;
}

std::string iso(std::string_view f) { return "Timestamp(\"" + std::string(f) + "\")"; }

} // namespace

TEST(Functions, IsFunctionName) {
    EXPECT_TRUE(isFunctionName("Uuidv4"));
    EXPECT_TRUE(isFunctionName("A.B"));
    EXPECT_FALSE(isFunctionName("uuidv4"));
    EXPECT_FALSE(isFunctionName(""));
    EXPECT_FALSE(isFunctionName("_X"));
}

TEST(Functions, Parse) {
    auto call = parseFunctionCall("Uuidv4");
    ASSERT_TRUE(call);
    EXPECT_EQ(call->name, "Uuidv4");
    EXPECT_TRUE(call->args.empty());

    call = parseFunctionCall("Uuidv4()");
    ASSERT_TRUE(call);
    EXPECT_TRUE(call->args.empty());

    call = parseFunctionCall("Timestamp( \"iso\" )");
    ASSERT_TRUE(call);
    ASSERT_EQ(call->args.size(), 1U);
    EXPECT_EQ(std::get<std::string>(call->args[0]), "iso");

    call = parseFunctionCall("ParentDir(2)");
    ASSERT_TRUE(call);
    ASSERT_EQ(call->args.size(), 1U);
    EXPECT_EQ(std::get<std::int64_t>(call->args[0]), 2);

    call = parseFunctionCall("A.B(\"x\", 3)");
    ASSERT_TRUE(call);
    EXPECT_EQ(call->name, "A.B");
    ASSERT_EQ(call->args.size(), 2U);
    EXPECT_EQ(std::get<std::string>(call->args[0]), "x");
    EXPECT_EQ(std::get<std::int64_t>(call->args[1]), 3);

    call = parseFunctionCall("Ts(\"a\\\"b\", \"c\\\\d\",\t7 )");
    ASSERT_TRUE(call);
    ASSERT_EQ(call->args.size(), 3U);
    EXPECT_EQ(std::get<std::string>(call->args[0]), "a\"b");
    EXPECT_EQ(std::get<std::string>(call->args[1]), "c\\d");

    call = parseFunctionCall("A(123456789)");
    ASSERT_TRUE(call);
    EXPECT_EQ(std::get<std::int64_t>(call->args[0]), 123456789);

    call = parseFunctionCall("A(1,2,3,4,5,6,7,8)");
    ASSERT_TRUE(call);
    EXPECT_EQ(call->args.size(), 8U);

    EXPECT_TRUE(parseFunctionCall("A(\"" + std::string(256, 'x') + "\")"));
}

TEST(Functions, ParseRefusesMalformed) {
    const std::vector<std::string> bad{
        "Timestamp(",
        "Timestamp(\"iso\"",
        "Timestamp(\"iso)",
        "uuidv4",
        "A..B",
        "A.",
        ".A",
        "A.b",
        "A(1,)",
        "A(,1)",
        "A(-1)",
        "A(1234567890)",
        "A(x)",
        "A(1 2)",
        "A()x",
        "Timestamp (\"iso\")",
        "Uuidv4 ()",
        "A. B",
        "A(\"\\n\")",
        "A(\"a\nb\")",
        std::string("A(\"a\0b\")", 8),
        "A(\"a\tb\")",
        "A(1,2,3,4,5,6,7,8,9)",
        "A(\"" + std::string(300, 'x') + "\")",
        "A(" + std::string(2000, '1') + ")",
        "A(\"" + std::string(2000, 'x') + "\")",
        "A(" + std::string(10000, ',') + ")",
        "",
    };
    for (const auto& text : bad) {
        EXPECT_FALSE(parseFunctionCall(text)) << text.substr(0, 40);
        EXPECT_EQ(error(text), "Not a valid function call");
    }
}

TEST(Functions, ParseOfHugeTextIsQuick) {
    const std::string huge = "Timestamp(\"" + std::string(1024 * 1024, 'x') + "\")";
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(parseFunctionCall(huge));
    EXPECT_EQ(checkFunctionCall(huge), "Not a valid function call");
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(50));
}

TEST(Functions, Uuidv4) {
    const std::regex pattern(
        "^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$");
    const FunctionContext context = fixedContext();
    const std::string a = value("Uuidv4", context);
    const std::string b = value("Uuidv4()", context);
    EXPECT_TRUE(std::regex_match(a, pattern)) << a;
    EXPECT_TRUE(std::regex_match(b, pattern)) << b;
    EXPECT_NE(a, b);

    // No random source: the default generator.
    FunctionContext noRandom = fixedContext();
    noRandom.random = nullptr;
    const std::string c = value("Uuidv4", noRandom);
    const std::string d = value("Uuidv4", noRandom);
    EXPECT_TRUE(std::regex_match(c, pattern)) << c;
    EXPECT_NE(c, d);

    // Every bit set or clear: version and variant are still forced.
    FunctionContext ones = fixedContext();
    ones.random = [] { return ~std::uint64_t{0}; };
    EXPECT_EQ(value("Uuidv4", ones), "ffffffff-ffff-4fff-bfff-ffffffffffff");
    FunctionContext zeros = fixedContext();
    zeros.random = [] { return std::uint64_t{0}; };
    EXPECT_EQ(value("Uuidv4", zeros), "00000000-0000-4000-8000-000000000000");

    EXPECT_EQ(error("Uuidv4(1)"), "Uuidv4 takes no arguments");
    EXPECT_EQ(error("Uuidv4(\"x\")"), "Uuidv4 takes no arguments");
}

TEST(Functions, ParentDir) {
    EXPECT_EQ(value("ParentDir(0)"), "Pets");
    EXPECT_EQ(value("ParentDir( 1 )"), "Store");
    EXPECT_EQ(value("ParentDir(2)"), "Petstore");
    EXPECT_EQ(error("ParentDir(3)"), "ParentDir(3) is above the collection");
    EXPECT_EQ(error("ParentDir(999999999)"), "ParentDir(999999999) is above the collection");
    EXPECT_EQ(error("ParentDir(0)", fixedContext({})), "ParentDir needs a request in a collection");
    for (const char* bad : {"ParentDir", "ParentDir()", "ParentDir(\"1\")", "ParentDir(1, 2)"}) {
        EXPECT_EQ(error(bad), "ParentDir takes one number, for example ParentDir(0)") << bad;
    }
}

TEST(Functions, Timestamp) {
    EXPECT_EQ(value(iso("http_date")), "Thu, 24 Dec 2026 15:04:05 GMT");
    EXPECT_EQ(value(iso("iso")), "2026-12-24T15:04:05Z");
    EXPECT_EQ(value(iso("iso_ms")), "2026-12-24T15:04:05.123Z");
    EXPECT_EQ(value(iso("date")), "2026-12-24");
    EXPECT_EQ(value(iso("unix")), "1798124645");
    EXPECT_EQ(value(iso("unix_ms")), "1798124645123");
    EXPECT_EQ(value("Timestamp"), "1798124645");
    EXPECT_EQ(value("Timestamp()"), "1798124645");
    EXPECT_EQ(value(" Timestamp(\"iso\")\t"), "2026-12-24T15:04:05Z");

    FunctionContext zeroMs = fixedContext();
    zeroMs.now = std::chrono::system_clock::time_point(std::chrono::seconds(1798124645));
    EXPECT_EQ(value(iso("iso_ms"), zeroMs), "2026-12-24T15:04:05.000Z");

    EXPECT_EQ(error(iso("x")), "Unknown Timestamp format \"x\"; use http_date, iso, iso_ms, "
                               "iso_local, date, unix or unix_ms");
    EXPECT_EQ(error(iso("ISO")), "Unknown Timestamp format \"ISO\"; use http_date, iso, iso_ms, "
                                 "iso_local, date, unix or unix_ms");
    EXPECT_EQ(error(iso(std::string(70, 'y'))),
              "Unknown Timestamp format \"" + std::string(60, 'y') +
                  "\xE2\x80\xA6\"; use http_date, iso, iso_ms, iso_local, date, unix or unix_ms");
    for (const char* bad : {"Timestamp(1)", "Timestamp(\"iso\", \"iso\")"}) {
        EXPECT_EQ(error(bad), "Timestamp takes one format, for example Timestamp(\"iso\")") << bad;
    }
}

TEST(Functions, TimestampIsoLocal) {
    const std::string local = value(iso("iso_local"));
    const std::regex pattern(R"(^2026-12-2(\d)T(\d\d):(\d\d):05([+-])(\d\d):(\d\d)$)");
    std::smatch m;
    ASSERT_TRUE(std::regex_match(local, m, pattern)) << local;
    // The local wall time minus the offset is the UTC instant 24th 15:04.
    const int day = std::stoi(m[1]);
    const int localMinutes = (day - 4) * 24 * 60 + std::stoi(m[2]) * 60 + std::stoi(m[3]);
    const int sign = m[4] == "-" ? -1 : 1;
    const int offset = sign * (std::stoi(m[5]) * 60 + std::stoi(m[6]));
    EXPECT_EQ(localMinutes - offset, 15 * 60 + 4) << local;

    // The offset matches the C library's view of the local zone.
    const std::time_t t = 1798124645;
    std::tm tm{};
#ifdef _WIN32
    ASSERT_EQ(localtime_s(&tm, &t), 0);
    const std::time_t asUtc = _mkgmtime(&tm);
#else
    ASSERT_NE(localtime_r(&t, &tm), nullptr);
    const std::time_t asUtc = timegm(&tm);
#endif
    EXPECT_EQ(static_cast<long long>(asUtc - t), offset * 60LL) << local;
}

// POSIX only (TZ strings); on Windows only TimestampIsoLocal's C library check runs.
#ifndef _WIN32
namespace {

/// Sets TZ for one scope and restores it.
class ZoneGuard {
  public:
    explicit ZoneGuard(const char* zone) {
        if (const char* old = std::getenv("TZ")) {
            old_ = old;
        }
        setenv("TZ", zone, 1);
        tzset();
    }
    ZoneGuard(const ZoneGuard&) = delete;
    ZoneGuard& operator=(const ZoneGuard&) = delete;
    ~ZoneGuard() {
        if (old_) {
            setenv("TZ", old_->c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();
    }

  private:
    std::optional<std::string> old_;
};

} // namespace

TEST(Functions, TimestampIsoLocalInFixedZones) {
    {
        const ZoneGuard zone("UTC0");
        EXPECT_EQ(value(iso("iso_local")), "2026-12-24T15:04:05+00:00");
    }
    {
        const ZoneGuard zone("IST-5:30"); // India, half-hour offset, POSIX TZ syntax
        EXPECT_EQ(value(iso("iso_local")), "2026-12-24T20:34:05+05:30");
    }
    {
        const ZoneGuard zone("NST3:30NDT,M3.2.0,M11.1.0"); // Newfoundland
        EXPECT_EQ(value(iso("iso_local")), "2026-12-24T11:34:05-03:30");
    }
    {
        const ZoneGuard zone("CET-1CEST,M3.5.0,M10.5.0/3"); // Berlin: winter here, summer below
        EXPECT_EQ(value(iso("iso_local")), "2026-12-24T16:04:05+01:00");
        FunctionContext summer = fixedContext();
        summer.now = std::chrono::system_clock::time_point(
            std::chrono::seconds(1782313445)); // 2026-06-24T15:04:05Z
        EXPECT_EQ(value(iso("iso_local"), summer), "2026-06-24T17:04:05+02:00");
    }
}
#endif

TEST(Functions, HttpDateIgnoresLocale) {
    const std::string expected = "Thu, 24 Dec 2026 15:04:05 GMT";
    const std::string oldC = std::setlocale(LC_ALL, nullptr);
    const std::locale oldGlobal = std::locale::global(std::locale::classic());
    for (const char* name : {"de_DE.UTF-8", "fr_FR.UTF-8", ""}) {
        try {
            std::locale::global(std::locale(name));
        } catch (const std::runtime_error&) {
            continue;
        }
        std::setlocale(LC_ALL, name);
        EXPECT_EQ(value(iso("http_date")), expected) << name;
        EXPECT_EQ(value(iso("unix_ms")), "1798124645123") << name;
    }
    std::locale::global(oldGlobal);
    std::setlocale(LC_ALL, oldC.c_str());
}

TEST(Functions, ShownText) {
    EXPECT_EQ(kMaxShownFunctionChars, 60U);
    EXPECT_EQ(shownFunctionText("Foo"), "Foo");
    EXPECT_EQ(shownFunctionText(std::string("a\nb\tc\0d\x7f", 8)), "a b c d ");
    EXPECT_EQ(shownFunctionText(std::string(60, 'x')), std::string(60, 'x'));
    EXPECT_EQ(shownFunctionText(std::string(61, 'x')), std::string(60, 'x') + "\xE2\x80\xA6");
    std::string accents;
    for (int i = 0; i < 61; ++i) {
        accents += "\xC3\xA9";
    }
    EXPECT_EQ(shownFunctionText(accents), accents.substr(0, 120) + "\xE2\x80\xA6");
}

TEST(Functions, Unknown) {
    EXPECT_EQ(error("Foo"), "Unknown function Foo");
    EXPECT_EQ(error("A.B"), "Unknown function A.B");
    EXPECT_EQ(error("A.B(1, \"x\")"), "Unknown function A.B");
    EXPECT_EQ(error("Uuidv4.X"), "Unknown function Uuidv4.X");
}

TEST(Functions, Check) {
    for (const char* fine :
         {"Uuidv4", "Uuidv4()", "ParentDir(9)", "Timestamp", "Timestamp(\"iso\")"}) {
        EXPECT_EQ(checkFunctionCall(fine), "") << fine;
    }
    EXPECT_EQ(checkFunctionCall("Timestamp("), "Not a valid function call");
    EXPECT_EQ(checkFunctionCall("Foo"), "Unknown function Foo");
    EXPECT_EQ(checkFunctionCall("Uuidv4(1)"), "Uuidv4 takes no arguments");
    EXPECT_EQ(checkFunctionCall("ParentDir"),
              "ParentDir takes one number, for example ParentDir(0)");
    EXPECT_EQ(checkFunctionCall("Timestamp(1)"),
              "Timestamp takes one format, for example Timestamp(\"iso\")");
    EXPECT_EQ(checkFunctionCall(iso("x")), "Unknown Timestamp format \"x\"; use http_date, iso, "
                                           "iso_ms, iso_local, date, unix or unix_ms");
}

TEST(Functions, List) {
    const auto& list = functionList();
    ASSERT_EQ(list.size(), 3U);
    EXPECT_EQ(list[0].name, "Uuidv4");
    EXPECT_EQ(list[0].signature, "Uuidv4");
    EXPECT_EQ(list[0].description, "A random UUID (version 4)");
    EXPECT_FALSE(list[0].takesArguments);
    EXPECT_EQ(list[1].name, "ParentDir");
    EXPECT_EQ(list[1].signature, "ParentDir(n)");
    EXPECT_EQ(list[1].description, "Name of the folder n levels above the request");
    EXPECT_TRUE(list[1].takesArguments);
    EXPECT_EQ(list[2].name, "Timestamp");
    EXPECT_EQ(list[2].signature, "Timestamp(\"format\")");
    EXPECT_EQ(list[2].description,
              "The current time (http_date, iso, iso_ms, iso_local, date, unix, unix_ms)");
    EXPECT_TRUE(list[2].takesArguments);
}
