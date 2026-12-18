/**
 * @file Net.h
 * @brief Minimal portable IPv4 UDP wrapper (Winsock2 on Windows, BSD sockets elsewhere) for the service.
 *
 * IPv4 literals only ("localhost" maps to 127.0.0.1); no DNS lookups, by design (security: the service
 * only talks to addresses the operator wrote down). Thread-safety: a UdpSocket may be used for sending
 * from several threads and for receiving from one thread at the same time.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "PMTrack/Core/Result.h"

namespace pmt::net {

/** @brief IPv4 address (dotted quad) and UDP port. */
struct Endpoint {
    std::string ip = "127.0.0.1";
    uint16_t port = 0;

    /** @brief Parse "host:port" (host = IPv4 literal or "localhost"; port 0..65535). */
    static Result Parse(const std::string& text, Endpoint* out);
    /** @brief "ip:port". */
    std::string ToString() const { return ip + ":" + std::to_string(port); }
};

/** @brief True for 127.0.0.0/8. @p ip must be a dotted quad (anything else is false). */
bool IsLoopback(const std::string& ip);
/** @brief True if @p ip is a valid dotted-quad IPv4 literal. */
bool IsValidIpv4(const std::string& ip);

/** @brief A UDP socket. Move-only. */
class UdpSocket {
public:
    UdpSocket();
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    /** @brief Create the socket (unbound; the OS picks a source port on the first send). */
    Result Open();
    /** @brief Create and bind to @p ep (port 0 = ephemeral; see localPort()). */
    Result Bind(const Endpoint& ep);
    void Close();
    bool isOpen() const;
    /** @brief Port the socket is bound to (after Bind), else 0. */
    uint16_t localPort() const;

    /** @brief Send one datagram; false on failure (sending to a closed port is not a failure). */
    bool SendTo(const Endpoint& to, const uint8_t* data, size_t size);

    /**
     * @brief Wait up to @p timeoutMs for a datagram.
     * @return bytes received (> 0); 0 on timeout; -1 on a socket error. A datagram larger than @p cap
     *         returns cap + 1 (it is truncated: treat as oversize).
     */
    int RecvFrom(uint8_t* buf, size_t cap, int timeoutMs, Endpoint* from);

private:
    intptr_t handle_;
    uint16_t localPort_ = 0;
};

} // namespace pmt::net
