#include <fstream>
#include <iterator>
#include <mr/storage/app_data.h>
#include <mr/storage/format.h>
#include <mr/storage/store.h>
#include <system_error>

namespace mr::storage {
namespace {

namespace fs = std::filesystem;

/// UTF-8 text of a path on every platform.
std::string utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return {u8.begin(), u8.end()};
}

bool readText(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

bool fileExists(const fs::path& file) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(file, ec));
}

} // namespace

core::Globals loadGlobals(const fs::path& file, std::string& error) {
    error.clear();
    if (!fileExists(file)) {
        return {};
    }
    std::string text;
    if (!readText(file, text)) {
        error = "Cannot read " + utf8(file);
        return {};
    }
    auto parsed = parseGlobalsYaml(text);
    if (!parsed.value) {
        error = utf8(file) + ": " + parsed.error;
        return {};
    }
    return std::move(*parsed.value);
}

bool saveGlobals(const fs::path& file, const core::Globals& globals, std::string& error) {
    error.clear();
    const auto contents = writeGlobalsYaml(globals);
    if (fileExists(file)) {
        std::string text;
        if (!readText(file, text)) {
            error = "Not saved: " + utf8(file) + " could not be read";
            return false;
        }
        const auto parsed = parseGlobalsYaml(text);
        if (!parsed.value) {
            error = "Not saved: " + utf8(file) + " cannot be read (" + parsed.error + ")";
            return false;
        }
        if (text == contents || writeGlobalsYaml(*parsed.value) == contents) {
            return true;
        }
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) {
        error = "Cannot create " + utf8(file.parent_path()) + ": " + ec.message();
        return false;
    }
    return writeFileAtomically(file, contents, error);
}

} // namespace mr::storage
