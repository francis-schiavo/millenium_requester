#include "mr/storage/archive.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <miniz.h>
#include <mr/core/collection.h>
#include <mr/storage/redact.h>
#include <mr/storage/store.h>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mr::storage {
namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return {u8.begin(), u8.end()};
}

bool readAll(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

/// Ends a miniz writer in every path out of `writeZip`.
struct ZipWriter {
    mz_zip_archive zip{};
    bool open = false;
    ZipWriter() = default;
    ZipWriter(const ZipWriter&) = delete;
    ZipWriter& operator=(const ZipWriter&) = delete;
    ZipWriter(ZipWriter&&) = delete;
    ZipWriter& operator=(ZipWriter&&) = delete;
    ~ZipWriter() {
        if (open) {
            mz_zip_writer_end(&zip);
        }
    }
};

} // namespace

bool writeZip(const fs::path& sourceDir, const fs::path& zipFile, const std::string& topFolder,
              std::string& error) {
    error.clear();
    std::error_code ec;
    std::vector<fs::path> dirs;
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(sourceDir, ec), end; !ec && it != end;
         it.increment(ec)) {
        const fs::file_status st = it->symlink_status(ec);
        if (ec) {
            break;
        }
        const fs::path rel = it->path().lexically_relative(sourceDir);
        if (fs::is_directory(st)) {
            dirs.push_back(rel);
        } else if (fs::is_regular_file(st)) {
            files.push_back(rel);
        }
    }
    if (ec) {
        error = "Could not read " + utf8(sourceDir) + ": " + ec.message();
        return false;
    }
    struct Entry {
        std::string name;
        fs::path rel;
        bool dir;
    };
    std::vector<Entry> entries;
    entries.reserve(dirs.size() + files.size());
    for (const fs::path& d : dirs) {
        entries.push_back({topFolder + "/" + utf8(d) + "/", d, true});
    }
    for (const fs::path& f : files) {
        entries.push_back({topFolder + "/" + utf8(f), f, false});
    }
    std::ranges::sort(entries, {}, &Entry::name);

    ZipWriter w;
    if (mz_zip_writer_init_heap(&w.zip, 0, 0) == 0) {
        error = "Could not start the zip";
        return false;
    }
    w.open = true;
    for (const Entry& e : entries) {
        std::string bytes;
        if (!e.dir && !readAll(sourceDir / e.rel, bytes)) {
            error = "Could not read " + utf8(e.rel);
            return false;
        }
        if (mz_zip_writer_add_mem(&w.zip, e.name.c_str(), bytes.data(), bytes.size(),
                                  e.dir ? MZ_NO_COMPRESSION : MZ_DEFAULT_COMPRESSION) == 0) {
            error = "Could not add " + utf8(e.rel) + " to the zip";
            return false;
        }
    }
    void* buffer = nullptr;
    std::size_t size = 0;
    if (mz_zip_writer_finalize_heap_archive(&w.zip, &buffer, &size) == 0) {
        error = "Could not finish the zip";
        return false;
    }
    const std::string_view data(static_cast<const char*>(buffer), size);
    const bool ok = writeFileAtomically(zipFile, data, error);
    mz_free(buffer);
    if (!ok && error.empty()) {
        error = "Could not write " + utf8(zipFile);
    }
    return ok;
}

std::string zipSlug(const core::Collection& c, const core::ItemPath& folder) {
    if (!folder.empty()) {
        return folder.back();
    }
    std::string slug = core::slugify(c.name);
    return slug.empty() ? "collection" : slug;
}

bool exportCollectionZip(const core::Collection& c, const core::ItemPath& folder,
                         const fs::path& zipFile, std::string& error) {
    error.clear();
    core::Collection copy = c;
    if (!folder.empty()) {
        const core::Folder* f = core::findFolder(c, folder);
        if (f == nullptr) {
            error = "The folder no longer exists";
            return false;
        }
        copy.name = f->name;
        copy.root.folders = {*f};
        copy.root.requests.clear();
        copy.root.order = {f->slug};
    }
    redactCollectionCredentials(copy);
    const std::string slug = zipSlug(c, folder);

    std::error_code ec;
    const fs::path temp = fs::temp_directory_path(ec);
    if (ec) {
        error = "No temporary folder: " + ec.message();
        return false;
    }
    std::random_device rd;
    fs::path work;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const fs::path candidate = temp / ("mr-zip-" + std::to_string(rd()));
        if (fs::create_directory(candidate, ec) && !ec) {
            // The system temp folder may be shared: only the owner may look inside.
            fs::permissions(candidate, fs::perms::owner_all, ec);
            work = candidate;
            break;
        }
    }
    if (work.empty()) {
        error = "Could not create a temporary folder in " + utf8(temp);
        return false;
    }
    const fs::path dir = work / fs::path(std::u8string(slug.begin(), slug.end()));
    bool ok = false;
    if (const SaveResult r = writeNewCollection(dir, copy); !r.ok) {
        error = r.error;
    } else {
        ok = writeZip(dir, zipFile, slug, error);
    }
    fs::remove_all(work, ec);
    return ok;
}

} // namespace mr::storage
