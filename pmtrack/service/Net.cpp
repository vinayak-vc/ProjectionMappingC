/**
 * @file Net.cpp
 * @brief Portable UDP wrapper implementation.
 */
#include "Net.h"

#include <cstdlib>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace pmt::net {
namespace {

#ifdef _WIN32
using SockT = SOCKET;
using LenT = int;    // Winsock buffer lengths are int
constexpr intptr_t kInvalid = static_cast<intptr_t>(INVALID_SOCKET);
void CloseSock(intptr_t s) { ::closesocket(static_cast<SOCKET>(s)); }
std::string LastErr() { return "winsock error " + std::to_string(::WSAGetLastError()); }

// Winsock must be started once per process; never cleaned up explicitly (process exit does it).
void EnsureInit() {
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA d;
        ::WSAStartup(MAKEWORD(2, 2), &d);
    });
}
#else
using SockT = int;
using LenT = size_t; // POSIX buffer lengths are size_t (an int would trip -Wsign-conversion)
constexpr intptr_t kInvalid = -1;
void CloseSock(intptr_t s) { ::close(static_cast<int>(s)); }
std::string LastErr() { return std::string("socket error: ") + std::strerror(errno); }
void EnsureInit() {}
#endif

bool ToAddr(const Endpoint& ep, sockaddr_in* a) {
    std::memset(a, 0, sizeof *a);
    a->sin_family = AF_INET;
    a->sin_port = htons(ep.port);
    return ::inet_pton(AF_INET, ep.ip.c_str(), &a->sin_addr) == 1;
}

} // namespace

bool IsValidIpv4(const std::string& ip) {
    in_addr a;
    return !ip.empty() && ip.size() <= 15 && ::inet_pton(AF_INET, ip.c_str(), &a) == 1;
}

bool IsLoopback(const std::string& ip) {
    in_addr a;
    if (ip.empty() || ::inet_pton(AF_INET, ip.c_str(), &a) != 1)
        return false;
    return (ntohl(a.s_addr) >> 24) == 127;
}

Result Endpoint::Parse(const std::string& text, Endpoint* out) {
    const size_t colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= text.size())
        return Result::Fail("expected host:port, got '" + text + "'");
    std::string host = text.substr(0, colon);
    const std::string portText = text.substr(colon + 1);
    if (portText.size() > 5 || portText.find_first_not_of("0123456789") != std::string::npos)
        return Result::Fail("bad port in '" + text + "'");
    const long port = std::strtol(portText.c_str(), nullptr, 10);
    if (port < 0 || port > 65535)
        return Result::Fail("port out of range in '" + text + "'");
    if (host == "localhost")
        host = "127.0.0.1";
    if (!IsValidIpv4(host))
        return Result::Fail("host must be an IPv4 literal or 'localhost' (no DNS lookups): '" + host + "'");
    out->ip = host;
    out->port = static_cast<uint16_t>(port);
    return Result::Ok();
}

UdpSocket::UdpSocket() : handle_(kInvalid) { EnsureInit(); }
UdpSocket::~UdpSocket() { Close(); }

Result UdpSocket::Open() {
    Close();
    const SockT s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == static_cast<SockT>(kInvalid))
        return Result::Fail("cannot create UDP socket: " + LastErr());
    handle_ = static_cast<intptr_t>(s);
#ifdef _WIN32
    // An ICMP "port unreachable" (nobody listening on the target) must not make the next recv fail.
    DWORD bytes = 0;
    BOOL off = FALSE;
    ::WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &bytes, nullptr, nullptr);
#endif
    return Result::Ok();
}

Result UdpSocket::Bind(const Endpoint& ep) {
    Result r = Open();
    if (!r)
        return r;
    sockaddr_in a;
    if (!ToAddr(ep, &a))
        return Result::Fail("bad bind address " + ep.ToString());
    if (::bind(static_cast<SockT>(handle_), reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        const std::string e = LastErr();
        Close();
        return Result::Fail("cannot bind " + ep.ToString() + ": " + e);
    }
    sockaddr_in b;
#ifdef _WIN32
    int len = sizeof b;
#else
    socklen_t len = sizeof b;
#endif
    if (::getsockname(static_cast<SockT>(handle_), reinterpret_cast<sockaddr*>(&b), &len) == 0)
        localPort_ = ntohs(b.sin_port);
    return Result::Ok();
}

void UdpSocket::Close() {
    if (handle_ != kInvalid) {
        CloseSock(handle_);
        handle_ = kInvalid;
    }
    localPort_ = 0;
}

bool UdpSocket::isOpen() const { return handle_ != kInvalid; }
uint16_t UdpSocket::localPort() const { return localPort_; }

bool UdpSocket::SendTo(const Endpoint& to, const uint8_t* data, size_t size) {
    if (handle_ == kInvalid)
        return false;
    sockaddr_in a;
    if (!ToAddr(to, &a))
        return false;
    const int n = static_cast<int>(::sendto(static_cast<SockT>(handle_), reinterpret_cast<const char*>(data),
                                            static_cast<LenT>(size), 0, reinterpret_cast<sockaddr*>(&a), sizeof a));
    return n == static_cast<int>(size);
}

int UdpSocket::RecvFrom(uint8_t* buf, size_t cap, int timeoutMs, Endpoint* from) {
    if (handle_ == kInvalid)
        return -1;
#ifdef _WIN32
    WSAPOLLFD p;
    p.fd = static_cast<SOCKET>(handle_);
    p.events = POLLRDNORM;
    p.revents = 0;
    const int pr = ::WSAPoll(&p, 1, timeoutMs);
#else
    pollfd p;
    p.fd = static_cast<int>(handle_);
    p.events = POLLIN;
    p.revents = 0;
    const int pr = ::poll(&p, 1, timeoutMs);
#endif
    if (pr == 0)
        return 0;
    if (pr < 0)
        return -1;
    sockaddr_in src;
#ifdef _WIN32
    int sl = sizeof src;
#else
    socklen_t sl = sizeof src;
#endif
    const int n = static_cast<int>(::recvfrom(static_cast<SockT>(handle_), reinterpret_cast<char*>(buf),
                                              static_cast<LenT>(cap), 0, reinterpret_cast<sockaddr*>(&src), &sl));
    if (from != nullptr) {
        char ip[INET_ADDRSTRLEN] = {};
        ::inet_ntop(AF_INET, &src.sin_addr, ip, sizeof ip);
        from->ip = ip;
        from->port = ntohs(src.sin_port);
    }
    if (n < 0) {
#ifdef _WIN32
        if (::WSAGetLastError() == WSAEMSGSIZE)
            return static_cast<int>(cap) + 1;
        if (::WSAGetLastError() == WSAECONNRESET)
            return 0;
#else
        if (errno == EAGAIN || errno == EINTR)
            return 0;
#endif
        return -1;
    }
    // POSIX truncates silently: callers pass cap = limit + slack and treat n > limit as oversize.
    return n;
}

} // namespace pmt::net
