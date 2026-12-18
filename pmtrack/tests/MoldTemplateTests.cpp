// M4-02: STL -> height-map template generator and cache.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Catalog/MoldTemplate.h"

using namespace pmt;
namespace fs = std::filesystem;

namespace {

using Tri = std::array<std::array<float, 3>, 3>;

// Temp folder removed on destruction (tests must not leak into %TEMP%).
class TempDir {
public:
    TempDir() {
        static std::atomic<int> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() / ("pmtrack_tpl_" + std::to_string(stamp) + "_" + std::to_string(counter++));
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

// Axis-aligned box [x0,x1] x [y0,y1] x [z0,z1] as 12 triangles.
std::vector<Tri> Box(float x0, float x1, float y0, float y1, float z0, float z1) {
    const float X[2] = {x0, x1}, Y[2] = {y0, y1}, Z[2] = {z0, z1};
    auto v = [&](int i, int j, int k) { return std::array<float, 3>{X[i], Y[j], Z[k]}; };
    std::vector<Tri> t;
    auto quad = [&](std::array<float, 3> a, std::array<float, 3> b, std::array<float, 3> c, std::array<float, 3> d) {
        t.push_back({a, b, c});
        t.push_back({a, c, d});
    };
    quad(v(0, 0, 1), v(1, 0, 1), v(1, 1, 1), v(0, 1, 1)); // top
    quad(v(0, 0, 0), v(0, 1, 0), v(1, 1, 0), v(1, 0, 0)); // bottom
    quad(v(0, 0, 0), v(1, 0, 0), v(1, 0, 1), v(0, 0, 1)); // -y
    quad(v(0, 1, 0), v(0, 1, 1), v(1, 1, 1), v(1, 1, 0)); // +y
    quad(v(0, 0, 0), v(0, 0, 1), v(0, 1, 1), v(0, 1, 0)); // -x
    quad(v(1, 0, 0), v(1, 1, 0), v(1, 1, 1), v(1, 0, 1)); // +x
    return t;
}

// Ramp: top surface z = hMax * (x - x0) / (x1 - x0), flat base at z = 0.
std::vector<Tri> Ramp(float x0, float x1, float y0, float y1, float hMax) {
    std::vector<Tri> t;
    t.push_back({{{x0, y0, 0}, {x1, y0, hMax}, {x1, y1, hMax}}});
    t.push_back({{{x0, y0, 0}, {x1, y1, hMax}, {x0, y1, 0}}});
    t.push_back({{{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}}});
    t.push_back({{{x0, y0, 0}, {x1, y1, 0}, {x0, y1, 0}}});
    return t;
}

std::vector<uint8_t> BinaryStl(const std::vector<Tri>& tris) {
    std::vector<uint8_t> b(80, 0);
    const uint32_t n = static_cast<uint32_t>(tris.size());
    b.resize(84);
    std::memcpy(b.data() + 80, &n, 4);
    for (const Tri& tr : tris) {
        const float normal[3] = {0, 0, 0};
        const size_t at = b.size();
        b.resize(at + 50, 0);
        std::memcpy(b.data() + at, normal, 12);
        for (int v = 0; v < 3; ++v)
            std::memcpy(b.data() + at + 12 + 12 * static_cast<size_t>(v), tr[static_cast<size_t>(v)].data(), 12);
    }
    return b;
}

std::vector<uint8_t> AsciiStl(const std::vector<Tri>& tris) {
    std::ostringstream o;
    o.precision(9);
    o << "solid test\n";
    for (const Tri& tr : tris) {
        o << " facet normal 0 0 0\n  outer loop\n";
        for (const auto& v : tr)
            o << "   vertex " << v[0] << " " << v[1] << " " << v[2] << "\n";
        o << "  endloop\n endfacet\n";
    }
    o << "endsolid test\n";
    const std::string s = o.str();
    return std::vector<uint8_t>(s.begin(), s.end());
}

void WriteBytes(const fs::path& p, const std::vector<uint8_t>& b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

std::vector<uint8_t> ReadBytes(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// A one-mold catalogue in a temp folder; returns the loaded ObjectType.
struct MoldFixture {
    TempDir dir;
    ObjectType type;
    fs::path objDir;

    explicit MoldFixture(const std::vector<uint8_t>& stl, double heightMm = 15.0, const std::string& model = "model.stl") {
        objDir = dir.path() / "mold.test";
        fs::create_directories(objDir);
        if (!stl.empty())
            WriteBytes(objDir / "model.stl", stl);
        std::ostringstream j;
        j << R"({"schema":"pmartgen.object/1","typeId":"mold.test","class":"mold","displayName":"Test","status":"draft",)"
          << R"("sizeMm":[40,20],"heightMm":)" << heightMm
          << R"(,"outline":[[-20,-10],[20,-10],[20,10],[-20,10]],"model":")" << model
          << R"(","symmetry":"none","canonicalX":"+x"})";
        std::ofstream(objDir / "object.json") << j.str();
        Catalog cat;
        const Result r = Catalog::LoadDir(dir.path().string(), &cat);
        EXPECT_TRUE(r) << r.message;
        if (r)
            type = *cat.FindType("mold.test");
    }
};

TemplateOptions Opts() {
    TemplateOptions o;
    o.cellMm = 4.0f;
    return o;
}

HeightTemplate Raster(const std::vector<Tri>& tris, TemplateOptions o = Opts(), Result* res = nullptr) {
    StlMesh m;
    m.tris = tris;
    HeightTemplate t;
    Result r = RasterizeTopDown(m, o, 1234, &t);
    if (res)
        *res = r;
    return t;
}

} // namespace

TEST(MoldTemplate, BoxHeightsFootprintAndGridSize) {
    // 40 x 20 x 15 box centred on the origin: furthest vertex at sqrt(20^2+10^2) = 22.4 mm.
    const HeightTemplate t = Raster(Box(-20, 20, -10, 10, 0, 15));
    EXPECT_EQ(t.n, 2 * (6 + 1) + 1); // K = ceil(22.4/4) + 1 = 7
    EXPECT_EQ(t.n % 2, 1);
    const int K = t.half();
    EXPECT_FLOAT_EQ(t.At(K, K), 15.0f);          // origin cell
    EXPECT_FLOAT_EQ(t.At(K + 4, K + 2), 15.0f);  // (16, 8) mm inside
    EXPECT_FLOAT_EQ(t.At(K + 6, K), 0.0f);       // (24, 0) mm outside
    EXPECT_FLOAT_EQ(t.At(K, K + 4), 0.0f);       // (0, 16) mm outside
    EXPECT_FLOAT_EQ(t.maxHeightMm, 15.0f);
    // Footprint 800 mm2 sampled on a 4 mm grid: within one boundary ring of cells.
    EXPECT_NEAR(t.footprintAreaMm2, 800.0f, 2.0f * (40.0f + 20.0f) * 4.0f / 2.0f);
    EXPECT_EQ(t.At(-1, 0), 0.0f);   // outside the grid reads as 0
    EXPECT_EQ(t.At(0, t.n), 0.0f);
}

TEST(MoldTemplate, RampHeightsFollowTheSurface) {
    const HeightTemplate t = Raster(Ramp(-20, 20, -10, 10, 20));
    const int K = t.half();
    for (int ix = -4; ix <= 4; ++ix) {
        const float x = static_cast<float>(ix) * 4.0f;
        const float expected = 20.0f * (x + 20.0f) / 40.0f;
        EXPECT_NEAR(t.At(K + ix, K), expected, 0.01f) << "x=" << x;
    }
    EXPECT_NEAR(t.maxHeightMm, 20.0f, 0.01f);
}

TEST(MoldTemplate, AsciiAndBinaryGiveTheSameTemplate) {
    const auto tris = Ramp(-20, 20, -10, 10, 20);
    StlMesh a, b;
    ASSERT_TRUE(LoadStl(BinaryStl(tris), &a));
    ASSERT_TRUE(LoadStl(AsciiStl(tris), &b));
    ASSERT_EQ(a.tris.size(), b.tris.size());
    HeightTemplate ta, tb;
    ASSERT_TRUE(RasterizeTopDown(a, Opts(), 1, &ta));
    ASSERT_TRUE(RasterizeTopDown(b, Opts(), 1, &tb));
    EXPECT_EQ(ta.h, tb.h);
}

TEST(MoldTemplate, TriangleOrderDoesNotMatter) {
    auto tris = Box(-20, 20, -10, 10, 0, 15);
    const HeightTemplate ref = Raster(tris);
    std::mt19937 rng(7);
    std::shuffle(tris.begin(), tris.end(), rng);
    EXPECT_EQ(Raster(tris).h, ref.h);
}

TEST(MoldTemplate, BaseMustSitOnZeroUnlessGrounded) {
    Result r;
    Raster(Box(-20, 20, -10, 10, 5, 20), Opts(), &r);
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("base"), std::string::npos);

    TemplateOptions o = Opts();
    o.ground = true;
    const HeightTemplate g = Raster(Box(-20, 20, -10, 10, 5, 20), o, &r);
    ASSERT_TRUE(r);
    EXPECT_FLOAT_EQ(g.maxHeightMm, 15.0f);
    EXPECT_EQ(g.h, Raster(Box(-20, 20, -10, 10, 0, 15)).h);

    // 0.4 mm below the table is within tolerance and clamps to 0 (no negative heights).
    const HeightTemplate tol = Raster(Box(-20, 20, -10, 10, -0.4f, 15), Opts(), &r);
    ASSERT_TRUE(r);
    for (float v : tol.h)
        EXPECT_GE(v, 0.0f);
}

TEST(MoldTemplate, ModelTooLowToSeeIsRejected) {
    Result r;
    Raster(Box(-20, 20, -10, 10, 0, 5), Opts(), &r);
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("depth channel"), std::string::npos);
}

TEST(MoldTemplate, BadCellSizeIsRejected) {
    TemplateOptions o = Opts();
    Result r;
    o.cellMm = 0.5f;
    Raster(Box(-20, 20, -10, 10, 0, 15), o, &r);
    EXPECT_FALSE(r);
    o.cellMm = 25.0f;
    Raster(Box(-20, 20, -10, 10, 0, 15), o, &r);
    EXPECT_FALSE(r);
}

TEST(MoldTemplate, MalformedStlIsRejected) {
    StlMesh m;
    EXPECT_FALSE(LoadStl({}, &m));
    EXPECT_FALSE(LoadStl(std::vector<uint8_t>(10, 'x'), &m));
    std::vector<uint8_t> trunc = BinaryStl(Box(-20, 20, -10, 10, 0, 15));
    trunc.resize(trunc.size() - 7); // size no longer matches the triangle count
    EXPECT_FALSE(LoadStl(trunc, &m));
    std::vector<uint8_t> nan = BinaryStl(Box(-20, 20, -10, 10, 0, 15));
    const float bad = std::nanf("");
    std::memcpy(nan.data() + 84 + 12, &bad, 4); // first vertex x
    Result r = LoadStl(nan, &m);
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("non-finite"), std::string::npos);
    std::vector<uint8_t> huge = BinaryStl(Box(-20, 20, -10, 10, 0, 15));
    const float big = 1e9f;
    std::memcpy(huge.data() + 84 + 12, &big, 4);
    EXPECT_FALSE(LoadStl(huge, &m));
    // A binary header claiming millions of triangles in a tiny file falls through to "not an STL".
    std::vector<uint8_t> lie(84, 0);
    const uint32_t cnt = 4000000000u;
    std::memcpy(lie.data() + 80, &cnt, 4);
    EXPECT_FALSE(LoadStl(lie, &m));
    // ASCII with a broken number and with a vertex count not divisible by 3.
    const std::string a1 = "solid x\nfacet normal 0 0 0\nouter loop\nvertex 1 2 abc\nvertex 0 0 0\nvertex 1 1 1\nendloop\nendfacet\n";
    EXPECT_FALSE(LoadStl(std::vector<uint8_t>(a1.begin(), a1.end()), &m));
    const std::string a2 = "solid x\nfacet normal 0 0 0\nouter loop\nvertex 1 2 3\nvertex 0 0 0\nendloop\nendfacet\n";
    EXPECT_FALSE(LoadStl(std::vector<uint8_t>(a2.begin(), a2.end()), &m));
}

TEST(MoldTemplate, SerializeRoundTripAndCorruptionDetection) {
    const HeightTemplate t = Raster(Ramp(-20, 20, -10, 10, 20));
    const std::vector<uint8_t> bytes = SerializeTemplate(t);
    EXPECT_EQ(bytes.size(), 40u + 4u * static_cast<size_t>(t.n) * static_cast<size_t>(t.n));
    HeightTemplate back;
    ASSERT_TRUE(ParseTemplate(bytes, &back));
    EXPECT_EQ(back.n, t.n);
    EXPECT_EQ(back.cellMm, t.cellMm);
    EXPECT_EQ(back.sourceHash, t.sourceHash);
    EXPECT_EQ(back.h, t.h);
    EXPECT_EQ(SerializeTemplate(back), bytes); // byte-stable

    HeightTemplate x;
    auto badMagic = bytes;
    badMagic[0] = 'X';
    EXPECT_FALSE(ParseTemplate(badMagic, &x));
    auto shortFile = bytes;
    shortFile.pop_back();
    EXPECT_FALSE(ParseTemplate(shortFile, &x));
    auto evenN = bytes;
    const uint32_t even = 14;
    std::memcpy(evenN.data() + 12, &even, 4);
    EXPECT_FALSE(ParseTemplate(evenN, &x));
    auto nanH = bytes;
    const float nanf = std::nanf("");
    std::memcpy(nanH.data() + 40, &nanf, 4);
    EXPECT_FALSE(ParseTemplate(nanH, &x));
    auto negH = bytes;
    const float neg = -3.0f;
    std::memcpy(negH.data() + 40, &neg, 4);
    EXPECT_FALSE(ParseTemplate(negH, &x));
    auto badVer = bytes;
    const uint32_t v2 = 2;
    std::memcpy(badVer.data() + 8, &v2, 4);
    EXPECT_FALSE(ParseTemplate(badVer, &x));
    EXPECT_FALSE(ParseTemplate({}, &x));
}

TEST(MoldTemplate, HashDependsOnBytesAndParameters) {
    const auto stl = BinaryStl(Box(-20, 20, -10, 10, 0, 15));
    TemplateOptions a = Opts(), b = Opts(), c = Opts();
    b.cellMm = 2.0f;
    c.ground = true;
    const uint64_t ha = TemplateSourceHash(stl, a);
    EXPECT_EQ(ha, TemplateSourceHash(stl, a));
    EXPECT_NE(ha, TemplateSourceHash(stl, b));
    EXPECT_NE(ha, TemplateSourceHash(stl, c));
    auto stl2 = stl;
    stl2.back() ^= 1;
    EXPECT_NE(ha, TemplateSourceHash(stl2, a));
}

TEST(MoldTemplate, FileNamesPerCellSize) {
    EXPECT_EQ(TemplateFileName(4.0f), "template_4mm.bin");
    EXPECT_EQ(TemplateFileName(2.5f), "template_2.5mm.bin");
}

TEST(MoldTemplateCache, GeneratesOnceThenReusesAndRegeneratesWhenStale) {
    MoldFixture fx(BinaryStl(Box(-20, 20, -10, 10, 0, 15)));
    HeightTemplate t1, t2, t3;
    TemplateReport r1, r2, r3;
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t1, &r1)) << "first";
    EXPECT_TRUE(r1.regenerated);
    EXPECT_TRUE(fs::exists(fx.objDir / "template_4mm.bin"));
    EXPECT_FALSE(fs::exists(fx.objDir / "template_4mm.bin.tmp"));

    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t2, &r2));
    EXPECT_FALSE(r2.regenerated);
    EXPECT_EQ(t1.h, t2.h);

    // Edit the STL (taller): the cache is stale and is regenerated with the new heights.
    WriteBytes(fx.objDir / "model.stl", BinaryStl(Box(-20, 20, -10, 10, 0, 25)));
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t3, &r3));
    EXPECT_TRUE(r3.regenerated);
    EXPECT_FLOAT_EQ(t3.maxHeightMm, 25.0f);

    // A corrupted template file is regenerated, not trusted.
    WriteBytes(fx.objDir / "template_4mm.bin", std::vector<uint8_t>(100, 7));
    HeightTemplate t4;
    TemplateReport r4;
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t4, &r4));
    EXPECT_TRUE(r4.regenerated);
    EXPECT_EQ(t4.h, t3.h);
}

TEST(MoldTemplateCache, RegenerationIsByteIdentical) {
    MoldFixture fx(BinaryStl(Ramp(-20, 20, -10, 10, 20)), 20.0);
    HeightTemplate t;
    TemplateReport r;
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t, &r));
    const auto first = ReadBytes(fx.objDir / "template_4mm.bin");
    TemplateOptions force = Opts();
    force.force = true;
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, force, &t, &r));
    EXPECT_TRUE(r.regenerated);
    EXPECT_EQ(ReadBytes(fx.objDir / "template_4mm.bin"), first);
}

TEST(MoldTemplateCache, CheckOnlyNeverWrites) {
    MoldFixture fx(BinaryStl(Box(-20, 20, -10, 10, 0, 15)));
    TemplateOptions check = Opts();
    check.checkOnly = true;
    HeightTemplate t;
    TemplateReport r;
    Result res = LoadOrGenerateTemplate(fx.type, check, &t, &r);
    EXPECT_FALSE(res);
    EXPECT_NE(res.message.find("out of date"), std::string::npos);
    EXPECT_FALSE(fs::exists(fx.objDir / "template_4mm.bin"));
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t, &r));
    EXPECT_TRUE(LoadOrGenerateTemplate(fx.type, check, &t, &r)); // now current
    WriteBytes(fx.objDir / "model.stl", BinaryStl(Box(-20, 20, -10, 10, 0, 30)));
    EXPECT_FALSE(LoadOrGenerateTemplate(fx.type, check, &t, &r)); // stale
}

TEST(MoldTemplateCache, DifferentCellSizesUseDifferentFiles) {
    MoldFixture fx(BinaryStl(Box(-20, 20, -10, 10, 0, 15)));
    HeightTemplate t4, t2;
    TemplateReport r;
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t4, &r));
    TemplateOptions o2 = Opts();
    o2.cellMm = 2.0f;
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, o2, &t2, &r));
    EXPECT_TRUE(fs::exists(fx.objDir / "template_4mm.bin"));
    EXPECT_TRUE(fs::exists(fx.objDir / "template_2mm.bin"));
    EXPECT_GT(t2.n, t4.n);
}

TEST(MoldTemplateCache, ReportsHeightMismatchWithObjectJson) {
    MoldFixture fx(BinaryStl(Box(-20, 20, -10, 10, 0, 15)), 40.0); // object.json claims 40 mm
    HeightTemplate t;
    TemplateReport r;
    ASSERT_TRUE(LoadOrGenerateTemplate(fx.type, Opts(), &t, &r));
    ASSERT_EQ(r.warnings.size(), 1u);
    EXPECT_NE(r.warnings[0].find("heightMm"), std::string::npos);
}

TEST(MoldTemplateCache, RejectsUnsafeOrMissingModels) {
    MoldFixture ok(BinaryStl(Box(-20, 20, -10, 10, 0, 15)));
    HeightTemplate t;
    ObjectType bad = ok.type;
    bad.model = "../outside.stl";
    EXPECT_FALSE(LoadOrGenerateTemplate(bad, Opts(), &t));
    bad.model = (fs::absolute(ok.objDir / "model.stl")).string();
    EXPECT_FALSE(LoadOrGenerateTemplate(bad, Opts(), &t));
    bad.model = "missing.stl";
    EXPECT_FALSE(LoadOrGenerateTemplate(bad, Opts(), &t));
    bad.model = "";
    Result r = LoadOrGenerateTemplate(bad, Opts(), &t);
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("no model"), std::string::npos);
    ObjectType card = ok.type;
    card.cls = 0;
    EXPECT_FALSE(LoadOrGenerateTemplate(card, Opts(), &t));
    ObjectType noDir = ok.type;
    noDir.dirPath.clear();
    EXPECT_FALSE(LoadOrGenerateTemplate(noDir, Opts(), &t));
}

TEST(MoldTemplateCache, BrokenStlReportsTheTypeAndFile) {
    MoldFixture fx(std::vector<uint8_t>(200, 'z'));
    HeightTemplate t;
    Result r = LoadOrGenerateTemplate(fx.type, Opts(), &t);
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("mold.test"), std::string::npos);
    EXPECT_NE(r.message.find("model.stl"), std::string::npos);
    EXPECT_FALSE(fs::exists(fx.objDir / "template_4mm.bin"));
}

TEST(MoldTemplate, HistogramSumsToOneOverTheFootprint) {
    const HeightTemplate t = Raster(Ramp(-20, 20, -10, 10, 20));
    const std::vector<float> h = HeightHistogram(t, 5.0f, 4);
    ASSERT_EQ(h.size(), 4u);
    float sum = 0;
    for (float v : h)
        sum += v;
    EXPECT_NEAR(sum, 1.0f, 1e-5f);
    EXPECT_TRUE(HeightHistogram(t, 0.0f, 4).size() == 4u);
    EXPECT_TRUE(HeightHistogram(t, 5.0f, 0).empty());
}
