#include "yaml_json.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <yaml-cpp/depthguard.h>
#include <yaml-cpp/eventhandler.h>
#include <yaml-cpp/yaml.h>

namespace mr::openapi::detail {
namespace {

constexpr std::size_t kMaxDepth = 256;
constexpr const char* kTooLarge =
    "The document is too large or too deeply nested (more than 2,000,000 values)";

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool allDigits(std::string_view s) {
    if (s.empty()) {
        return false;
    }
    for (const char c : s) {
        if (!isDigit(c)) {
            return false;
        }
    }
    return true;
}

/// Integer in base 10 (optional sign), `0o` octal or `0x` hex, per the YAML 1.2 core schema.
bool parseInt(std::string_view s, Json& out) {
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'o')) {
        std::uint64_t v = 0;
        const int base = s[1] == 'x' ? 16 : 8;
        const auto [p, ec] = std::from_chars(s.data() + 2, s.data() + s.size(), v, base);
        if (ec != std::errc{} || p != s.data() + s.size()) {
            return false;
        }
        out = v;
        return true;
    }
    bool negative = false;
    std::string_view digits = s;
    if (!digits.empty() && (digits[0] == '+' || digits[0] == '-')) {
        negative = digits[0] == '-';
        digits.remove_prefix(1);
    }
    if (!allDigits(digits)) {
        return false;
    }
    if (negative) {
        std::int64_t v = 0;
        const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (ec == std::errc{} && p == s.data() + s.size()) {
            out = v;
            return true;
        }
    } else {
        std::uint64_t v = 0;
        const auto [p, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), v);
        if (ec == std::errc{} && p == digits.data() + digits.size()) {
            if (v <= static_cast<std::uint64_t>(INT64_MAX)) {
                out = static_cast<std::int64_t>(v);
            } else {
                out = v;
            }
            return true;
        }
    }
    return false; // out of 64-bit range: handled as a float by the caller
}

/// `[-+]? (digits ('.' digits*)? | '.' digits+) ([eE] [-+]? digits+)?`
bool parseFloat(std::string_view s, Json& out) {
    std::string_view t = s;
    if (!t.empty() && (t[0] == '+' || t[0] == '-')) {
        t.remove_prefix(1);
    }
    std::size_t i = 0;
    std::size_t intDigits = 0;
    while (i < t.size() && isDigit(t[i])) {
        ++i;
        ++intDigits;
    }
    std::size_t fracDigits = 0;
    if (i < t.size() && t[i] == '.') {
        ++i;
        while (i < t.size() && isDigit(t[i])) {
            ++i;
            ++fracDigits;
        }
    }
    if (intDigits == 0 && fracDigits == 0) {
        return false;
    }
    if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
        ++i;
        if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
            ++i;
        }
        std::size_t expDigits = 0;
        while (i < t.size() && isDigit(t[i])) {
            ++i;
            ++expDigits;
        }
        if (expDigits == 0) {
            return false;
        }
    }
    if (i != t.size()) {
        return false;
    }
    double v = 0;
    const char* begin = s.data() + (s[0] == '+' ? 1 : 0);
    const auto [p, ec] = std::from_chars(begin, s.data() + s.size(), v);
    if (p != s.data() + s.size() || (ec != std::errc{} && ec != std::errc::result_out_of_range)) {
        return false;
    }
    if (ec == std::errc::result_out_of_range || v > 1.7976931348623157e308 ||
        v < -1.7976931348623157e308) {
        return false; // not representable: keep the text
    }
    out = v;
    return true;
}

/// YAML 1.2 core schema resolution of a plain (unquoted) scalar.
Json plainScalar(const std::string& s) {
    if (s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL") {
        return nullptr;
    }
    if (s == "true" || s == "True" || s == "TRUE") {
        return true;
    }
    if (s == "false" || s == "False" || s == "FALSE") {
        return false;
    }
    Json v;
    if (parseInt(s, v) || parseFloat(s, v)) {
        return v;
    }
    return s; // includes .inf/.nan: JSON cannot hold them
}

Json scalarValue(const std::string& text, bool forceString) {
    return forceString ? Json(text) : plainScalar(text);
}

/// Thrown from the handler to abandon the parse.
struct LimitReached {};
/// Thrown when the produced string bytes pass the budget.
struct BytesLimitReached {};
/// Thrown when `NodeBudget::cancel` is set.
struct CancelRequested {};

/// Builds JSON from parser events.
class Builder : public YAML::EventHandler {
  public:
    explicit Builder(NodeBudget& budget) : budget_(budget) {}

    Json take() { return std::move(root_); }

    void OnDocumentStart(const YAML::Mark&) override {}
    void OnDocumentEnd() override {}

    void OnNull(const YAML::Mark&, YAML::anchor_t anchor) override {
        tick();
        const std::size_t count = atKey() ? 0 : 1;
        charge(count);
        finish(Json(nullptr), count, 0, anchor, std::string());
    }
    void OnAlias(const YAML::Mark&, YAML::anchor_t anchor) override {
        tick();
        const auto it = anchors_.find(anchor);
        if (it == anchors_.end()) {
            charge(1);
            finish(Json(nullptr), 1, 0, 0, std::nullopt);
            return;
        }
        charge(it->second.count);
        chargeBytes(it->second.bytes);
        Json copy = it->second.value;
        finish(std::move(copy), it->second.count, it->second.bytes, 0, std::nullopt);
    }
    void OnScalar(const YAML::Mark&, const std::string& tag, YAML::anchor_t anchor,
                  const std::string& value) override {
        tick();
        const bool key = atKey();
        charge(key ? 0 : 1);
        chargeBytes(value.size());
        // "!" marks quoted and block scalars; an explicit !!str forces a string.
        const bool forceString = tag == "!" || tag == "tag:yaml.org,2002:str" || tag == "!!str";
        finish(scalarValue(value, forceString), key ? 0 : 1, value.size(), anchor, value);
    }
    void OnSequenceStart(const YAML::Mark&, const std::string&, YAML::anchor_t anchor,
                         YAML::EmitterStyle::value) override {
        tick();
        open(Json::array(), anchor, false);
    }
    void OnSequenceEnd() override {
        tick();
        close();
    }
    void OnMapStart(const YAML::Mark&, const std::string&, YAML::anchor_t anchor,
                    YAML::EmitterStyle::value) override {
        tick();
        open(Json::object(), anchor, true);
    }
    void OnMapEnd() override {
        tick();
        close();
    }

  private:
    struct Frame {
        Json value;
        std::size_t count = 1;    // this container plus everything in it
        std::uintmax_t bytes = 0; // string bytes of its keys and values
        YAML::anchor_t anchor = 0;
        bool isMap = false;
        bool expectKey = true;
        std::string key;
        std::size_t complexKeys = 0;
        std::unordered_map<std::string, std::size_t> index;
    };
    struct Anchored {
        Json value;
        std::size_t count = 0;
        std::uintmax_t bytes = 0;
    };

    /// Counts one parse event; every 4,096th looks at the cancel flag.
    void tick() {
        if ((++events_ & 4095U) == 0 && budget_.cancel != nullptr &&
            budget_.cancel->load(std::memory_order_relaxed)) {
            throw CancelRequested{};
        }
    }

    void charge(std::size_t n) {
        budget_.used += n;
        if (budget_.used > budget_.max) {
            throw LimitReached{};
        }
    }

    void chargeBytes(std::uintmax_t n) {
        budget_.bytesUsed += n;
        if (budget_.bytesUsed > budget_.bytesMax) {
            throw BytesLimitReached{};
        }
    }

    /// True when the next scalar is a mapping key.
    bool atKey() const {
        return !frames_.empty() && frames_.back().isMap && frames_.back().expectKey;
    }

    void open(Json value, YAML::anchor_t anchor, bool isMap) {
        charge(1);
        if (frames_.size() >= kMaxDepth) {
            throw LimitReached{};
        }
        Frame f;
        f.value = std::move(value);
        f.anchor = anchor;
        f.isMap = isMap;
        frames_.push_back(std::move(f));
    }

    void close() {
        Frame f = std::move(frames_.back());
        frames_.pop_back();
        finish(std::move(f.value), f.count, f.bytes, f.anchor, std::nullopt);
    }

    /// A value of @p count nodes is complete; @p text is the raw text of a scalar (for map keys).
    void finish(Json value, std::size_t count, std::uintmax_t bytes, YAML::anchor_t anchor,
                std::optional<std::string> text) {
        if (anchor != 0) {
            // The copy kept for aliases. A key scalar (count 0) still counts as one value there.
            count = std::max<std::size_t>(count, 1);
            charge(count);
            chargeBytes(bytes);
            anchors_[anchor] = Anchored{.value = value, .count = count, .bytes = bytes};
        }
        if (frames_.empty()) {
            root_ = std::move(value);
            return;
        }
        Frame& top = frames_.back();
        top.bytes += bytes;
        if (!top.isMap || !top.expectKey) {
            top.count += count;
        }
        if (!top.isMap) {
            top.value.get_ref<Json::array_t&>().push_back(std::move(value));
            return;
        }
        if (top.expectKey) {
            if (text) {
                top.key = std::move(*text);
            } else {
                top.key = "<complex key " + std::to_string(++top.complexKeys) + ">";
            }
            top.expectKey = false;
            return;
        }
        top.expectKey = true;
        if (frames_.size() == 1 && top.key == "openapi" && value.is_number() && text) {
            value = Json(*text); // keep `3.10` as written: as a double it would read as 3.1
        }
        auto& object = top.value.get_ref<Json::object_t&>();
        const auto [it, inserted] = top.index.try_emplace(top.key, object.size());
        if (inserted) {
            object.emplace_back(top.key, std::move(value));
        } else {
            (object.begin() + static_cast<std::ptrdiff_t>(it->second))->second = std::move(value);
        }
    }

    NodeBudget& budget_;
    std::size_t events_ = 0;
    std::vector<Frame> frames_;
    std::unordered_map<YAML::anchor_t, Anchored> anchors_;
    Json root_;
};

} // namespace

std::string expandLimitMessage(std::uintmax_t bytesMax) {
    return "The document expands to more than " + std::to_string(bytesMax / (1024ULL * 1024ULL)) +
           " MB";
}

bool parseToJson(const std::string& text, Json& out, NodeBudget& budget, std::string& error) {
    std::istringstream in(text);
    YAML::Parser parser(in);
    Builder builder(budget);
    try {
        parser.HandleNextDocument(builder);
    } catch (const LimitReached&) {
        error = kTooLarge;
        return false;
    } catch (const CancelRequested&) {
        error = "Cancelled";
        return false;
    } catch (const BytesLimitReached&) {
        error = expandLimitMessage(budget.bytesMax);
        return false;
    } catch (const std::bad_alloc&) {
        error = "Not enough memory to load the spec";
        return false;
    } catch (const YAML::DeepRecursion&) {
        error = kTooLarge;
        return false;
    } catch (const YAML::Exception& e) {
        error = std::string("Not valid YAML or JSON: ") + e.what();
        return false;
    }
    out = builder.take();
    return true;
}

} // namespace mr::openapi::detail
