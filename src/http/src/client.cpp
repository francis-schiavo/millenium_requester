#include "mr/http/client.h"

#include "body.h"
#include "client_seam.h"
#include "cookies.h"
#include "http_version.h"
#include "mr/core/model.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <curl/curl.h>
#include <fstream>  // IWYU pragma: keep (used under _WIN32) (MR_HTTP_CERT_BLOBS)
#include <ios>      // IWYU pragma: keep (used under _WIN32) (MR_HTTP_CERT_BLOBS)
#include <iterator> // IWYU pragma: keep (used under _WIN32) (MR_HTTP_CERT_BLOBS)
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#if defined(_WIN32) && LIBCURL_VERSION_NUM >= 0x074700
/// Client certificate and key go to libcurl as blobs (`CURLOPT_SSLCERT_BLOB`, 7.71.0+).
#define MR_HTTP_CERT_BLOBS 1
#endif

namespace mr::http {

namespace detail {
std::atomic<void (*)()> sizeCapHookForTest{nullptr};
} // namespace detail

namespace {

struct EasyDeleter {
    void operator()(CURL* h) const noexcept { curl_easy_cleanup(h); }
};
struct ListDeleter {
    void operator()(curl_slist* l) const noexcept { curl_slist_free_all(l); }
};
struct UrlDeleter {
    void operator()(CURLU* u) const noexcept { curl_url_cleanup(u); }
};
struct CurlStringDeleter {
    void operator()(char* s) const noexcept { curl_free(s); }
};

/// State written by libcurl callbacks during one transfer.
struct Transfer {
    const CancelToken* cancel = nullptr;
    std::string body;
    std::size_t maxBody = 0;
    bool truncated = false;
    std::string reason;
    std::vector<core::Header> headers;
};

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
        s.remove_suffix(1);
    }
    return s;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) ==
               std::tolower(static_cast<unsigned char>(y));
    });
}

size_t onBody(char* data, size_t size, size_t count, void* user) {
    auto* t = static_cast<Transfer*>(user);
    const std::size_t length = size * count;
    const std::size_t room = t->maxBody > t->body.size() ? t->maxBody - t->body.size() : 0;
    if (length > room) {
        t->body.append(data, room);
        t->truncated = true;
        if (auto* hook = detail::sizeCapHookForTest.load()) {
            hook();
        }
        return 0; // makes libcurl stop the transfer with CURLE_WRITE_ERROR
    }
    t->body.append(data, length);
    return length;
}

size_t onHeader(char* data, size_t size, size_t count, void* user) {
    auto* t = static_cast<Transfer*>(user);
    const std::string_view line = trim(std::string_view(data, size * count));
    if (line.starts_with("HTTP/")) {
        // A new status line (redirect hop, 100-continue): keep only the final response.
        t->headers.clear();
        t->reason.clear();
        const auto firstSpace = line.find(' ');
        if (firstSpace != std::string_view::npos) {
            const auto secondSpace = line.find(' ', firstSpace + 1);
            if (secondSpace != std::string_view::npos) {
                t->reason = std::string(trim(line.substr(secondSpace + 1)));
            }
        }
    } else if (const auto colon = line.find(':'); colon != std::string_view::npos && colon > 0) {
        t->headers.push_back({std::string(trim(line.substr(0, colon))),
                              std::string(trim(line.substr(colon + 1))), true});
    }
    return size * count;
}

int onProgress(void* user, curl_off_t /*dlTotal*/, curl_off_t /*dlNow*/, curl_off_t /*ulTotal*/,
               curl_off_t /*ulNow*/) {
    const auto* t = static_cast<Transfer*>(user);
    return t->cancel->isCancelled() ? 1 : 0;
}

void initCurlOnce() {
    static std::once_flag flag;
    std::call_once(flag, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

/// True when `url` starts with `scheme://` (RFC 3986 scheme syntax), not merely contains "://".
bool hasScheme(const std::string& url) {
    if (url.empty() || std::isalpha(static_cast<unsigned char>(url[0])) == 0) {
        return false;
    }
    std::size_t i = 1;
    while (i < url.size() && (std::isalnum(static_cast<unsigned char>(url[i])) != 0 ||
                              url[i] == '+' || url[i] == '.' || url[i] == '-')) {
        ++i;
    }
    return url.compare(i, 3, "://") == 0;
}

std::string withScheme(const std::string& url) {
    const auto trimmed = std::string(trim(url));
    return hasScheme(trimmed) ? trimmed : "http://" + trimmed;
}

/// "host:port" of `url` for error messages, falling back to the URL itself.
std::string hostOf(const std::string& url) {
    const std::unique_ptr<CURLU, UrlDeleter> u(curl_url());
    if (!u ||
        curl_url_set(u.get(), CURLUPART_URL, url.c_str(), CURLU_DEFAULT_SCHEME) != CURLUE_OK) {
        return url;
    }
    char* host = nullptr;
    char* port = nullptr;
    curl_url_get(u.get(), CURLUPART_HOST, &host, 0);
    curl_url_get(u.get(), CURLUPART_PORT, &port, CURLU_DEFAULT_PORT);
    const std::unique_ptr<char, CurlStringDeleter> hostGuard(host);
    const std::unique_ptr<char, CurlStringDeleter> portGuard(port);
    if (host == nullptr) {
        return url;
    }
    return port != nullptr ? std::string(host) + ":" + port : std::string(host);
}

ErrorKind classify(CURLcode code) {
    switch (code) {
    case CURLE_OK:
        return ErrorKind::None;
    case CURLE_ABORTED_BY_CALLBACK:
        return ErrorKind::Cancelled;
    case CURLE_OPERATION_TIMEDOUT:
        return ErrorKind::Timeout;
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_RESOLVE_PROXY:
        return ErrorKind::Resolve;
    case CURLE_COULDNT_CONNECT:
        return ErrorKind::Connect;
    case CURLE_URL_MALFORMAT:
    case CURLE_UNSUPPORTED_PROTOCOL:
    case CURLE_BAD_FUNCTION_ARGUMENT:
        return ErrorKind::InvalidUrl;
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_CIPHER:
    case CURLE_SSL_ISSUER_ERROR:
        return ErrorKind::Tls;
    default:
        return ErrorKind::Other;
    }
}

std::string describe(ErrorKind kind, CURLcode code, const std::string& host, const char* detail) {
    std::string curlText =
        (detail != nullptr && *detail != '\0') ? detail : curl_easy_strerror(code);
    switch (kind) {
    case ErrorKind::Cancelled:
        return std::string(kCancelledMessage);
    case ErrorKind::Timeout:
        return "Request to " + host + " timed out: " + curlText;
    case ErrorKind::Resolve:
        return "Could not resolve host " + host + ": " + curlText;
    case ErrorKind::Connect:
        return "Could not connect to " + host + ": " + curlText;
    case ErrorKind::Tls:
        return "TLS error talking to " + host + ": " + curlText;
    case ErrorKind::InvalidUrl:
        if (code == CURLE_UNSUPPORTED_PROTOCOL) {
            return "Only http:// and https:// URLs are supported";
        }
        return "Invalid URL: " + curlText;
    default:
        if (code == CURLE_TOO_MANY_REDIRECTS) {
            return "Too many redirects: " + curlText;
        }
        return curlText;
    }
}

/// Upper-cases the standard methods; custom methods are sent as typed.
std::string normalizeMethod(const std::string& method) {
    static constexpr std::array<std::string_view, 9> kStandard = {
        "GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS", "TRACE", "CONNECT"};
    for (const auto name : kStandard) {
        if (equalsIgnoreCase(method, name)) {
            return std::string(name);
        }
    }
    return method;
}

std::string versionName(long v) {
    switch (v) {
    case CURL_HTTP_VERSION_1_0:
        return "HTTP/1.0";
    case CURL_HTTP_VERSION_1_1:
        return "HTTP/1.1";
    case CURL_HTTP_VERSION_2_0:
        return "HTTP/2";
    case CURL_HTTP_VERSION_3:
        return "HTTP/3";
    default:
        return {};
    }
}

/// Applies `curl_easy_setopt` calls and remembers the first failure.
class Options {
  public:
    explicit Options(CURL* handle) : handle_(handle) {}

    /// Sets `option`; after the first failure later calls are skipped.
    template <typename T> void set(CURLoption option, T value) {
        if (status_ == CURLE_OK) {
            status_ = curl_easy_setopt(handle_, option, value);
        }
    }

    /// The first failure, or `CURLE_OK`.
    [[nodiscard]] CURLcode status() const noexcept { return status_; }

  private:
    CURL* handle_;
    CURLcode status_ = CURLE_OK;
};

bool hasHeader(const core::Request& request, std::string_view name) {
    return std::ranges::any_of(request.headers, [&](const core::Header& h) {
        return h.enabled && equalsIgnoreCase(h.name, name);
    });
}
std::chrono::microseconds timeInfo(CURL* h, CURLINFO info) {
    curl_off_t v = 0;
    curl_easy_getinfo(h, info, &v);
    return std::chrono::microseconds(v);
}

core::Timings readTimings(CURL* h) {
    const auto lookup = timeInfo(h, CURLINFO_NAMELOOKUP_TIME_T);
    const auto connect = timeInfo(h, CURLINFO_CONNECT_TIME_T);
    const auto appConnect = timeInfo(h, CURLINFO_APPCONNECT_TIME_T);
    core::Timings t;
    t.dns = lookup;
    t.connect = std::max(connect - lookup, std::chrono::microseconds{0});
    t.tls = appConnect > connect ? appConnect - connect : std::chrono::microseconds{0};
    t.firstByte = timeInfo(h, CURLINFO_STARTTRANSFER_TIME_T);
    t.total = timeInfo(h, CURLINFO_TOTAL_TIME_T);
    return t;
}

/// Runs the transfer on the multi interface so cancellation is noticed within ~20 ms
/// (`curl_easy_perform` only checks progress about once per second while idle).
CURLcode perform(CURL* easy, const CancelToken& cancel) {
    struct MultiDeleter {
        void operator()(CURLM* m) const noexcept { curl_multi_cleanup(m); }
    };
    const std::unique_ptr<CURLM, MultiDeleter> multi(curl_multi_init());
    if (!multi || curl_multi_add_handle(multi.get(), easy) != CURLM_OK) {
        return CURLE_FAILED_INIT;
    }
    CURLcode result = CURLE_OK;
    int running = 1;
    while (running > 0) {
        if (cancel.isCancelled()) {
            result = CURLE_ABORTED_BY_CALLBACK;
            break;
        }
        if (curl_multi_perform(multi.get(), &running) != CURLM_OK) {
            result = CURLE_RECV_ERROR;
            break;
        }
        if (running > 0 && curl_multi_poll(multi.get(), nullptr, 0, 20, nullptr) != CURLM_OK) {
            result = CURLE_RECV_ERROR;
            break;
        }
    }
    if (result == CURLE_OK) {
        int queued = 0;
        while (const CURLMsg* msg = curl_multi_info_read(multi.get(), &queued)) {
            if (msg->msg == CURLMSG_DONE && msg->easy_handle == easy) {
                result = msg->data.result;
            }
        }
    }
    curl_multi_remove_handle(multi.get(), easy);
    return result;
}

#ifdef MR_HTTP_CERT_BLOBS
/// The bytes of the file at UTF-8 `path`, or nullopt when it cannot be read.
std::optional<std::string> readWholeFile(const std::string& path) {
    std::ifstream in(detail::pathFromUtf8(path), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (in.bad()) {
        return std::nullopt;
    }
    return bytes;
}

/// Sets the client certificate or key `path` as a blob (`blobOption`, bytes copied by libcurl).
/// A `pkcs11:` URI stays a path (`pathOption`). libcurl stores a blob for any TLS backend, so
/// the path fallback after a refused blob only covers a libcurl that rejects the option itself;
/// a backend that cannot use the blob fails later, at the handshake. Returns "Cannot read <what>
/// <path>: cannot be read" when the file cannot be read, else an empty string.
std::string setFileOption(CURL* h, CURLoption pathOption, CURLoption blobOption,
                          const std::string& path, const std::string& what) {
    if (path.empty()) {
        return {};
    }
    if (!path.starts_with("pkcs11:")) {
        const auto bytes = readWholeFile(path);
        if (!bytes) {
            return detail::readFailure(path, "cannot be read", what);
        }
        curl_blob blob{};
        blob.data = const_cast<char*>(bytes->data()); // NOLINT: libcurl copies, never writes
        blob.len = bytes->size();
        blob.flags = CURL_BLOB_COPY;
        if (curl_easy_setopt(h, blobOption, &blob) == CURLE_OK) {
            return {};
        }
    }
    if (const CURLcode set = curl_easy_setopt(h, pathOption, path.c_str()); set != CURLE_OK) {
        return std::string("Could not configure request: ") + curl_easy_strerror(set);
    }
    return {};
}
#endif

} // namespace

bool http2Available() {
    const curl_version_info_data* info = curl_version_info(CURLVERSION_NOW);
    return info != nullptr && (info->features & CURL_VERSION_HTTP2) != 0;
}

SendResult send(const core::Request& request, const SendOptions& options,
                const CancelToken& cancel) {
    initCurlOnce();
    const std::unique_ptr<CURL, EasyDeleter> easy(curl_easy_init());
    if (!easy) {
        return {.response = std::nullopt,
                .error = ErrorKind::Other,
                .message = "Could not initialise libcurl",
                .cookies = {}};
    }
    CURL* h = easy.get();
    Transfer transfer;
    transfer.cancel = &cancel;
    transfer.maxBody = options.maxResponseBytes;
    std::array<char, CURL_ERROR_SIZE> errorBuffer{};

    const std::string url = withScheme(request.url);
    const std::string method = normalizeMethod(request.method);
    const bool isHead = method == "HEAD";
    const bool hasBody = !isHead && request.body.kind != core::BodyKind::None;
    const bool streamsBody = hasBody && (request.body.kind == core::BodyKind::Form ||
                                         request.body.kind == core::BodyKind::Multipart ||
                                         request.body.kind == core::BodyKind::File);
    // Naming GET/POST/HEAD would stop libcurl changing the method on redirects, so only name
    // other methods, and GET with a body (POSTFIELDS would otherwise turn it into a POST).
    const bool isPlain = method == "GET" || method == "POST" || isHead;
    const bool sendsPostFields =
        hasBody || method == "POST" || method == "PUT" || method == "PATCH";

    if (options.proxy == SendOptions::Proxy::Manual && options.proxyUrl.empty()) {
        return {.response = std::nullopt,
                .error = ErrorKind::Other,
                .message = "Manual proxy needs a proxy URL",
                .cookies = {}};
    }
    // Files are opened and checked now, before anything is sent.
    detail::PreparedBody prepared;
    if (streamsBody) {
        if (std::string error = prepared.prepare(h, request); !error.empty()) {
            return {.response = std::nullopt,
                    .error = ErrorKind::Other,
                    .message = error,
                    .cookies = {}};
        }
    }
    for (const auto& [path, what] : {std::pair{options.clientCert, "client certificate"},
                                     std::pair{options.clientKey, "client key"}}) {
        // libcurl would only notice at the TLS handshake, i.e. never for an http:// URL.
        if (!path.empty() && !path.starts_with("pkcs11:")) {
            if (std::string error = detail::checkReadable(path, what); !error.empty()) {
                return {.response = std::nullopt,
                        .error = ErrorKind::Other,
                        .message = error,
                        .cookies = {}};
            }
        }
    }

    Options o(h);
    // A silently failing security control is worse than none: refuse to send if these fail.
#if LIBCURL_VERSION_NUM >= 0x075500
    o.set(CURLOPT_PROTOCOLS_STR, "http,https");
    o.set(CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    // libcurl before 7.85 (Ubuntu 22.04, the Linux release baseline) has only the bit masks.
    o.set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    o.set(CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    o.set(CURLOPT_DEFAULT_PROTOCOL, "http");
    o.set(CURLOPT_URL, url.c_str());
    o.set(CURLOPT_ERRORBUFFER, errorBuffer.data());
    o.set(CURLOPT_NOSIGNAL, 1L);
#if LIBCURL_VERSION_NUM >= 0x075700
    // A quit while a request is in flight must not wait for (or crash in) the resolver thread.
    o.set(CURLOPT_QUICK_EXIT, 1L);
#endif
    o.set(CURLOPT_ACCEPT_ENCODING, "");
#if LIBCURL_VERSION_NUM >= 0x080D00
    // OBEYCODE lets libcurl turn a redirected POST into GET on 301/302/303 like curl -L.
    o.set(CURLOPT_FOLLOWLOCATION,
          options.followRedirects ? static_cast<long>(CURLFOLLOW_OBEYCODE) : 0L);
#else
    o.set(CURLOPT_FOLLOWLOCATION, options.followRedirects ? 1L : 0L);
#endif
    o.set(CURLOPT_MAXREDIRS, static_cast<long>(options.maxRedirects));
    o.set(CURLOPT_TIMEOUT_MS, static_cast<long>(options.timeout.count()));
    const auto versionChoice = detail::chooseHttpVersion(options.httpVersion, http2Available());
    if (!versionChoice.error.empty()) {
        return {.response = std::nullopt,
                .error = ErrorKind::Other,
                .message = versionChoice.error,
                .cookies = {}};
    }
    if (versionChoice.curlValue) {
        o.set(CURLOPT_HTTP_VERSION, *versionChoice.curlValue);
    }
    o.set(CURLOPT_SSL_VERIFYPEER, options.verifyTls ? 1L : 0L);
    o.set(CURLOPT_SSL_VERIFYHOST, options.verifyTls ? 2L : 0L);
    o.set(CURLOPT_WRITEFUNCTION, onBody);
    o.set(CURLOPT_WRITEDATA, &transfer);
    o.set(CURLOPT_HEADERFUNCTION, onHeader);
    o.set(CURLOPT_HEADERDATA, &transfer);
    o.set(CURLOPT_NOPROGRESS, 0L);
    o.set(CURLOPT_XFERINFOFUNCTION, onProgress);
    o.set(CURLOPT_XFERINFODATA, &transfer);
    if (isHead) {
        o.set(CURLOPT_NOBODY, 1L);
    }
    if (!method.empty() && (!isPlain || (method == "GET" && hasBody))) {
        o.set(CURLOPT_CUSTOMREQUEST, method.c_str());
    }
    if (streamsBody) {
        if (const CURLcode attached = prepared.attach(h); attached != CURLE_OK) {
            return {.response = std::nullopt,
                    .error = ErrorKind::Other,
                    .message =
                        std::string("Could not configure request: ") + curl_easy_strerror(attached),
                    .cookies = {}};
        }
    } else if (sendsPostFields) {
        o.set(CURLOPT_POSTFIELDS, request.body.text.c_str());
        o.set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.text.size()));
    }
#ifdef MR_HTTP_CERT_BLOBS
    // libcurl opens these paths through the ANSI code page on Windows, so a non-ASCII folder
    // would fail. Read them here (UTF-8 path) and hand libcurl the bytes.
    if (std::string error = setFileOption(h, CURLOPT_SSLCERT, CURLOPT_SSLCERT_BLOB,
                                          options.clientCert, "client certificate");
        !error.empty()) {
        return {
            .response = std::nullopt, .error = ErrorKind::Other, .message = error, .cookies = {}};
    }
    if (std::string error =
            setFileOption(h, CURLOPT_SSLKEY, CURLOPT_SSLKEY_BLOB, options.clientKey, "client key");
        !error.empty()) {
        return {
            .response = std::nullopt, .error = ErrorKind::Other, .message = error, .cookies = {}};
    }
#else
    if (!options.clientCert.empty()) {
        o.set(CURLOPT_SSLCERT, options.clientCert.c_str());
    }
    if (!options.clientKey.empty()) {
        o.set(CURLOPT_SSLKEY, options.clientKey.c_str());
    }
#endif
    if (!options.clientKeyPassphrase.empty()) {
        o.set(CURLOPT_KEYPASSWD, options.clientKeyPassphrase.c_str());
    }
    if (options.proxy == SendOptions::Proxy::None) {
        o.set(CURLOPT_PROXY, "");
        o.set(CURLOPT_NOPROXY, "*");
    } else if (options.proxy == SendOptions::Proxy::Manual) {
        o.set(CURLOPT_PROXY, options.proxyUrl.c_str());
    }

    std::unique_ptr<curl_slist, ListDeleter> list;
    const auto append = [&list](const std::string& line) {
        curl_slist* next = curl_slist_append(list.get(), line.c_str());
        if (next != nullptr) {
            std::ignore = list.release();
            list.reset(next);
        }
    };
    for (const auto& header : request.headers) {
        // libcurl adds `multipart/form-data; boundary=...`; a user's own type would lack the
        // boundary.
        const bool skipped = request.body.kind == core::BodyKind::Multipart && hasBody &&
                             equalsIgnoreCase(trim(header.name), "Content-Type");
        // A line break in a header would smuggle another header; such a header is never sent.
        const auto hasControl = [](const std::string& text) {
            static constexpr std::string_view kBreaks{"\r\n\0", 3};
            return text.find_first_of(kBreaks) != std::string::npos;
        };
        if (header.enabled && !header.name.empty() && !skipped && !hasControl(header.name) &&
            !hasControl(header.value)) {
            // "Name:" with an empty value would make libcurl drop the header; ";" sends it empty.
            append(header.value.empty() ? header.name + ";" : header.name + ": " + header.value);
        }
    }
    if (hasBody && !hasHeader(request, "Content-Type") &&
        request.body.kind != core::BodyKind::Multipart) {
        std::string type = streamsBody ? prepared.contentType() : request.body.contentType;
        if (type.empty()) {
            type = request.body.kind == core::BodyKind::Json ? "application/json" : "text/plain";
        }
        append("Content-Type: " + type);
    }
    if (sendsPostFields && !hasBody && !hasHeader(request, "Content-Type")) {
        // libcurl would add a form content type to an empty POST; "Name:" removes it.
        append("Content-Type:");
    }
    o.set(CURLOPT_HTTPHEADER, list.get());
    if (const CURLcode loaded = detail::loadCookies(h, options.cookies); loaded != CURLE_OK) {
        return {.response = std::nullopt,
                .error = ErrorKind::Other,
                .message =
                    std::string("Could not configure cookies: ") + curl_easy_strerror(loaded),
                .cookies = {}};
    }
    if (o.status() != CURLE_OK) {
        return {.response = std::nullopt,
                .error = ErrorKind::Other,
                .message =
                    std::string("Could not configure request: ") + curl_easy_strerror(o.status()),
                .cookies = {}};
    }

    CURLcode code = perform(h, cancel);
    if (code == CURLE_WRITE_ERROR && transfer.truncated && !cancel.isCancelled()) {
        code = CURLE_OK; // our own abort at the size cap: keep what was read (a cancel wins)
    }
    if (code != CURLE_OK) {
        if (const std::string readError = prepared.readError(); !readError.empty()) {
            return {.response = std::nullopt,
                    .error = ErrorKind::Other,
                    .message = readError,
                    .cookies = {}};
        }
        const ErrorKind kind = cancel.isCancelled() ? ErrorKind::Cancelled : classify(code);
        return {.response = std::nullopt,
                .error = kind,
                .message = describe(kind, code, hostOf(url), errorBuffer.data()),
                .cookies = {}};
    }

    core::Response response;
    long status = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    response.status = static_cast<int>(status);
    long version = 0;
    curl_easy_getinfo(h, CURLINFO_HTTP_VERSION, &version);
    response.httpVersion = versionName(version);
    response.reason = std::move(transfer.reason);
    response.headers = std::move(transfer.headers);
    response.body = std::move(transfer.body);
    response.truncated = transfer.truncated;
    response.timings = readTimings(h);
    return {.response = std::move(response),
            .error = ErrorKind::None,
            .message = {},
            .cookies = detail::readCookies(h)};
}

} // namespace mr::http
