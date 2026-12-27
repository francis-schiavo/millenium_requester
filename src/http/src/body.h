/// @file
/// Internal: builds the request body for libcurl (form, multipart, file) and checks the files a
/// request names before anything is sent.
#pragma once

#include "mr/core/model.h"

#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace mr::http::detail {

/// The path whose UTF-8 spelling is `text` (never goes through the ANSI code page on Windows).
std::filesystem::path pathFromUtf8(const std::string& text);

/// Percent-encodes `text` for `application/x-www-form-urlencoded` (space becomes `%20`).
std::string formEncode(const std::string& text);

/// "Cannot read <what> <path>: <reason>", the message of every file that cannot be read.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): path, then reason, then the word
std::string readFailure(const std::string& path, const std::string& reason,
                        const std::string& what = "file");

/// Checks that `path` names a readable regular file. Returns an empty string when it does, else
/// "Cannot read file <path>: <reason>" (`what` replaces the word "file", e.g. "client
/// certificate").
std::string checkReadable(const std::string& path, const std::string& what = "file");

/// A body prepared for one transfer: files are opened and validated when `prepare` runs, so a
/// failure is reported before anything reaches the network. Must outlive the transfer and be
/// destroyed before the easy handle it was attached to.
class PreparedBody {
  public:
    PreparedBody() = default;
    ~PreparedBody();
    PreparedBody(const PreparedBody&) = delete;
    PreparedBody& operator=(const PreparedBody&) = delete;
    PreparedBody(PreparedBody&&) = delete;
    PreparedBody& operator=(PreparedBody&&) = delete;

    /// Builds the body of `request` for `easy`. Returns an empty string on success, else the
    /// error message (a file that cannot be read). Only Form, Multipart and File bodies need it.
    std::string prepare(CURL* easy, const core::Request& request);

    /// Sets the libcurl options that send the prepared body.
    CURLcode attach(CURL* easy);

    /// The content type to send when the user gave no header: empty for Multipart (libcurl adds
    /// the boundary itself).
    [[nodiscard]] std::string contentType() const;

    /// The message of a read failure that aborted the transfer, empty when there was none.
    [[nodiscard]] std::string readError() const;

  private:
    /// One open file streamed to libcurl.
    struct Source {
        std::ifstream in;
        curl_off_t size = 0;
        std::string path;
    };

    std::unique_ptr<Source> open(const std::string& path, std::string& error) const;

    core::Body body_;
    std::string form_;
    curl_mime* mime_ = nullptr;
    std::vector<std::unique_ptr<Source>> sources_;
};

} // namespace mr::http::detail
