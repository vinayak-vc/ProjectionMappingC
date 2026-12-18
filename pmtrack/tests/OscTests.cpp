// OSC codec, protocol v1 builders, bundle size limits, malformed-packet rejection and the fuzz test (M2-11).
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <random>

#include "Osc.h"
#include "Protocol.h"

using namespace pmt::osc;
namespace proto = pmt::service::proto;

namespace {

std::vector<uint8_t> Enc(const Message& m) {
    std::vector<uint8_t> v;
    EXPECT_TRUE(Encode(m, &v));
    return v;
}

std::vector<Message> MustDecode(const std::vector<uint8_t>& d) {
    std::vector<Message> out;
    const pmt::Result r = Decode(d.data(), d.size(), DecodeLimits{}, &out);
    EXPECT_TRUE(r) << r.message;
    return out;
}

bool Fails(const std::vector<uint8_t>& d, const DecodeLimits& lim = DecodeLimits{}) {
    std::vector<Message> out;
    return !Decode(d.data(), d.size(), lim, &out) && out.empty();
}

pmt_object_t MakeObject(int i, const char* type) {
    pmt_object_t o{};
    o.trackId = i;
    std::snprintf(o.typeId, sizeof o.typeId, "%s", type);
    o.instanceId = i % 5;
    o.team = i % 3 - 1;
    o.cls = static_cast<pmt_class_t>(i % 3);
    o.state = static_cast<pmt_state_t>(i % 7);
    o.x_mm = 100.5f + static_cast<float>(i);
    o.y_mm = -50.25f - static_cast<float>(i);
    o.theta_deg = 359.0f;
    o.vx_mm_s = 1.5f;
    o.vy_mm_s = -2.5f;
    o.confidence = 0.875f;
    o.deviceTimestampUs = 123456789LL;
    return o;
}

} // namespace

TEST(PMTrackOsc, KnownByteLayout) {
    // "/a" ",i" 1  ->  2f 61 00 00 | 2c 69 00 00 | 00 00 00 01
    const std::vector<uint8_t> want = {0x2f, 0x61, 0, 0, 0x2c, 0x69, 0, 0, 0, 0, 0, 1};
    EXPECT_EQ(Enc({"/a", {Arg::Int(1)}}), want);
    // float 1.0 = 3f800000, big endian
    const std::vector<uint8_t> f = Enc({"/a", {Arg::Float(1.0f)}});
    ASSERT_EQ(f.size(), 12u);
    EXPECT_EQ(f[8], 0x3f);
    EXPECT_EQ(f[9], 0x80);
    // int64 -2 = ff..fe
    const std::vector<uint8_t> h = Enc({"/a", {Arg::Long(-2)}});
    ASSERT_EQ(h.size(), 16u);
    EXPECT_EQ(h[8], 0xff);
    EXPECT_EQ(h[15], 0xfe);
    // Strings are NUL-terminated and padded to 4: "abc" -> 4 bytes, "abcd" -> 8 bytes.
    EXPECT_EQ(Enc({"/a", {Arg::Str("abc")}}).size(), 4u + 4u + 4u);
    EXPECT_EQ(Enc({"/a", {Arg::Str("abcd")}}).size(), 4u + 4u + 8u);
    EXPECT_EQ(Enc({"/a", {Arg::Str("")}}).size(), 4u + 4u + 4u);
}

TEST(PMTrackOsc, RoundTripAllTypesAndStringLengths) {
    for (size_t len = 0; len < 12; ++len) {
        Message m{"/pm/v1/test", {Arg::Int(-7), Arg::Long(-(1LL << 40)), Arg::Float(-3.25f), Arg::Str(std::string(len, 'x')),
                                  Arg::Int(INT32_MIN), Arg::Long(INT64_MAX), Arg::Float(0.0f)}};
        const auto d = Enc(m);
        EXPECT_EQ(d.size() % 4, 0u);
        EXPECT_EQ(d.size(), EncodedSize(m));
        const auto out = MustDecode(d);
        ASSERT_EQ(out.size(), 1u);
        EXPECT_EQ(out[0].address, m.address);
        EXPECT_EQ(out[0].Tags(), "ihfsihf");
        EXPECT_EQ(out[0].args[0].i, -7);
        EXPECT_EQ(out[0].args[1].h, -(1LL << 40));
        EXPECT_FLOAT_EQ(out[0].args[2].f, -3.25f);
        EXPECT_EQ(out[0].args[3].s, std::string(len, 'x'));
        EXPECT_EQ(out[0].args[4].i, INT32_MIN);
        EXPECT_EQ(out[0].args[5].h, INT64_MAX);
    }
    // No arguments at all.
    EXPECT_EQ(MustDecode(Enc({"/ping", {}}))[0].args.size(), 0u);
}

TEST(PMTrackOsc, BundlesWithTimetagsAndNesting) {
    BundleBuilder b(0x1122334455667788ULL);
    ASSERT_TRUE(b.Add({"/a", {Arg::Int(1)}}));
    ASSERT_TRUE(b.Add({"/b", {Arg::Str("two")}}));
    const auto out = MustDecode(b.data());
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].address, "/a");
    EXPECT_EQ(out[1].args[0].s, "two");
    // Time tag is big endian at bytes 8..15.
    EXPECT_EQ(b.data()[8], 0x11);
    EXPECT_EQ(b.data()[15], 0x88);
    // A bundle inside a bundle.
    BundleBuilder outer;
    const std::vector<uint8_t> inner = b.data();
    std::vector<uint8_t> raw = outer.data();
    const uint32_t sz = static_cast<uint32_t>(inner.size());
    raw.push_back(static_cast<uint8_t>(sz >> 24)); raw.push_back(static_cast<uint8_t>(sz >> 16));
    raw.push_back(static_cast<uint8_t>(sz >> 8));  raw.push_back(static_cast<uint8_t>(sz));
    raw.insert(raw.end(), inner.begin(), inner.end());
    EXPECT_EQ(MustDecode(raw).size(), 2u);
    // An empty bundle is legal and yields no messages.
    EXPECT_EQ(MustDecode(BundleBuilder().data()).size(), 0u);
}

TEST(PMTrackOsc, EncoderRefusesInvalidMessages) {
    std::vector<uint8_t> v;
    EXPECT_FALSE(Encode({"no-slash", {}}, &v));
    EXPECT_FALSE(Encode({"/", {}}, &v));
    EXPECT_FALSE(Encode({"/has space", {}}, &v));
    EXPECT_FALSE(Encode({"/a", {Arg::Str(std::string("a\0b", 3))}}, &v));
    Arg bad;
    bad.type = 'b';
    EXPECT_FALSE(Encode({"/a", {bad}}, &v));
    EXPECT_TRUE(v.empty());
}

TEST(PMTrackOsc, MalformedPacketsAreRejected) {
    const auto good = Enc({"/pm/v1/cmd", {Arg::Str("health")}});
    ASSERT_FALSE(Fails(good));
    EXPECT_TRUE(Fails({}));                                                    // empty
    for (size_t cut = 1; cut < good.size(); ++cut)                             // every truncation
        EXPECT_TRUE(Fails(std::vector<uint8_t>(good.begin(), good.begin() + static_cast<long>(cut)))) << cut;
    {   auto d = good; d.push_back(0); EXPECT_TRUE(Fails(d)); }                // size not a multiple of 4
    {   auto d = good; d.insert(d.end(), 4, 0); EXPECT_TRUE(Fails(d)); }       // trailing bytes
    {   auto d = good; d[0] = 'x'; EXPECT_TRUE(Fails(d)); }                    // address without '/'
    {   auto d = good; d[11] = 'q'; EXPECT_TRUE(Fails(d)); }                   // address not terminated within its padding
    {   auto d = Enc({"/a", {Arg::Int(1)}}); d[4] = 'i'; EXPECT_TRUE(Fails(d)); } // type tags without the comma
    {   auto d = Enc({"/a", {Arg::Int(1)}}); d[5] = 'b'; EXPECT_TRUE(Fails(d)); } // unsupported type tag (blob)
    {   auto d = Enc({"/a", {Arg::Int(1)}}); d[5] = 'T'; EXPECT_TRUE(Fails(d)); }
    {   auto d = Enc({"/a", {Arg::Str("ab")}}); d[d.size() - 1] = 'z'; EXPECT_TRUE(Fails(d)); } // padding not NUL
    {   auto d = Enc({"/a", {Arg::Str("abcd")}}); d[d.size() - 1] = 'z'; EXPECT_TRUE(Fails(d)); } // not terminated
    // Bundle: bad element sizes, truncated header, zero-size element, element past the end.
    BundleBuilder b;
    b.Add({"/a", {Arg::Int(1)}});
    {   auto d = b.data(); d[19] = 0x7f; EXPECT_TRUE(Fails(d)); }
    {   auto d = b.data(); d[16] = 0; d[17] = 0; d[18] = 0; d[19] = 0; EXPECT_TRUE(Fails(d)); }
    {   std::vector<uint8_t> d(b.data().begin(), b.data().begin() + 12); EXPECT_TRUE(Fails(d)); }
    {   auto d = b.data(); d.pop_back(); EXPECT_TRUE(Fails(d)); }
    // Limits: oversize packet, too many arguments, deep nesting, too many messages, long string.
    EXPECT_TRUE(Fails(std::vector<uint8_t>(1404, 0)));
    {   Message m{"/a", {}}; for (int i = 0; i < 33; ++i) m.args.push_back(Arg::Int(i)); EXPECT_TRUE(Fails(Enc(m))); }
    {   DecodeLimits lim; lim.maxString = 8; EXPECT_TRUE(Fails(Enc({"/a", {Arg::Str("123456789")}}), lim)); }
    {   BundleBuilder many(1, 4000); for (int i = 0; i < 70; ++i) many.Add({"/a", {}});
        DecodeLimits lim; lim.maxPacket = 4000; EXPECT_TRUE(Fails(many.data(), lim)); }
    {   std::vector<uint8_t> d = BundleBuilder().data();
        for (int depth = 0; depth < 6; ++depth) {
            BundleBuilder wrap;
            std::vector<uint8_t> raw = wrap.data();
            const uint32_t sz = static_cast<uint32_t>(d.size());
            raw.push_back(static_cast<uint8_t>(sz >> 24)); raw.push_back(static_cast<uint8_t>(sz >> 16));
            raw.push_back(static_cast<uint8_t>(sz >> 8));  raw.push_back(static_cast<uint8_t>(sz));
            raw.insert(raw.end(), d.begin(), d.end());
            d = raw;
        }
        EXPECT_TRUE(Fails(d)); }
}

TEST(PMTrackProtocol, MessageTypeTagsAreExactlyTheFrozenV1Table) {
    const pmt_object_t o = MakeObject(3, "card.ammo");
    EXPECT_EQ(proto::MakeHello("0.1.0", "rig-a").Tags(), "sis");
    EXPECT_EQ(proto::MakeFrame(1, 2, 3).Tags(), "hhi");
    EXPECT_EQ(proto::MakeObj(o).Tags(), "isiiiiffffff");
    pmt::StatsReport r;
    EXPECT_EQ(proto::MakeStats(r).Tags(), "hhffffii");
    EXPECT_EQ(proto::MakeCmd("health").Tags(), "s");
    EXPECT_EQ(proto::MakeHello("0.1.0", "rig-a").address, "/pm/v1/hello");
    EXPECT_EQ(proto::MakeFrame(1, 2, 3).address, "/pm/v1/frame");
    EXPECT_EQ(proto::MakeObj(o).address, "/pm/v1/obj");
    EXPECT_EQ(proto::MakeStats(r).address, "/pm/v1/stats");
    EXPECT_EQ(proto::MakeCmd("x").address, "/pm/v1/cmd");
    EXPECT_EQ(proto::kProtocolVersion, 1);
}

TEST(PMTrackProtocol, ObjectAndStatsRoundTrip) {
    const pmt_object_t o = MakeObject(9, "book.generic");
    pmt_object_t back{};
    ASSERT_TRUE(proto::ParseObj(MustDecode(Enc(proto::MakeObj(o)))[0], &back));
    EXPECT_EQ(back.trackId, 9);
    EXPECT_STREQ(back.typeId, "book.generic");
    EXPECT_EQ(back.instanceId, o.instanceId);
    EXPECT_EQ(back.team, o.team);
    EXPECT_EQ(back.cls, o.cls);
    EXPECT_EQ(back.state, o.state);
    EXPECT_FLOAT_EQ(back.x_mm, o.x_mm);
    EXPECT_FLOAT_EQ(back.theta_deg, 359.0f);
    EXPECT_FLOAT_EQ(back.confidence, 0.875f);
    pmt::StatsReport r;
    r.seq = 77;
    r.deviceTimestampUs = 9000000000LL;
    r.perceptionP50Ms = 4.5f;
    r.droppedFrames = 3;
    r.deviceState = 1;
    pmt_stats_t s{};
    ASSERT_TRUE(proto::ParseStats(MustDecode(Enc(proto::MakeStats(r)))[0], &s));
    EXPECT_EQ(s.seq, 77);
    EXPECT_EQ(s.deviceTimestampUs, 9000000000LL);
    EXPECT_FLOAT_EQ(s.perceptionMs, 4.5f);
    EXPECT_EQ(s.droppedFrames, 3);
    EXPECT_EQ(s.deviceState, 1);
    // Parsers are strict about address and tags.
    EXPECT_FALSE(proto::ParseObj(proto::MakeFrame(1, 2, 3), &back));
    EXPECT_FALSE(proto::ParseFrame(proto::MakeObj(o), &r.seq, &r.deviceTimestampUs, &r.objectCount));
}

TEST(PMTrackProtocol, SnapshotBundlesNeverExceed1400BytesAndCarryEveryObjectOnce) {
    struct Case { const char* type; };
    for (const char* type : {"card.ammo", "mold.island01", "abcdefghijklmnopqrstuvwxyz01234"}) { // last = 31 chars (the maximum)
        for (int count : {0, 1, 2, 10, 11, 12, 15, 16, 20, 40, 64}) {
            std::vector<pmt_object_t> objs;
            for (int i = 0; i < count; ++i)
                objs.push_back(MakeObject(i + 1, type));
            const auto bundles = proto::BuildSnapshotBundles(555, 7777, objs.data(), count);
            ASSERT_GE(bundles.size(), 1u);
            int total = 0;
            for (const auto& b : bundles) {
                EXPECT_LE(b.size(), 1400u) << type << " x" << count;
                const auto msgs = MustDecode(b);
                ASSERT_GE(msgs.size(), 1u);
                int64_t seq, ts;
                int32_t n;
                ASSERT_TRUE(proto::ParseFrame(msgs[0], &seq, &ts, &n)); // each bundle starts with the frame message
                EXPECT_EQ(seq, 555);
                EXPECT_EQ(ts, 7777);
                EXPECT_EQ(n, count); // the TOTAL count, so a receiver knows when the snapshot is complete
                for (size_t k = 1; k < msgs.size(); ++k) {
                    pmt_object_t o;
                    ASSERT_TRUE(proto::ParseObj(msgs[k], &o));
                    EXPECT_EQ(o.trackId, total + 1); // in order, no duplicates
                    ++total;
                }
            }
            EXPECT_EQ(total, count);
            if (std::strlen(type) <= 16 && count <= 14)
                EXPECT_EQ(bundles.size(), 1u) << type << " x" << count;
            if (count <= 11)
                EXPECT_EQ(bundles.size(), 1u) << type << " x" << count; // up to 11 objects always fit in one bundle
            if (std::strlen(type) <= 12 && count <= 15)
                EXPECT_EQ(bundles.size(), 1u) << type << " x" << count; // type ids up to 12 chars: 15 objects per bundle
        }
    }
}

// --- Fuzz: >= 10k random and mutated packets must neither crash nor hang. ---
TEST(PMTrackOscFuzz, TwelveThousandRandomAndMutatedPackets) {
    std::mt19937 rng(0xC0FFEE);
    auto rnd = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    // Seed corpus: every message of the protocol, plus bundles of them.
    std::vector<std::vector<uint8_t>> corpus;
    corpus.push_back(Enc(proto::MakeCmd("health")));
    corpus.push_back(Enc(proto::MakeHello("0.1.0", "rig")));
    corpus.push_back(Enc(proto::MakeFrame(1, 2, 3)));
    corpus.push_back(Enc(proto::MakeObj(MakeObject(1, "card.ammo"))));
    corpus.push_back(Enc(proto::MakeStats(pmt::StatsReport{})));
    std::vector<pmt_object_t> objs;
    for (int i = 0; i < 9; ++i)
        objs.push_back(MakeObject(i + 1, "card.fuel"));
    corpus.push_back(proto::BuildSnapshotBundles(5, 6, objs.data(), 9)[0]);
    const auto t0 = std::chrono::steady_clock::now();
    int accepted = 0, rejected = 0;
    const int kIterations = 12000;
    for (int it = 0; it < kIterations; ++it) {
        std::vector<uint8_t> d;
        const uint32_t kind = rnd(4);
        if (kind == 0) { // pure random bytes, length 0..1500
            d.resize(rnd(1501));
            for (auto& b : d) b = static_cast<uint8_t>(rng());
        } else if (kind == 1) { // random bytes behind a valid-looking prefix
            d = corpus[rnd(static_cast<uint32_t>(corpus.size()))];
            d.resize(rnd(64) + 8);
            for (size_t i = 8; i < d.size(); ++i) d[i] = static_cast<uint8_t>(rng());
        } else { // mutations of valid packets: flips, truncation, extension, duplicated chunks, size-field attacks
            d = corpus[rnd(static_cast<uint32_t>(corpus.size()))];
            const uint32_t flips = 1 + rnd(6);
            for (uint32_t k = 0; k < flips && !d.empty(); ++k)
                d[rnd(static_cast<uint32_t>(d.size()))] ^= static_cast<uint8_t>(1u << rnd(8));
            if (rnd(3) == 0 && !d.empty()) d.resize(rnd(static_cast<uint32_t>(d.size())));
            if (rnd(4) == 0) for (uint32_t k = rnd(40); k > 0; --k) d.push_back(static_cast<uint8_t>(rng()));
            if (kind == 3 && d.size() > 24) { // overwrite a bundle element size with a hostile value
                const uint32_t evil[] = {0xffffffffu, 0x80000000u, 0x7fffffffu, 0u, 3u, 0x10000u};
                const uint32_t v = evil[rnd(6)];
                const size_t at = 16;
                d[at] = static_cast<uint8_t>(v >> 24); d[at + 1] = static_cast<uint8_t>(v >> 16);
                d[at + 2] = static_cast<uint8_t>(v >> 8); d[at + 3] = static_cast<uint8_t>(v);
            }
        }
        std::vector<Message> out;
        DecodeLimits lim;
        lim.maxPacket = 1600; // also exercise the paths beyond the 1400 limit
        const pmt::Result r = Decode(d.data(), d.size(), lim, &out);
        if (r) {
            ++accepted;
            // Whatever was accepted must be internally consistent and re-encodable.
            for (const Message& m : out) {
                std::vector<uint8_t> re;
                ASSERT_TRUE(Encode(m, &re));
                std::vector<Message> again;
                ASSERT_TRUE(Decode(re.data(), re.size(), lim, &again));
                ASSERT_EQ(again.size(), 1u);
                ASSERT_EQ(again[0].address, m.address);
                ASSERT_EQ(again[0].Tags(), m.Tags());
            }
        } else {
            ++rejected;
            ASSERT_TRUE(out.empty());
        }
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(secs, 20.0) << "decoding must stay fast (no pathological inputs)";
    EXPECT_GT(accepted, 100) << "mutations should sometimes still be valid";
    EXPECT_GT(rejected, 5000);
    RecordProperty("fuzz_iterations", kIterations);
    RecordProperty("fuzz_accepted", accepted);
    RecordProperty("fuzz_rejected", rejected);
}
