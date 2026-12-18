/**
 * @file Osc.cpp
 * @brief OSC 1.0 encoder / strict bounded decoder (see Osc.h).
 */
#include "Osc.h"

#include <cstring>

namespace pmt::osc {
namespace {

size_t Pad4(size_t n) { return (n + 4) & ~static_cast<size_t>(3); } // string length -> bytes incl. NUL, padded

void PutU32(std::vector<uint8_t>* o, uint32_t v) {
    o->push_back(static_cast<uint8_t>(v >> 24));
    o->push_back(static_cast<uint8_t>(v >> 16));
    o->push_back(static_cast<uint8_t>(v >> 8));
    o->push_back(static_cast<uint8_t>(v));
}
void PutU64(std::vector<uint8_t>* o, uint64_t v) {
    PutU32(o, static_cast<uint32_t>(v >> 32));
    PutU32(o, static_cast<uint32_t>(v));
}
void PutStr(std::vector<uint8_t>* o, const std::string& s) {
    o->insert(o->end(), s.begin(), s.end());
    o->insert(o->end(), Pad4(s.size()) - s.size(), 0);
}

bool ValidAddress(const std::string& a) {
    if (a.size() < 2 || a[0] != '/')
        return false;
    for (char c : a)
        if (static_cast<unsigned char>(c) < 0x21 || static_cast<unsigned char>(c) > 0x7e)
            return false;
    return true;
}

bool ValidEncodeString(const std::string& s) { return s.find('\0') == std::string::npos; }

uint32_t GetU32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
uint64_t GetU64(const uint8_t* p) { return (static_cast<uint64_t>(GetU32(p)) << 32) | GetU32(p + 4); }

// Reads a NUL-terminated, NUL-padded OSC string at data[pos...]; advances pos. Strict about padding.
bool GetStr(const uint8_t* data, size_t size, size_t* pos, size_t maxLen, std::string* out, std::string* err) {
    size_t i = *pos;
    while (i < size && data[i] != 0)
        ++i;
    if (i >= size) {
        *err = "string not terminated";
        return false;
    }
    const size_t len = i - *pos;
    if (len > maxLen) {
        *err = "string too long";
        return false;
    }
    const size_t padded = Pad4(len);
    if (*pos + padded > size) {
        *err = "string padding runs past the packet";
        return false;
    }
    for (size_t k = *pos + len; k < *pos + padded; ++k)
        if (data[k] != 0) {
            *err = "string padding is not NUL";
            return false;
        }
    out->assign(reinterpret_cast<const char*>(data + *pos), len);
    *pos += padded;
    return true;
}

struct Decoder {
    const DecodeLimits& lim;
    std::vector<Message>* out;
    std::string err;
    int messages = 0;

    bool Fail(const char* m) {
        err = m;
        return false;
    }

    bool ParseMessage(const uint8_t* d, size_t n) {
        if (++messages > lim.maxMessages)
            return Fail("too many messages");
        if (n == 0 || n % 4 != 0)
            return Fail("message size is not a multiple of 4");
        size_t pos = 0;
        Message m;
        if (!GetStr(d, n, &pos, lim.maxAddress, &m.address, &err))
            return false;
        if (!ValidAddress(m.address))
            return Fail("invalid address pattern");
        if (pos >= n)
            return Fail("missing type tag string");
        std::string tags;
        if (!GetStr(d, n, &pos, static_cast<size_t>(lim.maxArgs) + 1, &tags, &err))
            return false;
        if (tags.empty() || tags[0] != ',')
            return Fail("type tag string does not start with ','");
        if (tags.size() - 1 > static_cast<size_t>(lim.maxArgs))
            return Fail("too many arguments");
        for (size_t t = 1; t < tags.size(); ++t) {
            Arg a;
            a.type = tags[t];
            switch (tags[t]) {
            case 'i':
                if (pos + 4 > n)
                    return Fail("truncated int32");
                a.i = static_cast<int32_t>(GetU32(d + pos));
                pos += 4;
                break;
            case 'f': {
                if (pos + 4 > n)
                    return Fail("truncated float32");
                const uint32_t u = GetU32(d + pos);
                std::memcpy(&a.f, &u, 4);
                pos += 4;
                break;
            }
            case 'h':
                if (pos + 8 > n)
                    return Fail("truncated int64");
                a.h = static_cast<int64_t>(GetU64(d + pos));
                pos += 8;
                break;
            case 's':
                if (!GetStr(d, n, &pos, lim.maxString, &a.s, &err))
                    return false;
                break;
            default:
                return Fail("unsupported type tag");
            }
            m.args.push_back(std::move(a));
        }
        if (pos != n)
            return Fail("trailing bytes after the arguments");
        out->push_back(std::move(m));
        return true;
    }

    bool ParseElement(const uint8_t* d, size_t n, int depth) {
        if (n >= 8 && std::memcmp(d, "#bundle\0", 8) == 0) {
            if (depth >= lim.maxDepth)
                return Fail("bundles nested too deeply");
            if (n < 16)
                return Fail("truncated bundle header");
            size_t pos = 16; // "#bundle\0" + 8-byte time tag
            while (pos < n) {
                if (pos + 4 > n)
                    return Fail("truncated bundle element size");
                const uint32_t sz = GetU32(d + pos);
                pos += 4;
                if (sz == 0 || sz > n - pos)
                    return Fail("bad bundle element size");
                if (!ParseElement(d + pos, sz, depth + 1))
                    return false;
                pos += sz;
            }
            return true;
        }
        return ParseMessage(d, n);
    }
};

} // namespace

size_t EncodedSize(const Message& m) {
    if (!ValidAddress(m.address) || !ValidEncodeString(m.address))
        return 0;
    size_t n = Pad4(m.address.size()) + Pad4(m.args.size() + 1); // ",tags"
    for (const Arg& a : m.args) {
        switch (a.type) {
        case 'i':
        case 'f':
            n += 4;
            break;
        case 'h':
            n += 8;
            break;
        case 's':
            if (!ValidEncodeString(a.s))
                return 0;
            n += Pad4(a.s.size());
            break;
        default:
            return 0;
        }
    }
    return n;
}

bool Encode(const Message& m, std::vector<uint8_t>* out) {
    if (EncodedSize(m) == 0)
        return false;
    PutStr(out, m.address);
    std::string tags = ",";
    for (const Arg& a : m.args)
        tags.push_back(a.type);
    PutStr(out, tags);
    for (const Arg& a : m.args) {
        switch (a.type) {
        case 'i':
            PutU32(out, static_cast<uint32_t>(a.i));
            break;
        case 'f': {
            uint32_t u;
            std::memcpy(&u, &a.f, 4);
            PutU32(out, u);
            break;
        }
        case 'h':
            PutU64(out, static_cast<uint64_t>(a.h));
            break;
        default:
            PutStr(out, a.s);
            break;
        }
    }
    return true;
}

BundleBuilder::BundleBuilder(uint64_t timeTag, size_t maxSize) : timeTag_(timeTag), maxSize_(maxSize) { Reset(); }

void BundleBuilder::Reset() {
    data_.clear();
    const char tag[8] = {'#', 'b', 'u', 'n', 'd', 'l', 'e', 0};
    data_.insert(data_.end(), tag, tag + 8);
    PutU64(&data_, timeTag_);
    count_ = 0;
}

bool BundleBuilder::Add(const Message& m) {
    const size_t sz = EncodedSize(m);
    if (sz == 0 || data_.size() + 4 + sz > maxSize_)
        return false;
    PutU32(&data_, static_cast<uint32_t>(sz));
    Encode(m, &data_);
    ++count_;
    return true;
}

Result Decode(const uint8_t* data, size_t size, const DecodeLimits& limits, std::vector<Message>* out) {
    out->clear();
    if (data == nullptr || size == 0)
        return Result::Fail("empty packet");
    if (size > limits.maxPacket)
        return Result::Fail("packet too large");
    Decoder dec{limits, out, {}, 0};
    try {
        if (!dec.ParseElement(data, size, 0)) {
            out->clear();
            return Result::Fail(dec.err);
        }
    } catch (...) {
        out->clear();
        return Result::Fail("out of memory while decoding");
    }
    return Result::Ok();
}

} // namespace pmt::osc
