/**
 * @file Osc.h
 * @brief Small self-contained OSC 1.0 codec for the PMTrack service (no dependency).
 *
 * Supported argument types (all the protocol v1 needs): `i` int32, `h` int64, `f` float32, `s` string.
 * Bundles (with time tags, nested) are decoded and encoded. The decoder is strict and bounded: it never reads
 * outside the packet, limits nesting/message/argument counts and string lengths, and rejects everything it
 * does not understand (unknown type tags, missing NUL padding, bad sizes). It never throws except bad_alloc.
 *
 * Thread-safety: free functions, no shared state.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "PMTrack/Core/Result.h"

namespace pmt::osc {

/** @brief Largest datagram the protocol uses (one Ethernet MTU worth of payload, docs/06 section 3). */
constexpr size_t kMaxPacket = 1400;

/** @brief One OSC argument. Only the member matching @c type is meaningful. */
struct Arg {
    char type = 'i'; ///< 'i', 'h', 'f' or 's'.
    int32_t i = 0;
    int64_t h = 0;
    float f = 0.0f;
    std::string s;

    static Arg Int(int32_t v) { Arg a; a.type = 'i'; a.i = v; return a; }
    static Arg Long(int64_t v) { Arg a; a.type = 'h'; a.h = v; return a; }
    static Arg Float(float v) { Arg a; a.type = 'f'; a.f = v; return a; }
    static Arg Str(std::string v) { Arg a; a.type = 's'; a.s = std::move(v); return a; }
};

/** @brief An OSC message: address pattern plus typed arguments. */
struct Message {
    std::string address;
    std::vector<Arg> args;

    /** @brief The type tag string without the leading comma, e.g. "hhi". */
    std::string Tags() const {
        std::string t;
        for (const Arg& a : args)
            t.push_back(a.type);
        return t;
    }
};

/** @brief Bounds applied while decoding. */
struct DecodeLimits {
    size_t maxPacket = kMaxPacket; ///< Larger packets are rejected before parsing.
    int maxDepth = 4;              ///< Bundle nesting.
    int maxMessages = 64;          ///< Messages per packet (all bundles together).
    int maxArgs = 32;              ///< Arguments per message.
    size_t maxString = 256;        ///< String argument length (bytes, without the NUL).
    size_t maxAddress = 128;       ///< Address length.
};

/** @brief Size in bytes of the encoded message (a multiple of 4), or 0 if it cannot be encoded. */
size_t EncodedSize(const Message& m);

/** @brief Append the encoded message to @p out. False (nothing appended) for an invalid message
 *         (address not starting with '/', or containing a NUL or a non-printable character). */
bool Encode(const Message& m, std::vector<uint8_t>* out);

/** @brief The OSC "immediately" time tag. */
constexpr uint64_t kTimeTagImmediately = 1;

/**
 * @brief Builds one bundle of messages and enforces a maximum size.
 */
class BundleBuilder {
public:
    explicit BundleBuilder(uint64_t timeTag = kTimeTagImmediately, size_t maxSize = kMaxPacket);
    /** @brief Add a message; false (and unchanged) if it would exceed the maximum size or is invalid. */
    bool Add(const Message& m);
    /** @brief Bytes so far (16-byte header included). */
    size_t size() const { return data_.size(); }
    /** @brief Number of messages added. */
    int count() const { return count_; }
    /** @brief The encoded bundle. */
    const std::vector<uint8_t>& data() const { return data_; }
    /** @brief Start over with the same time tag. */
    void Reset();

private:
    uint64_t timeTag_;
    size_t maxSize_;
    std::vector<uint8_t> data_;
    int count_ = 0;
};

/**
 * @brief Decode a datagram (a message or a bundle, recursively) into a flat list of messages in order.
 * @param[out] out Replaced on success; cleared on failure.
 * @return failure with a short reason ("packet too large", "string not terminated", ...).
 */
Result Decode(const uint8_t* data, size_t size, const DecodeLimits& limits, std::vector<Message>* out);

} // namespace pmt::osc
