#include "examples_internal.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <mr/openapi/examples.h>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mr::openapi {
namespace detail {

/// `type` of schema @p s: the string, the first non-`"null"` entry of a type array, `"null"` for
/// `type: ["null"]`, `""` for `type: []`; without `type`, `"object"` when it has `properties`,
/// `"array"` when it has `items`, else `""`.
std::string typeOf(const Json& s) {
    const auto it = s.find("type");
    if (it != s.end()) {
        if (it->is_string()) {
            return it->get<std::string>();
        }
        if (it->is_array()) {
            for (const Json& t : *it) {
                if (t.is_string() && t.get<std::string>() != "null") {
                    return t.get<std::string>();
                }
            }
            return it->empty() ? std::string() : std::string("null");
        }
    }
    if (s.contains("properties")) {
        return "object";
    }
    if (s.contains("items")) {
        return "array";
    }
    return {};
}

} // namespace detail
namespace {

/// Most nested composition steps (`$ref`, `allOf`, `oneOf`, `anyOf`) between two structural levels;
/// together with `maxDepth` this bounds the stack.
constexpr int kMaxChain = 32;

std::string withCommas(std::size_t n) {
    const std::string digits = std::to_string(n);
    std::string out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i != 0 && (digits.size() - i) % 3 == 0) {
            out.push_back(',');
        }
        out.push_back(digits[i]);
    }
    return out;
}

/// Appends a member to an object without the linear duplicate scan of `operator[]`.
void append(Json& object, std::string key, Json value) {
    object.get_ref<Json::object_t&>().emplace_back(std::move(key), std::move(value));
}

/// Position in the recursion: structural depth and composition steps since the last level.
struct Pos {
    int depth;
    int chain;
};

class Generator {
  public:
    Generator(const Spec& spec, std::vector<Problem>& warnings, const ExampleLimits& limits)
        : spec_(spec), warnings_(warnings), limits_(limits) {}

    Json schema(const Json& node, const std::string& file, int depth, int chain) {
        current_ = &node;
        currentFile_ = file;
        if (const std::size_t hook =
                detail::throwBadAllocOnSchemaCall.load(std::memory_order_relaxed);
            hook != 0 && ++schemaCalls_ == hook) {
            throw std::bad_alloc();
        }
        if (!countValue(file)) {
            return nullptr;
        }
        if (depth >= limits_.maxDepth || chain > kMaxChain) {
            return nullptr;
        }
        const Resolved resolved = resolve(spec_, node, file, warnings_);
        if (resolved.node == nullptr) {
            return nullptr;
        }
        const Json& s = *resolved.node;
        const bool viaRef = resolved.node != &node;
        if (viaRef && std::ranges::find(path_, resolved.node) != path_.end()) {
            return nullptr;
        }
        if (viaRef) {
            path_.push_back(resolved.node);
        }
        Json out = body(s, resolved.file, depth, chain);
        if (viaRef) {
            path_.pop_back();
        }
        return out;
    }

    Json media(const Json& mediaType, const std::string& file) {
        current_ = &mediaType;
        currentFile_ = file;
        const Resolved resolved = resolve(spec_, mediaType, file, warnings_);
        if (resolved.node == nullptr || !resolved.node->is_object()) {
            return nullptr;
        }
        const Json& m = *resolved.node;
        if (const auto it = m.find("example"); it != m.end()) {
            return copy(*it, resolved.file);
        }
        if (const auto it = m.find("examples"); it != m.end() && it->is_object() && !it->empty()) {
            const Resolved ex = resolve(spec_, *it->begin(), resolved.file, warnings_);
            if (ex.node != nullptr && ex.node->is_object()) {
                if (const auto v = ex.node->find("value"); v != ex.node->end()) {
                    return copy(*v, ex.file);
                }
            }
        }
        if (const auto it = m.find("schema"); it != m.end()) {
            return schema(*it, resolved.file, 0, 0);
        }
        return nullptr;
    }

  private:
    void reportCut(const std::string& file) {
        if (!cutReported_) {
            cutReported_ = true;
            warnings_.push_back(
                {file, "Example cut short at " + withCommas(limits_.maxValues) + " values"});
        }
    }

    bool countValue(const std::string& file) {
        if (values_ >= limits_.maxValues) {
            reportCut(file);
            return false;
        }
        ++values_;
        return true;
    }

    /// Number of JSON values in @p v, counting stops once it exceeds @p cap.
    static std::size_t sizeOf(const Json& v, std::size_t cap) {
        std::size_t n = 1;
        if (v.is_structured()) {
            for (const Json& child : v) {
                if (n > cap) {
                    break;
                }
                n += sizeOf(child, cap - std::min(cap, n));
            }
        }
        return n;
    }

    /// Copies a value taken from the spec, charging its size to the budget; null when it does not
    /// fit.
    Json copy(const Json& v, const std::string& file) {
        const std::size_t remaining = limits_.maxValues - std::min(limits_.maxValues, values_);
        const std::size_t n = sizeOf(v, remaining);
        if (n > remaining) {
            values_ = limits_.maxValues;
            reportCut(file);
            return nullptr;
        }
        values_ += n;
        return v;
    }

    static Json stringFor(const Json& s) {
        std::string format;
        if (const auto it = s.find("format"); it != s.end() && it->is_string()) {
            format = it->get<std::string>();
        }
        if (format == "date-time") {
            return "2024-01-01T00:00:00Z";
        }
        if (format == "date") {
            return "2024-01-01";
        }
        if (format == "uuid") {
            return "00000000-0000-0000-0000-000000000000";
        }
        if (format == "email") {
            return "user@example.com";
        }
        if (format == "uri" || format == "url") {
            return "https://example.com";
        }
        if (format == "binary" || format == "byte") {
            return "";
        }
        return "string";
    }

    Json objectFor(const Json& s, const std::string& file, Pos pos) {
        Json out = Json::object();
        const auto props = s.find("properties");
        if (props == s.end() || !props->is_object()) {
            return out;
        }
        for (const auto& [key, value] : props->items()) {
            if (values_ >= limits_.maxValues) {
                countValue(file); // reports the cut once
                break;
            }
            append(out, key, schema(value, file, pos.depth + 1, 0));
        }
        return out;
    }

    Json allOf(const Json& s, const std::string& file, Pos pos) {
        const Json& members = s.at("allOf");
        Json merged = Json::object();
        bool haveObject = false;
        Json firstOther;
        bool haveOther = false;
        std::unordered_map<std::string, std::size_t> index;
        auto take = [&](Json value) {
            if (value.is_object()) {
                haveObject = true;
                auto& target = merged.get_ref<Json::object_t&>();
                for (auto& [key, v] : value.get_ref<Json::object_t&>()) {
                    const auto [pos2, inserted] = index.try_emplace(key, target.size());
                    if (inserted) {
                        target.emplace_back(key, std::move(v));
                    } else {
                        (target.begin() + static_cast<std::ptrdiff_t>(pos2->second))->second =
                            std::move(v);
                    }
                }
            } else if (!haveOther && !value.is_null()) {
                haveOther = true;
                firstOther = std::move(value);
            }
        };
        for (const Json& member : members) {
            take(schema(member, file, pos.depth, pos.chain + 1));
        }
        if (s.contains("properties")) {
            take(objectFor(s, file, pos));
        }
        if (haveObject) {
            return merged;
        }
        return haveOther ? firstOther : Json(nullptr);
    }

    Json body(const Json& s, const std::string& file, int depth, int chain) {
        if (!s.is_object()) {
            return nullptr;
        }
        if (const auto it = s.find("example"); it != s.end()) {
            return copy(*it, file);
        }
        if (const auto it = s.find("examples"); it != s.end() && it->is_array() && !it->empty()) {
            return copy(it->front(), file);
        }
        if (const auto it = s.find("default"); it != s.end()) {
            return copy(*it, file);
        }
        if (const auto it = s.find("const"); it != s.end()) {
            return copy(*it, file);
        }
        if (const auto it = s.find("enum"); it != s.end() && it->is_array() && !it->empty()) {
            return copy(it->front(), file);
        }
        if (const auto it = s.find("allOf"); it != s.end() && it->is_array()) {
            return allOf(s, file, {.depth = depth, .chain = chain});
        }
        for (const char* key : {"oneOf", "anyOf"}) {
            if (const auto it = s.find(key); it != s.end() && it->is_array() && !it->empty()) {
                return schema(it->front(), file, depth, chain + 1);
            }
        }
        const std::string type = detail::typeOf(s);
        if (type == "object") {
            return objectFor(s, file, {.depth = depth, .chain = chain});
        }
        if (type == "array") {
            Json out = Json::array();
            if (const auto it = s.find("items"); it != s.end()) {
                out.push_back(schema(*it, file, depth + 1, 0));
            }
            return out;
        }
        if (type == "string") {
            return stringFor(s);
        }
        if (type == "integer" || type == "number") {
            return 0;
        }
        if (type == "boolean") {
            return true;
        }
        return nullptr;
    }

  public:
    /// `<file>#<JSON pointer>` of the schema being generated (the last one entered), or just the
    /// file when it cannot be located. Walks the file's tree, so call it only on a failure path.
    [[nodiscard]] std::string where() const {
        if (detail::throwBadAllocInWhere.load(std::memory_order_relaxed)) {
            throw std::bad_alloc();
        }
        std::string pointer;
        if (current_ != nullptr) {
            if (const auto it = spec_.files.find(currentFile_);
                it != spec_.files.end() && pointerOf(it->second, current_, pointer)) {
                return currentFile_ + "#" + pointer;
            }
        }
        return currentFile_;
    }

    /// File of the schema being generated (the fallback `where`).
    [[nodiscard]] const std::string& file() const { return currentFile_; }

  private:
    static bool pointerOf(const Json& node, const Json* target, std::string& pointer) {
        if (&node == target) {
            return true;
        }
        if (!node.is_structured()) {
            return false;
        }
        const std::size_t size = pointer.size();
        std::size_t index = 0;
        for (auto it = node.begin(); it != node.end(); ++it, ++index) {
            pointer += '/';
            if (node.is_object()) {
                for (const char ch : it.key()) {
                    pointer += ch == '~' ? "~0" : ch == '/' ? "~1" : std::string(1, ch);
                }
            } else {
                pointer += std::to_string(index);
            }
            if (pointerOf(*it, target, pointer)) {
                return true;
            }
            pointer.resize(size);
        }
        return false;
    }

    const Json* current_ = nullptr;
    std::string currentFile_;
    std::size_t schemaCalls_ = 0;
    const Spec& spec_;
    std::vector<Problem>& warnings_;
    ExampleLimits limits_;
    std::size_t values_ = 0;
    bool cutReported_ = false;
    std::vector<const Json*> path_;
};

} // namespace

namespace {

/// Removes repeated (where, message) entries added to @p warnings from index @p from on, keeping
/// the order of first appearance.
void dedupe(std::vector<Problem>& warnings, std::size_t from) {
    std::unordered_set<std::string> seen;
    std::vector<Problem> kept;
    for (std::size_t i = from; i < warnings.size(); ++i) {
        std::string id = warnings[i].where;
        id.push_back('\0');
        id += warnings[i].message;
        if (seen.insert(std::move(id)).second) {
            kept.push_back(std::move(warnings[i]));
        }
    }
    warnings.resize(from);
    warnings.insert(warnings.end(), std::make_move_iterator(kept.begin()),
                    std::make_move_iterator(kept.end()));
}

template <typename Fn>
Json guarded(std::vector<Problem>& warnings, const Generator& generator, Fn&& fn) {
    const std::size_t from = warnings.size();
    Json out;
    try {
        out = fn();
    } catch (const std::bad_alloc&) {
        out = nullptr;
        // Locating the schema allocates too: if that fails, name the file; if even that fails,
        // leave `where` empty. Nothing escapes from this handler.
        std::string where;
        try {
            where = generator.where();
        } catch (...) {
            try {
                where = generator.file();
            } catch (...) {
                where.clear();
            }
        }
        try {
            warnings.push_back({std::move(where), "Example cut short: not enough memory"});
        } catch (...) { // NOLINT(bugprone-empty-catch): no memory for the warning itself; the
                        // example is dropped anyway
        }
    }
    dedupe(warnings, from);
    return out;
}

} // namespace

Json exampleForMedia(const Spec& spec, const Json& mediaType, const std::string& file,
                     std::vector<Problem>& warnings, const ExampleLimits& limits) {
    Generator generator(spec, warnings, limits);
    return guarded(warnings, generator, [&] { return generator.media(mediaType, file); });
}

Json exampleForSchema(const Spec& spec, const Json& schema, const std::string& file,
                      std::vector<Problem>& warnings, const ExampleLimits& limits) {
    Generator generator(spec, warnings, limits);
    return guarded(warnings, generator, [&] { return generator.schema(schema, file, 0, 0); });
}

} // namespace mr::openapi
