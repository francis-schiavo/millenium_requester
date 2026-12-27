#include "ascii.h"
#include "spec_internal.h"
#include "yaml_json.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <mr/openapi/spec.h>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
namespace mr::openapi {
namespace {

namespace fs = std::filesystem;

constexpr int kMaxHops = 64;

/// Path from UTF-8 text on every platform.
fs::path pathFromUtf8(std::string_view text) { return {std::u8string(text.begin(), text.end())}; }

/// UTF-8, `/`-separated text of a path on every platform.
std::string utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return {u8.begin(), u8.end()};
}

/// Concatenation of @p parts.
std::string cat(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const auto part : parts) {
        out.append(part);
    }
    return out;
}

/// A `$ref` split into its file and fragment parts.
struct RefParts {
    std::string file;    ///< empty: the same file
    std::string pointer; ///< without the leading `#`; percent-decoded
};

int hexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string percentDecode(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hexValue(s[i + 1]) >= 0 && hexValue(s[i + 2]) >= 0) {
            out += static_cast<char>(hexValue(s[i + 1]) * 16 + hexValue(s[i + 2]));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

RefParts splitRef(const std::string& ref) {
    RefParts parts;
    const auto hash = ref.find('#');
    parts.file = ref.substr(0, hash);
    if (hash != std::string::npos) {
        parts.pointer = percentDecode(std::string_view(ref).substr(hash + 1));
    }
    return parts;
}

/// True for `scheme:...` with a scheme of two or more characters (a single letter is a drive).
bool isUrl(const std::string& file) {
    if (file.starts_with("//")) {
        return true;
    }
    const auto colon = file.find(':');
    if (colon == std::string::npos || colon < 2) {
        return false;
    }
    if (std::isalpha(static_cast<unsigned char>(file[0])) == 0) {
        return false;
    }
    return std::all_of(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(colon), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '+' || c == '-' || c == '.';
    });
}

bool startsWithDotDot(const fs::path& rel) { return !rel.empty() && *rel.begin() == ".."; }

/// @p key lower-cased (ASCII) on Windows, where `A.yaml` and `a.yaml` are the same file, so file
/// keys that differ only in case load once; unchanged elsewhere (unless a test sets
/// `detail::foldCaseForTesting`).
std::string foldCase(std::string key) {
#ifdef _WIN32
    const bool fold = true;
#else
    const bool fold = detail::foldCaseForTesting.load(std::memory_order_relaxed);
#endif
    return fold ? detail::lowerAscii(std::move(key)) : key;
}

/// The path (relative to @p folder, `/` separators, as written: case not folded) of @p refFile
/// written in @p fromFile, or nullopt when it is absolute, leaves the spec folder, or passes
/// through a symlink.
std::optional<std::string> safeKey(const fs::path& folder, const std::string& fromFile,
                                   const std::string& refFile) {
    detail::safeKeyCalls.fetch_add(1, std::memory_order_relaxed);
    const fs::path ref = pathFromUtf8(refFile);
    if (ref.empty() || ref.is_absolute() || ref.has_root_name() || ref.has_root_directory()) {
        return std::nullopt;
    }
    const fs::path rel = (pathFromUtf8(fromFile).parent_path() / ref).lexically_normal();
    if (rel.empty() || rel.is_absolute() || rel.has_root_name() || startsWithDotDot(rel) ||
        rel.filename().empty() || rel.filename() == "." || rel.filename() == "..") {
        return std::nullopt;
    }
    std::error_code ec;
    fs::path current = folder;
    for (const auto& part : rel) {
        current /= part;
        const fs::file_status status = fs::symlink_status(current, ec);
        if (ec || status.type() == fs::file_type::not_found) {
            break; // does not exist (reported later as "not found"): nothing below can be a symlink
        }
        if (status.type() == fs::file_type::symlink) {
            return std::nullopt;
        }
    }
    const fs::path canonicalFolder = fs::weakly_canonical(folder, ec);
    if (ec) {
        return std::nullopt;
    }
    const fs::path canonicalTarget = fs::weakly_canonical(folder / rel, ec);
    if (ec) {
        return std::nullopt;
    }
    const fs::path inside = canonicalTarget.lexically_relative(canonicalFolder);
    if (inside.empty() || startsWithDotDot(inside) || inside.is_absolute()) {
        return std::nullopt;
    }
    return utf8(rel);
}

/// The key in `spec.files` for @p refFile written in @p fromFile, or nullopt when `safeKey`
/// refuses it: the one `loadSpec` recorded in `refKeys` when there is one, else from `safeKey`,
/// case-folded (`foldCase`), with a ref back to the main file in another letter case giving the
/// main file's own key. @p written (when given and the key is computed for another file than the
/// main one) receives the path as written. Shared by `loadSpec` and `resolve`, so both give one
/// ref the same key.
std::optional<std::string> fileKey(const Spec& spec, const std::string& fromFile,
                                   const std::string& refFile, std::string* written = nullptr) {
    if (const auto known = spec.refKeys.find({fromFile, refFile}); known != spec.refKeys.end()) {
        return known->second;
    }
    auto rel = safeKey(spec.folder, fromFile, refFile);
    if (!rel) {
        return std::nullopt;
    }
    std::string key = foldCase(*rel);
    if (key == foldCase(spec.mainFile)) {
        return spec.mainFile; // a ref back to the main file, spelled in another case
    }
    if (written != nullptr) {
        *written = std::move(*rel);
    }
    return key;
}

/// True for a short decimal array index without a leading zero.
bool allDigitsNoLead(const std::string& token) {
    return !token.empty() && token.size() < 10 && (token == "0" || token[0] != '0') &&
           std::ranges::all_of(token, [](char c) { return c >= '0' && c <= '9'; });
}

/// The node @p pointer (RFC 6901, already percent-decoded) names inside @p root, or nullptr.
const Json* followPointer(const Json& root, const std::string& pointer) {
    if (pointer.empty()) {
        return &root;
    }
    if (pointer[0] != '/') {
        return nullptr;
    }
    const Json* node = &root;
    std::size_t start = 1;
    while (start <= pointer.size()) {
        std::size_t end = pointer.find('/', start);
        if (end == std::string::npos) {
            end = pointer.size();
        }
        std::string token = pointer.substr(start, end - start);
        for (std::size_t at = 0; (at = token.find('~', at)) != std::string::npos; ++at) {
            if (at + 1 < token.size() && token[at + 1] == '1') {
                token.replace(at, 2, "/");
            } else if (at + 1 < token.size() && token[at + 1] == '0') {
                token.replace(at, 2, "~");
            }
        }
        if (node->is_object()) {
            const auto it = node->find(token);
            if (it == node->end()) {
                return nullptr;
            }
            node = &*it;
        } else if (node->is_array() && allDigitsNoLead(token) &&
                   std::stoull(token) < node->size()) {
            node = &(*node)[static_cast<std::size_t>(std::stoull(token))];
        } else {
            return nullptr;
        }
        start = end + 1;
    }
    return node;
}

/// Reads a whole regular file of at most @p maxBytes (never reads more than one byte past it);
/// sets @p tooLarge when it is bigger.
bool readFile(const fs::path& file, std::uintmax_t maxBytes, std::string& out, bool& tooLarge) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        return false;
    }
    const auto size = fs::file_size(file, ec);
    if (ec) {
        return false;
    }
    if (size > maxBytes) {
        tooLarge = true;
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.resize(static_cast<std::size_t>(size) + 1); // one spare byte detects a file that grew
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    if (in.bad()) {
        return false;
    }
    const auto got = static_cast<std::size_t>(in.gcount());
    if (got > size) {
        tooLarge = true;
        return false;
    }
    out.resize(got);
    return true;
}

/// Every string value of a `$ref` member, with the pointer of the member's parent.
void collectRefs(const Json& node, std::string& pointer,
                 std::vector<std::pair<std::string, std::string>>& out) {
    if (node.is_object()) {
        for (const auto& [key, value] : node.items()) {
            if (key == "$ref" && value.is_string()) {
                out.emplace_back(pointer, value.get<std::string>());
            } else if (value.is_structured()) {
                const auto size = pointer.size();
                std::string escaped = key;
                for (std::size_t at = 0; (at = escaped.find('~', at)) != std::string::npos;
                     at += 2) {
                    escaped.replace(at, 1, "~0");
                }
                for (std::size_t at = 0; (at = escaped.find('/', at)) != std::string::npos;
                     at += 2) {
                    escaped.replace(at, 1, "~1");
                }
                pointer += "/" + escaped;
                collectRefs(value, pointer, out);
                pointer.resize(size);
            }
        }
    } else if (node.is_array()) {
        for (std::size_t i = 0; i < node.size(); ++i) {
            if (node[i].is_structured()) {
                const auto size = pointer.size();
                pointer += "/" + std::to_string(i);
                collectRefs(node[i], pointer, out);
                pointer.resize(size);
            }
        }
    }
}

/// Text of the `openapi` value, or empty when it has none.
std::string versionText(const Json& value) {
    if (value.is_string()) {
        return value.get<std::string>();
    }
    if (value.is_number()) {
        return value.dump();
    }
    return {};
}

bool supportedVersion(const std::string& v) {
    for (const char* prefix : {"3.0", "3.1"}) {
        const std::string_view p = prefix;
        if (v.starts_with(p) && (v.size() == p.size() || v[p.size()] == '.')) {
            return true;
        }
    }
    return false;
}

} // namespace

namespace {
bool cancelled(const LoadLimits& limits) {
    return limits.cancel != nullptr && limits.cancel->load(std::memory_order_relaxed);
}

/// The result of a load stopped by `LoadLimits::cancel`.
LoadResult cancelledLoad() {
    LoadResult result;
    result.error = "Cancelled";
    return result;
}

LoadResult loadSpecImpl(const fs::path& file, const LoadLimits& limits) {
    if (cancelled(limits)) {
        return cancelledLoad();
    }
    LoadResult result;
    std::error_code ec;
    const fs::path absolute = fs::absolute(file, ec);
    std::string text;
    bool tooLarge = false;
    if (ec || !readFile(absolute, limits.maxFileBytes, text, tooLarge)) {
        result.error = tooLarge ? "The file is larger than 64 MB" : "The file cannot be read";
        return result;
    }
    std::uintmax_t totalBytes = text.size();
    detail::NodeBudget budget{.used = 0,
                              .max = limits.maxNodes,
                              .bytesUsed = 0,
                              .bytesMax = limits.maxExpandedBytes,
                              .cancel = limits.cancel};
    Json root;
    if (cancelled(limits) || !detail::parseToJson(text, root, budget, result.error)) {
        return cancelled(limits) ? cancelledLoad() : result;
    }
    if (!root.is_object()) {
        result.error = "Not an OpenAPI 3.0 or 3.1 document (no \"openapi\" field)";
        return result;
    }
    if (root.contains("swagger")) {
        result.error = "Swagger 2.0 is not supported; convert the file to OpenAPI 3 first";
        return result;
    }
    if (!root.contains("openapi")) {
        result.error = "Not an OpenAPI 3.0 or 3.1 document (no \"openapi\" field)";
        return result;
    }
    const std::string version = versionText(root["openapi"]);
    if (!supportedVersion(version)) {
        result.error = "OpenAPI " + version + " is not supported (only 3.0 and 3.1)";
        return result;
    }

    Spec spec;
    spec.folder = absolute.parent_path();
    spec.mainFile = utf8(absolute.filename());
    spec.version = version;
    spec.files.emplace(spec.mainFile, std::move(root));

    std::deque<std::string> pending{spec.mainFile};
    std::set<std::string> failed; // files already reported; not read again
    while (!pending.empty()) {
        const std::string current = pending.front();
        pending.pop_front();
        std::vector<std::pair<std::string, std::string>> refs;
        std::string pointer;
        collectRefs(spec.files.find(current)->second, pointer, refs);
        for (const auto& [at, ref] : refs) {
            const RefParts parts = splitRef(ref);
            if (parts.file.empty() || isUrl(parts.file)) {
                continue;
            }
            auto known = spec.refKeys.find({current, parts.file});
            if (known == spec.refKeys.end()) {
                std::string written;
                auto fresh = fileKey(spec, current, parts.file, &written);
                if (fresh && !written.empty() && written != *fresh) {
                    spec.writtenNames.emplace(*fresh, std::move(written));
                }
                known =
                    spec.refKeys.emplace(std::pair{current, parts.file}, std::move(fresh)).first;
            }
            const auto key = known->second;
            if (!key || spec.files.find(*key) != spec.files.end() || failed.count(*key) == 1) {
                continue; // unsafe refs are reported by resolve; loaded files are not reloaded
            }
            if (cancelled(limits)) {
                return cancelledLoad();
            }
            if (spec.files.size() >= limits.maxFiles) {
                result.warnings.push_back(
                    {cat({writtenName(spec, current), "#", at}),
                     cat({"More than ", std::to_string(limits.maxFiles),
                          " files are referenced; the rest are not loaded"})});
                pending.clear();
                break;
            }
            std::string body;
            bool big = false;
            if (totalBytes >= limits.maxTotalBytes) {
                result.warnings.push_back(
                    {cat({writtenName(spec, current), "#", at}),
                     "The spec and its referenced files are larger than 256 MB"});
                pending.clear();
                break;
            }
            // Read under the name the $ref wrote (the key may be case-folded).
            if (!readFile(spec.folder / pathFromUtf8(writtenName(spec, *key)), limits.maxFileBytes,
                          body, big)) {
                if (big) {
                    result.warnings.push_back({cat({writtenName(spec, current), "#", at}),
                                               cat({"\"", writtenName(spec, *key),
                                                    "\": The file is larger than 64 MB"})});
                }
                failed.insert(*key);
                continue; // missing: resolve reports "not found"
            }
            totalBytes += body.size();
            if (totalBytes > limits.maxTotalBytes) {
                result.warnings.push_back(
                    {cat({writtenName(spec, current), "#", at}),
                     "The spec and its referenced files are larger than 256 MB"});
                failed.insert(*key);
                pending.clear();
                break;
            }
            Json parsed;
            std::string error;
            if (!detail::parseToJson(body, parsed, budget, error)) {
                if (cancelled(limits)) {
                    return cancelledLoad();
                }
                result.warnings.push_back({cat({writtenName(spec, current), "#", at}),
                                           cat({"\"", writtenName(spec, *key), "\": ", error})});
                failed.insert(*key);
                if (budget.used > budget.max || budget.bytesUsed > budget.bytesMax) {
                    pending.clear();
                    break;
                }
                continue;
            }
            spec.files.emplace(*key, std::move(parsed));
            pending.push_back(*key);
        }
    }
    if (cancelled(limits)) {
        return cancelledLoad();
    }
    result.spec = std::move(spec);
    return result;
}

} // namespace

LoadResult loadSpec(const fs::path& file, const LoadLimits& limits) {
    try {
        return loadSpecImpl(file, limits);
    } catch (const std::bad_alloc&) {
        LoadResult failed;
        failed.error = "Not enough memory to load the spec";
        return failed;
    } catch (const std::exception& e) {
        LoadResult failed;
        failed.error = std::string("The spec could not be loaded: ") + e.what();
        return failed;
    }
}

const std::string& writtenName(const Spec& spec, const std::string& key) {
    const auto it = spec.writtenNames.find(key);
    return it == spec.writtenNames.end() ? key : it->second;
}

Resolved resolve(const Spec& spec, const Json& node, const std::string& file,
                 std::vector<Problem>& warnings) {
    const Json* current = &node;
    std::string currentFile = file;
    std::set<const Json*> seen;
    for (int hop = 0; hop <= kMaxHops; ++hop) {
        if (!current->is_object()) {
            return {.node = current, .file = currentFile};
        }
        const auto refIt = current->find("$ref");
        if (refIt == current->end() || !refIt->is_string()) {
            return {.node = current, .file = currentFile};
        }
        const std::string ref = refIt->get<std::string>();
        auto fail = [&](const std::string& message) {
            warnings.push_back({writtenName(spec, currentFile), message});
            return Resolved{.node = nullptr, .file = {}};
        };
        if (!seen.insert(current).second || hop == kMaxHops) {
            return fail("$ref \"" + ref + "\" is part of a cycle");
        }
        const RefParts parts = splitRef(ref);
        if (isUrl(parts.file)) {
            return fail("$ref \"" + ref + "\" is a URL; only local files are followed");
        }
        std::string targetFile = currentFile;
        if (!parts.file.empty()) {
            const auto key = fileKey(spec, currentFile, parts.file);
            if (!key) {
                return fail("$ref \"" + ref +
                            "\" points outside the folder of the spec; not followed");
            }
            targetFile = *key;
        }
        const auto fileIt = spec.files.find(targetFile);
        if (fileIt == spec.files.end()) {
            return fail("$ref \"" + ref + "\" not found");
        }
        const Json* target = &fileIt->second;
        if (!parts.pointer.empty()) {
            target = followPointer(*target, parts.pointer);
            if (target == nullptr) {
                return fail(cat({"$ref \"", ref, "\" not found"}));
            }
        }
        current = target;
        currentFile = targetFile;
    }
    return {.node = nullptr, .file = {}}; // unreachable: the loop ends in fail()
}

} // namespace mr::openapi
