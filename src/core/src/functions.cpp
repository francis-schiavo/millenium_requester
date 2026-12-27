#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <mr/core/functions.h>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <time.h> // NOLINT(modernize-deprecated-headers): timegm is POSIX, not in <ctime>
#include <utility>
#include <variant>
#include <vector>

namespace mr::core {

namespace {

constexpr std::string_view kNotValid = "Not a valid function call";
constexpr std::string_view kUuidArgs = "Uuidv4 takes no arguments";
constexpr std::string_view kParentDirArgs = "ParentDir takes one number, for example ParentDir(0)";
constexpr std::string_view kParentDirNoCollection = "ParentDir needs a request in a collection";
constexpr std::string_view kTimestampArgs =
    "Timestamp takes one format, for example Timestamp(\"iso\")";
constexpr int kMaxNumberDigits = 9;

bool isUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlnum(char c) { return isUpper(c) || isDigit(c) || (c >= 'a' && c <= 'z'); }
bool isControl(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u < 0x20 || u == 0x7f;
}

/// A cursor over the call text.
class Parser {
  public:
    explicit Parser(std::string_view text) : text_(text) {}

    void skipSpaces() {
        while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t')) {
            ++pos_;
        }
    }
    [[nodiscard]] bool atEnd() const { return pos_ >= text_.size(); }
    [[nodiscard]] char peek() const { return atEnd() ? '\0' : text_[pos_]; }
    bool take(char c) {
        if (peek() == c && !atEnd()) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool name(std::string& out) {
        while (true) {
            if (!isUpper(peek())) {
                return false;
            }
            const auto start = pos_;
            while (!atEnd() && isAlnum(text_[pos_])) {
                ++pos_;
            }
            out.append(text_.substr(start, pos_ - start));
            if (!take('.')) {
                return true;
            }
            out.push_back('.');
        }
    }

    bool arg(FunctionArg& out) {
        if (take('"')) {
            std::string value;
            while (true) {
                if (atEnd()) {
                    return false;
                }
                char c = text_[pos_++];
                if (c == '"') {
                    break;
                }
                if (c == '\\') {
                    if (atEnd() || (text_[pos_] != '"' && text_[pos_] != '\\')) {
                        return false;
                    }
                    c = text_[pos_++];
                } else if (isControl(c)) {
                    return false;
                }
                if (value.size() >= kMaxFunctionStringArgBytes) {
                    return false;
                }
                value.push_back(c);
            }
            out = std::move(value);
            return true;
        }
        std::int64_t number = 0;
        int digits = 0;
        while (isDigit(peek())) {
            if (++digits > kMaxNumberDigits) {
                return false;
            }
            number = number * 10 + (text_[pos_++] - '0');
        }
        if (digits == 0) {
            return false;
        }
        out = number;
        return true;
    }

  private:
    std::string_view text_;
    std::size_t pos_ = 0;
};

FunctionResult fail(std::string reason) {
    return {.value = std::nullopt, .error = std::move(reason)};
}
FunctionResult ok(std::string value) { return {.value = std::move(value), .error = {}}; }

std::uint64_t defaultRandom() {
    thread_local std::mt19937_64 engine = [] {
        std::random_device device;
        std::seed_seq seed{device(), device(), device(), device()};
        return std::mt19937_64(seed);
    }();
    return engine();
}

template <int Nibbles> void appendHex(std::string& out, std::uint64_t value) {
    constexpr std::string_view kHex = "0123456789abcdef";
    for (int i = Nibbles - 1; i >= 0; --i) {
        out.push_back(kHex[(value >> (static_cast<unsigned>(i) * 4U)) & 0xFU]);
    }
}

FunctionResult uuidv4(const FunctionCall& call, const FunctionContext& context) {
    if (!call.args.empty()) {
        return fail(std::string(kUuidArgs));
    }
    const auto draw = [&] { return context.random ? context.random() : defaultRandom(); };
    std::uint64_t hi = draw();
    std::uint64_t lo = draw();
    hi = (hi & ~std::uint64_t{0xF000}) | std::uint64_t{0x4000};
    lo = (lo & ~(std::uint64_t{0xC} << 60U)) | (std::uint64_t{0x8} << 60U);
    std::string out;
    out.reserve(36);
    appendHex<8>(out, hi >> 32U);
    out.push_back('-');
    appendHex<4>(out, hi >> 16U);
    out.push_back('-');
    appendHex<4>(out, hi);
    out.push_back('-');
    appendHex<4>(out, lo >> 48U);
    out.push_back('-');
    appendHex<12>(out, lo);
    return ok(std::move(out));
}

bool parentDirArgsOk(const FunctionCall& call) {
    return call.args.size() == 1 && std::holds_alternative<std::int64_t>(call.args[0]);
}

FunctionResult parentDir(const FunctionCall& call, const FunctionContext& context) {
    if (!parentDirArgsOk(call)) {
        return fail(std::string(kParentDirArgs));
    }
    if (context.folderNames.empty()) {
        return fail(std::string(kParentDirNoCollection));
    }
    const auto n = std::get<std::int64_t>(call.args[0]);
    if (n < 0 || static_cast<std::uint64_t>(n) >= context.folderNames.size()) {
        return fail("ParentDir(" + std::to_string(n) + ") is above the collection");
    }
    return ok(context.folderNames[static_cast<std::size_t>(n)]);
}

constexpr std::array<std::string_view, 7> kFormats{"http_date", "iso",  "iso_ms", "iso_local",
                                                   "date",      "unix", "unix_ms"};

/// The format a Timestamp call names, or the reason it is wrong.
std::pair<std::string, std::string> timestampFormat(const FunctionCall& call) {
    if (call.args.empty()) {
        return {"unix", {}};
    }
    if (call.args.size() != 1 || !std::holds_alternative<std::string>(call.args[0])) {
        return {{}, std::string(kTimestampArgs)};
    }
    const auto& format = std::get<std::string>(call.args[0]);
    for (const auto known : kFormats) {
        if (format == known) {
            return {format, {}};
        }
    }
    return {{},
            "Unknown Timestamp format \"" + shownFunctionText(format) +
                "\"; use http_date, iso, iso_ms, iso_local, date, unix or unix_ms"};
}

template <int Width> std::string pad(long long value) {
    std::string digits = std::to_string(value);
    if (static_cast<int>(digits.size()) < Width) {
        digits.insert(0, static_cast<std::size_t>(Width) - digits.size(), '0');
    }
    return digits;
}

/// Broken-down civil time, independent of `std::tm` and the locale.
struct Civil {
    long long year;
    int month; // 1-12
    int day;
    int hour;
    int minute;
    int second;
    int weekday; // 0 = Sunday
};

Civil civilUtc(std::chrono::sys_seconds seconds) {
    using namespace std::chrono;
    const auto dayPoint = floor<days>(seconds);
    const year_month_day ymd{dayPoint};
    const hh_mm_ss<std::chrono::seconds> time{seconds - dayPoint};
    return {.year = static_cast<int>(ymd.year()),
            .month = static_cast<int>(static_cast<unsigned>(ymd.month())),
            .day = static_cast<int>(static_cast<unsigned>(ymd.day())),
            .hour = static_cast<int>(time.hours().count()),
            .minute = static_cast<int>(time.minutes().count()),
            .second = static_cast<int>(time.seconds().count()),
            .weekday = static_cast<int>(weekday{dayPoint}.c_encoding())};
}

std::string isoDate(const Civil& c) {
    return pad<4>(c.year) + "-" + pad<2>(c.month) + "-" + pad<2>(c.day);
}

std::string isoTime(const Civil& c) {
    return pad<2>(c.hour) + ":" + pad<2>(c.minute) + ":" + pad<2>(c.second);
}

std::string httpDate(const Civil& c) {
    constexpr std::array<std::string_view, 7> kDays{"Sun", "Mon", "Tue", "Wed",
                                                    "Thu", "Fri", "Sat"};
    constexpr std::array<std::string_view, 12> kMonths{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    std::string out(kDays.at(static_cast<std::size_t>(c.weekday)));
    out += ", " + pad<2>(c.day) + " ";
    out += kMonths.at(static_cast<std::size_t>(c.month - 1));
    out += " " + pad<4>(c.year) + " " + isoTime(c) + " GMT";
    return out;
}

std::string isoLocal(std::chrono::sys_seconds seconds) {
    const auto t = static_cast<std::time_t>(seconds.time_since_epoch().count());
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &t) != 0) {
        return isoDate(civilUtc(seconds)) + "T" + isoTime(civilUtc(seconds)) + "+00:00";
    }
    const std::time_t asUtc = _mkgmtime(&local);
#else
    if (localtime_r(&t, &local) == nullptr) {
        return isoDate(civilUtc(seconds)) + "T" + isoTime(civilUtc(seconds)) + "+00:00";
    }
    const std::time_t asUtc = timegm(&local);
#endif
    if (asUtc == static_cast<std::time_t>(-1)) {
        return isoDate(civilUtc(seconds)) + "T" + isoTime(civilUtc(seconds)) + "+00:00";
    }
    const auto offset = static_cast<long long>(asUtc) - static_cast<long long>(t);
    const Civil c = civilUtc(seconds + std::chrono::seconds(offset));
    const long long minutes = (offset < 0 ? -offset : offset) / 60;
    return isoDate(c) + "T" + isoTime(c) + (offset < 0 ? "-" : "+") + pad<2>(minutes / 60) + ":" +
           pad<2>(minutes % 60);
}

FunctionResult timestamp(const FunctionCall& call, const FunctionContext& context) {
    auto [format, error] = timestampFormat(call);
    if (!error.empty()) {
        return fail(std::move(error));
    }
    using namespace std::chrono;
    const auto ms = floor<milliseconds>(context.now);
    const auto secs = floor<seconds>(context.now);
    if (format == "unix") {
        return ok(std::to_string(secs.time_since_epoch().count()));
    }
    if (format == "unix_ms") {
        return ok(std::to_string(ms.time_since_epoch().count()));
    }
    if (format == "iso_local") {
        return ok(isoLocal(sys_seconds{secs.time_since_epoch()}));
    }
    const Civil c = civilUtc(sys_seconds{secs.time_since_epoch()});
    if (format == "http_date") {
        return ok(httpDate(c));
    }
    if (format == "date") {
        return ok(isoDate(c));
    }
    std::string out = isoDate(c) + "T" + isoTime(c);
    if (format == "iso_ms") {
        out += "." + pad<3>((ms - secs).count());
    }
    return ok(out + "Z");
}

/// The reason the arguments of a known function can never work, or empty.
std::string staticError(const FunctionCall& call) {
    if (call.name == "Uuidv4") {
        return call.args.empty() ? std::string() : std::string(kUuidArgs);
    }
    if (call.name == "ParentDir") {
        return parentDirArgsOk(call) ? std::string() : std::string(kParentDirArgs);
    }
    if (call.name == "Timestamp") {
        return timestampFormat(call).second;
    }
    return "Unknown function " + shownFunctionText(call.name);
}

} // namespace

std::string shownFunctionText(std::string_view text) {
    std::string out;
    std::size_t chars = 0;
    for (const char c : text) {
        const bool continuation = (static_cast<unsigned char>(c) & 0xC0U) == 0x80U;
        if (!continuation) {
            if (chars == kMaxShownFunctionChars) {
                out.append("\xE2\x80\xA6");
                return out;
            }
            ++chars;
        }
        out.push_back(isControl(c) ? ' ' : c);
    }
    return out;
}

bool isFunctionName(std::string_view placeholderName) {
    return !placeholderName.empty() && isUpper(placeholderName.front());
}

std::optional<FunctionCall> parseFunctionCall(std::string_view text) {
    if (text.size() > kMaxFunctionCallBytes) {
        return std::nullopt;
    }
    Parser parser(text);
    FunctionCall call;
    parser.skipSpaces();
    if (!parser.name(call.name)) {
        return std::nullopt;
    }
    if (parser.take('(')) {
        parser.skipSpaces();
        if (!parser.take(')')) {
            while (true) {
                if (call.args.size() == kMaxFunctionArgs) {
                    return std::nullopt;
                }
                FunctionArg arg;
                if (!parser.arg(arg)) {
                    return std::nullopt;
                }
                call.args.push_back(std::move(arg));
                parser.skipSpaces();
                if (parser.take(')')) {
                    break;
                }
                if (!parser.take(',')) {
                    return std::nullopt;
                }
                parser.skipSpaces();
            }
        }
    }
    parser.skipSpaces();
    if (!parser.atEnd()) {
        return std::nullopt;
    }
    return call;
}

FunctionResult evaluateFunction(const FunctionCall& call, const FunctionContext& context) {
    if (call.name == "Uuidv4") {
        return uuidv4(call, context);
    }
    if (call.name == "ParentDir") {
        return parentDir(call, context);
    }
    if (call.name == "Timestamp") {
        return timestamp(call, context);
    }
    return fail(staticError(call));
}

FunctionResult callFunction(std::string_view text, const FunctionContext& context) {
    const auto call = parseFunctionCall(text);
    if (!call) {
        return fail(std::string(kNotValid));
    }
    return evaluateFunction(*call, context);
}

std::string checkFunctionCall(std::string_view text) {
    const auto call = parseFunctionCall(text);
    if (!call) {
        return std::string(kNotValid);
    }
    return staticError(*call);
}

const std::vector<FunctionInfo>& functionList() {
    static const std::vector<FunctionInfo> kList{
        {.name = "Uuidv4",
         .signature = "Uuidv4",
         .description = "A random UUID (version 4)",
         .takesArguments = false},
        {.name = "ParentDir",
         .signature = "ParentDir(n)",
         .description = "Name of the folder n levels above the request",
         .takesArguments = true},
        {.name = "Timestamp",
         .signature = "Timestamp(\"format\")",
         .description = "The current time (http_date, iso, iso_ms, iso_local, date, unix, unix_ms)",
         .takesArguments = true},
    };
    return kList;
}

} // namespace mr::core
