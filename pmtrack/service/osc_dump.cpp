/**
 * @file osc_dump.cpp
 * @brief PMTrackOscDump: tiny OSC v1 receiver for checking the service by hand.
 *        usage: PMTrackOscDump [ip:port=127.0.0.1:9100] [seconds=5] [--brief]
 *        Prints every decoded message (bundles flattened) with the datagram size; ends with a summary.
 */
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "Net.h"
#include "Osc.h"

int main(int argc, char** argv) {
    pmt::net::Endpoint ep{"127.0.0.1", 9100};
    double seconds = 5;
    bool brief = false;
    int pos = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--brief") == 0) brief = true;
        else if (pos == 0) {
            if (!pmt::net::Endpoint::Parse(argv[i], &ep)) { std::fprintf(stderr, "bad endpoint\n"); return 2; }
            ++pos;
        } else seconds = std::atof(argv[i]);
    }
    pmt::net::UdpSocket sock;
    if (auto r = sock.Bind(ep); !r) { std::fprintf(stderr, "%s\n", r.message.c_str()); return 7; }
    std::printf("listening on %s for %.1f s\n", ep.ToString().c_str(), seconds);
    std::map<std::string, int> counts;
    int datagrams = 0, maxSize = 0;
    const auto t0 = std::chrono::steady_clock::now();
    uint8_t buf[2048];
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < seconds) {
        const int n = sock.RecvFrom(buf, sizeof buf, 50, nullptr);
        if (n <= 0) continue;
        ++datagrams;
        if (n > maxSize) maxSize = n;
        pmt::osc::DecodeLimits lim;
        lim.maxMessages = 256;
        lim.maxPacket = 2048;
        std::vector<pmt::osc::Message> msgs;
        auto r = pmt::osc::Decode(buf, static_cast<size_t>(n), lim, &msgs);
        if (!r) { std::printf("[%d B] MALFORMED: %s\n", n, r.message.c_str()); continue; }
        bool first = true;
        for (const auto& m : msgs) {
            ++counts[m.address];
            if (brief && m.address == "/pm/v1/obj" && !first) { continue; }
            std::printf("[%4d B]%s %s ,%s", n, first ? " " : "+", m.address.c_str(), m.Tags().c_str());
            for (const auto& a : m.args) {
                switch (a.type) {
                case 'i': std::printf(" %d", a.i); break;
                case 'h': std::printf(" %lld", static_cast<long long>(a.h)); break;
                case 'f': std::printf(" %.2f", a.f); break;
                default: std::printf(" \"%s\"", a.s.c_str()); break;
                }
            }
            std::printf("\n");
            first = false;
        }
    }
    std::printf("--- %d datagrams, largest %d B\n", datagrams, maxSize);
    for (const auto& kv : counts) std::printf("    %-16s %d\n", kv.first.c_str(), kv.second);
    return 0;
}
