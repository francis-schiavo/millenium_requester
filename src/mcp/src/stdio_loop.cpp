#include "stdio_loop.h"

#include "mr/mcp/protocol.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QObject>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <cerrno>
#include <unistd.h>
#endif

namespace mr::mcp {

namespace {

/// Reads up to `size` bytes from stdin; 0 at end of input or on an error.
std::size_t readStdin(char* buffer, std::size_t size) {
#ifdef _WIN32
    DWORD got = 0;
    if (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, static_cast<DWORD>(size), &got, nullptr) ==
        0) {
        return 0;
    }
    return got;
#else
    for (;;) {
        const ssize_t got = ::read(STDIN_FILENO, buffer, size);
        if (got >= 0) {
            return static_cast<std::size_t>(got);
        }
        if (errno != EINTR) {
            return 0;
        }
    }
#endif
}

void writeLine(const std::string& text) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

} // namespace

int runStdio(Server& server) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY); // `\n`, never `\r\n`
#endif
    StdinRelay relay;
    QObject::connect(&relay, &StdinRelay::lineRead, &relay, [&server](const QByteArray& line) {
        const nlohmann::json reply =
            handleLine(server, std::string_view(line.constData(), line.size()));
        if (!reply.is_null()) {
            writeLine(reply.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        }
    });
    QObject::connect(&relay, &StdinRelay::finished, &relay, [] { QCoreApplication::quit(); });
    std::thread reader([&relay] {
        LineBuffer buffer;
        std::vector<char> chunk(std::size_t{64} << 10);
        for (;;) {
            const std::size_t got = readStdin(chunk.data(), chunk.size());
            if (got == 0) {
                break;
            }
            for (const std::string& line : buffer.feed(std::string_view(chunk.data(), got))) {
                emit relay.lineRead(QByteArray(line.data(), static_cast<qsizetype>(line.size())));
            }
        }
        emit relay.finished();
    });
    const int code = QCoreApplication::exec();
    reader.join();
    return code;
}

} // namespace mr::mcp
