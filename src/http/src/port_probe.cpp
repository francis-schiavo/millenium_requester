#include "port_probe.h"

#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace mr::http::detail {

namespace {

#ifdef _WIN32
using ProbeSocket = SOCKET;
const ProbeSocket kNoProbeSocket = INVALID_SOCKET;
void closeProbe(ProbeSocket s) { ::closesocket(s); }
int lastProbeError() { return ::WSAGetLastError(); }

/// Starts Winsock for the probe (reference-counted by Windows).
class ProbeNetwork {
  public:
    ProbeNetwork() {
        WSADATA data{};
        ok_ = ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ProbeNetwork(const ProbeNetwork&) = delete;
    ProbeNetwork& operator=(const ProbeNetwork&) = delete;
    ~ProbeNetwork() {
        if (ok_) {
            ::WSACleanup();
        }
    }

  private:
    bool ok_ = false;
};
#else
using ProbeSocket = int;
constexpr ProbeSocket kNoProbeSocket = -1;
void closeProbe(ProbeSocket s) { ::close(s); }
int lastProbeError() { return errno; }

/// Nothing to start on POSIX.
class ProbeNetwork {};
#endif

} // namespace

PortProblem bindErrorProblem(int error) {
    // Only the errors that name the port's problem count; any other (no address to bind, no
    // buffers, ...) cannot tell, like a probe socket that cannot be created: the real bind then
    // fails with its own message.
#ifdef _WIN32
    // WSAEACCES: another socket holds the port with SO_EXCLUSIVEADDRUSE.
    return error == WSAEADDRINUSE || error == WSAEACCES ? PortProblem::InUse : PortProblem::Free;
#else
    if (error == EACCES) {
        return PortProblem::NeedsPrivilege;
    }
    return error == EADDRINUSE ? PortProblem::InUse : PortProblem::Free;
#endif
}

PortProblem probeWildcardPort(int port) {
    if (port == 0) {
        return PortProblem::Free;
    }
    if (port < 0 || port > 65535) {
        return PortProblem::InUse;
    }
    [[maybe_unused]] const ProbeNetwork network;
#if defined(SOCK_CLOEXEC)
    const ProbeSocket s = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#else
    const ProbeSocket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
    if (s == kNoProbeSocket) {
        return PortProblem::Free; // cannot tell; the real bind decides
    }
#ifndef _WIN32
    const int on = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    PortProblem problem = PortProblem::Free;
    if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        problem = bindErrorProblem(lastProbeError());
    }
    closeProbe(s);
    return problem;
}

} // namespace mr::http::detail
