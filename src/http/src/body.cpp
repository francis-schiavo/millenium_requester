#include "body.h"

#include "mr/core/model.h"

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace mr::http::detail {

namespace fs = std::filesystem;

namespace {

size_t onRead(char* buffer, size_t size, size_t count, void* user) {
    auto* source = static_cast<std::ifstream*>(user);
    source->read(buffer, static_cast<std::streamsize>(size * count));
    if (source->bad()) {
        return CURL_READFUNC_ABORT;
    }
    return static_cast<size_t>(source->gcount());
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the signature is libcurl's
int onSeek(void* user, curl_off_t offset, int origin) {
    auto* source = static_cast<std::ifstream*>(user);
    source->clear();
    const auto dir = origin == SEEK_SET   ? std::ios::beg
                     : origin == SEEK_CUR ? std::ios::cur
                                          : std::ios::end;
    source->seekg(static_cast<std::streamoff>(offset), dir);
    return source->good() ? CURL_SEEKFUNC_OK : CURL_SEEKFUNC_CANTSEEK;
}

void onFree(void* /*user*/) {}

} // namespace

std::string readFailure(const std::string& path, const std::string& reason,
                        const std::string& what) {
    return "Cannot read " + what + " " + path + ": " + reason;
}

fs::path pathFromUtf8(const std::string& text) { return {std::u8string(text.begin(), text.end())}; }

std::string formEncode(const std::string& text) {
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        const auto b = static_cast<unsigned char>(c);
        const bool plain = (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') ||
                           (b >= '0' && b <= '9') || b == '-' || b == '.' || b == '_' || b == '~';
        if (plain) {
            out += c;
        } else {
            out += '%';
            out += kHex[b >> 4U];
            out += kHex[b & 0x0FU];
        }
    }
    return out;
}

std::string checkReadable(const std::string& path, const std::string& what) {
    if (path.empty()) {
        return readFailure(path, "no file chosen", what);
    }
    const fs::path p = pathFromUtf8(path);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) {
        if (ec) {
            return readFailure(path, ec.message(), what);
        }
        return readFailure(
            path, fs::is_directory(p, ec) ? "it is a directory" : "not a regular file", what);
    }
    errno = 0;
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        return readFailure(path,
                           errno != 0 ? std::error_code(errno, std::generic_category()).message()
                                      : "cannot be opened",
                           what);
    }
    return {};
}

PreparedBody::~PreparedBody() {
    if (mime_ != nullptr) {
        curl_mime_free(mime_);
    }
}

std::unique_ptr<PreparedBody::Source> PreparedBody::open(const std::string& path,
                                                         std::string& error) const {
    error = checkReadable(path);
    if (!error.empty()) {
        return nullptr;
    }
    const fs::path p = pathFromUtf8(path);
    auto source = std::make_unique<Source>();
    source->path = path;
    source->in.open(p, std::ios::binary);
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (!source->in || ec) {
        error = readFailure(path, ec ? ec.message() : "cannot be opened", "file");
        return nullptr;
    }
    source->size = static_cast<curl_off_t>(size);
    return source;
}

std::string PreparedBody::prepare(CURL* easy, const core::Request& request) {
    body_ = request.body;
    std::string error;
    switch (body_.kind) {
    case core::BodyKind::Form:
        for (const auto& field : body_.fields) {
            if (!field.enabled || field.name.empty()) {
                continue;
            }
            if (!form_.empty()) {
                form_ += '&';
            }
            form_ += formEncode(field.name) + '=' + formEncode(field.value);
        }
        break;
    case core::BodyKind::File: {
        auto source = open(body_.filePath, error);
        if (!source) {
            return error;
        }
        sources_.push_back(std::move(source));
        break;
    }
    case core::BodyKind::Multipart: {
        mime_ = curl_mime_init(easy);
        if (mime_ == nullptr) {
            return "Could not build the multipart body";
        }
        for (const auto& field : body_.fields) {
            if (!field.enabled || field.name.empty()) {
                continue;
            }
            curl_mimepart* part = curl_mime_addpart(mime_);
            if (part == nullptr || curl_mime_name(part, field.name.c_str()) != CURLE_OK) {
                return "Could not build the multipart body";
            }
            CURLcode code = CURLE_OK;
            if (field.isFile) {
                auto source = open(field.value, error);
                if (!source) {
                    return error;
                }
                const std::u8string name = pathFromUtf8(field.value).filename().u8string();
                const std::string filename(name.begin(), name.end());
                code = curl_mime_data_cb(part, source->size, onRead, onSeek, onFree, &source->in);
                if (code == CURLE_OK) {
                    code = curl_mime_filename(part, filename.c_str());
                }
                sources_.push_back(std::move(source));
            } else {
                code = curl_mime_data(part, field.value.c_str(), field.value.size());
            }
            if (code == CURLE_OK && !field.contentType.empty()) {
                code = curl_mime_type(part, field.contentType.c_str());
            }
            if (code != CURLE_OK) {
                return std::string("Could not build the multipart body: ") +
                       curl_easy_strerror(code);
            }
        }
        break;
    }
    default:
        break;
    }
    return {};
}

CURLcode PreparedBody::attach(CURL* easy) {
    CURLcode code = CURLE_OK;
    const auto set = [&](CURLoption option, auto value) {
        if (code == CURLE_OK) {
            code = curl_easy_setopt(easy, option, value);
        }
    };
    switch (body_.kind) {
    case core::BodyKind::Form:
        set(CURLOPT_POSTFIELDS, form_.c_str());
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(form_.size()));
        break;
    case core::BodyKind::Multipart:
        set(CURLOPT_MIMEPOST, mime_);
        break;
    case core::BodyKind::File:
        set(CURLOPT_POST, 1L);
        set(CURLOPT_POSTFIELDS, static_cast<const char*>(nullptr));
        set(CURLOPT_POSTFIELDSIZE_LARGE, sources_.front()->size);
        set(CURLOPT_READFUNCTION, onRead);
        set(CURLOPT_READDATA, &sources_.front()->in);
        set(CURLOPT_SEEKFUNCTION, onSeek);
        set(CURLOPT_SEEKDATA, &sources_.front()->in);
        break;
    default:
        break;
    }
    return code;
}

std::string PreparedBody::contentType() const {
    switch (body_.kind) {
    case core::BodyKind::Form:
        return "application/x-www-form-urlencoded";
    case core::BodyKind::File:
        return body_.contentType.empty() ? "application/octet-stream" : body_.contentType;
    default:
        return {};
    }
}

std::string PreparedBody::readError() const {
    for (const auto& source : sources_) {
        if (source->in.bad()) {
            return readFailure(source->path, "read error", "file");
        }
    }
    return {};
}

} // namespace mr::http::detail
