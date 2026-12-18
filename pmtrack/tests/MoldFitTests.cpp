// M4-03: mold matcher (gate, NCC sweep, 3-DOF ICP) on synthetic height maps.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Perception/DepthPerception.h"
#include "PMTrack/Perception/MoldFit.h"
#include "PMTrack/Pipeline/TrackerCore.h"

using namespace pmt;
namespace fs = std::filesystem;

namespace {

using Tri = std::array<std::array<float, 3>, 3>;

void AddBox(std::vector<Tri>* t, float x0, float x1, float y0, float y1, float z0, float z1) {
    const float X[2] = {x0, x1}, Y[2] = {y0, y1}, Z[2] = {z0, z1};
    auto v = [&](int i, int j, int k) { return std::array<float, 3>{X[i], Y[j], Z[k]}; };
    auto quad = [&](std::array<float, 3> a, std::array<float, 3> b, std::array<float, 3> c, std::array<float, 3> d) {
        t->push_back({a, b, c});
        t->push_back({a, c, d});
    };
    quad(v(0, 0, 1), v(1, 0, 1), v(1, 1, 1), v(0, 1, 1));
    quad(v(0, 0, 0), v(0, 1, 0), v(1, 1, 0), v(1, 0, 0));
    quad(v(0, 0, 0), v(1, 0, 0), v(1, 0, 1), v(0, 0, 1));
    quad(v(0, 1, 0), v(0, 1, 1), v(1, 1, 1), v(1, 1, 0));
    quad(v(0, 0, 0), v(0, 0, 1), v(0, 1, 1), v(0, 1, 0));
    quad(v(1, 0, 0), v(1, 1, 0), v(1, 1, 1), v(1, 0, 1));
}

// Asymmetric "island": a base slab, a tall tower on one side and a low wing on another.
std::vector<Tri> IslandMesh() {
    std::vector<Tri> t;
    AddBox(&t, -40, 40, -25, 25, 0, 20);
    AddBox(&t, 15, 35, 0, 20, 0, 35);
    AddBox(&t, -40, -20, 25, 45, 0, 12);
    return t;
}

// A different asymmetric shape of similar size and height: L-shaped with a tall end.
std::vector<Tri> LShapeMesh() {
    std::vector<Tri> t;
    AddBox(&t, -45, 45, -15, 15, 0, 18);
    AddBox(&t, 25, 45, -15, 45, 0, 30);
    return t;
}

// Two-fold symmetric: two equal towers on the diagonal of a square slab.
std::vector<Tri> C2Mesh() {
    std::vector<Tri> t;
    AddBox(&t, -40, 40, -25, 25, 0, 15);
    AddBox(&t, 15, 35, 5, 22, 0, 30);
    AddBox(&t, -35, -15, -22, -5, 0, 30);
    return t;
}

HeightTemplate Rasterize(const std::vector<Tri>& tris, float cell) {
    StlMesh m;
    m.tris = tris;
    TemplateOptions o;
    o.cellMm = cell;
    HeightTemplate t;
    Result r = RasterizeTopDown(m, o, 1, &t);
    EXPECT_TRUE(r) << r.message;
    return t;
}

double Sample(const HeightTemplate& t, double mx, double my) {
    const double k = t.half();
    const double fx = mx / t.cellMm + k, fy = my / t.cellMm + k;
    const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
    const double wx = fx - ix, wy = fy - iy;
    return (static_cast<double>(t.At(ix, iy)) * (1 - wx) + static_cast<double>(t.At(ix + 1, iy)) * wx) * (1 - wy) +
           (static_cast<double>(t.At(ix, iy + 1)) * (1 - wx) + static_cast<double>(t.At(ix + 1, iy + 1)) * wx) * wy;
}

std::vector<Vec2> ConvexHull(std::vector<Vec2> p) {
    std::sort(p.begin(), p.end(), [](const Vec2& a, const Vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    p.erase(std::unique(p.begin(), p.end(), [](const Vec2& a, const Vec2& b) { return a.x == b.x && a.y == b.y; }), p.end());
    if (p.size() < 3)
        return p;
    auto cross = [](const Vec2& o, const Vec2& a, const Vec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    std::vector<Vec2> h(2 * p.size());
    size_t k = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        while (k >= 2 && cross(h[k - 2], h[k - 1], p[i]) <= 0)
            --k;
        h[k++] = p[i];
    }
    for (size_t i = p.size() - 1, t = k + 1; i > 0; --i) {
        while (k >= t && cross(h[k - 2], h[k - 1], p[i - 1]) <= 0)
            --k;
        h[k++] = p[i - 1];
    }
    h.resize(k - 1);
    return h;
}

// An observed frame: a 4 mm height map with one blob, as the depth channel would deliver it.
struct Scene {
    std::vector<float> map;
    HeightMapView view;
    DepthBlob blob;
    double x = 0, y = 0, thetaDeg = 0;
};

struct SceneOptions {
    double biasMm = -2.0;     // measured heights read low
    double noiseMm = 1.0;
    double occludeFrac = 0.0; // fraction of the blob width hidden (NaN), from the +X side
    unsigned seed = 1;
};

// Renders `truth` (a fine 1 mm template) at the pose onto a 4 mm grid with a different phase.
Scene MakeScene(const HeightTemplate& truth, double x, double y, double thetaDeg, const SceneOptions& so = {}) {
    Scene s;
    s.x = x;
    s.y = y;
    s.thetaDeg = thetaDeg;
    const int cols = 160, rows = 160;
    s.map.assign(static_cast<size_t>(cols) * static_cast<size_t>(rows), 0.0f);
    s.view.h = s.map.data();
    s.view.cols = cols;
    s.view.rows = rows;
    s.view.cellMm = 4.0;
    s.view.origin = Vec2{x - 320.0 + 1.3, y - 320.0 - 0.7}; // arbitrary grid phase
    const double c = std::cos(thetaDeg * 3.14159265358979323846 / 180.0), sn = std::sin(thetaDeg * 3.14159265358979323846 / 180.0);
    std::mt19937 rng(so.seed);
    std::normal_distribution<double> noise(0.0, so.noiseMm);
    std::vector<Vec2> pts;
    double maxH = 0;
    int count = 0;
    Vec2 mn{1e9, 1e9}, mx2{-1e9, -1e9};
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < cols; ++i) {
            const Vec2 p = s.view.Centre(i, j);
            const double dx = p.x - x, dy = p.y - y;
            const double mxm = c * dx + sn * dy, mym = -sn * dx + c * dy;
            double h = Sample(truth, mxm, mym);
            if (h > 0.5) {
                h += so.biasMm + noise(rng);
                if (so.occludeFrac > 0 && mxm > (1.0 - 2.0 * so.occludeFrac) * 40.0)
                    h = std::nan("");
            }
            if (!std::isnan(h) && h < 0)
                h = 0;
            s.map[static_cast<size_t>(j) * static_cast<size_t>(cols) + static_cast<size_t>(i)] = static_cast<float>(h);
            if (!std::isnan(h) && h > 8.0) {
                ++count;
                maxH = std::max(maxH, h);
                for (double ox : {-2.0, 2.0})
                    for (double oy : {-2.0, 2.0})
                        pts.push_back(Vec2{p.x + ox, p.y + oy});
                mn.x = std::min(mn.x, p.x - 2);
                mn.y = std::min(mn.y, p.y - 2);
                mx2.x = std::max(mx2.x, p.x + 2);
                mx2.y = std::max(mx2.y, p.y + 2);
            }
        }
    s.blob.id = 0;
    s.blob.cellCount = count;
    s.blob.areaMm2 = count * 16.0;
    s.blob.maxHeightMm = maxH;
    s.blob.hull = ConvexHull(pts);
    s.blob.bboxMin = mn;
    s.blob.bboxMax = mx2;
    s.blob.rectLongMm = std::max(mx2.x - mn.x, mx2.y - mn.y);
    s.blob.rectShortMm = std::min(mx2.x - mn.x, mx2.y - mn.y);
    return s;
}

std::unique_ptr<MoldFitter> MakeFitter(bool withL = false, int c2 = 0) {
    std::vector<MoldFitter::TypeInput> in;
    MoldFitter::TypeInput a;
    a.typeId = "mold.island";
    a.tpl = Rasterize(IslandMesh(), 4.0f);
    in.push_back(std::move(a));
    if (withL) {
        MoldFitter::TypeInput b;
        b.typeId = "mold.lshape";
        b.tpl = Rasterize(LShapeMesh(), 4.0f);
        in.push_back(std::move(b));
    }
    if (c2) {
        MoldFitter::TypeInput b;
        b.typeId = "mold.c2";
        b.symmetry = 2;
        b.tpl = Rasterize(C2Mesh(), 4.0f);
        in.push_back(std::move(b));
    }
    return MoldFitter::FromTemplates(std::move(in), MoldConfig{});
}

double AngleErr(double a, double b, double period = 360.0) {
    const double d = std::fabs(std::remainder(a - b, period));
    return d;
}

} // namespace

TEST(MoldFit, RecoversPoseAtManyPositionsAndRotations) {
    const HeightTemplate fine = Rasterize(IslandMesh(), 1.0f);
    auto fitter = MakeFitter();
    struct P {
        double x, y, th;
    } poses[] = {{0, 0, 0}, {123.4, -57.8, 37.3}, {-210.2, 140.9, 123.0}, {305.5, 200.1, 211.7}, {-50.0, -300.0, 299.9}, {10.0, 10.0, 179.0}, {-400.0, 250.0, 359.0}};
    int n = 0;
    for (const P& p : poses) {
        const Scene s = MakeScene(fine, p.x, p.y, p.th, SceneOptions{-2.0, 1.0, 0.0, static_cast<unsigned>(10 + n)});
        MoldMatch m;
        std::string why;
        ASSERT_TRUE(fitter->Match(s.blob, s.view, &m, &why)) << "pose " << n << ": " << why;
        EXPECT_EQ(m.typeId, "mold.island");
        EXPECT_LT(std::hypot(m.x - p.x, m.y - p.y), 2.0) << "pose " << n << " pos err";
        EXPECT_LT(AngleErr(m.thetaDeg, p.th), 1.0) << "pose " << n << " angle err (" << m.thetaDeg << " vs " << p.th << ")";
        EXPECT_GE(m.ncc, 0.75);
        EXPECT_LE(m.icpRmsMm, 3.0);
        EXPECT_NEAR(m.heightBiasMm, -2.0, 2.0);
        ++n;
    }
}

TEST(MoldFit, FitWithMapFillsTheCandidate) {
    const HeightTemplate fine = Rasterize(IslandMesh(), 1.0f);
    auto fitter = MakeFitter();
    const Scene s = MakeScene(fine, 100.0, 50.0, 80.0);
    ObjectCandidate c;
    ASSERT_TRUE(fitter->FitWithMap(s.blob, s.view, &c));
    EXPECT_EQ(c.cls, PMT_CLASS_MOLD);
    EXPECT_EQ(c.typeId, "mold.island");
    EXPECT_NEAR(c.heightMm, 35.0, 0.5);
    EXPECT_GT(c.confidence, 0.5);
    EXPECT_LE(c.confidence, 1.0);
    EXPECT_EQ(c.blobId, 0);
    EXPECT_FALSE(fitter->Fit(s.blob, &c)); // the plain interface cannot work without the map
}

TEST(MoldFit, StaysAccurateWithPartialOcclusion) {
    const HeightTemplate fine = Rasterize(IslandMesh(), 1.0f);
    auto fitter = MakeFitter();
    // The +X quarter of the object is hidden (cells have no data), e.g. in an arm's depth shadow.
    const Scene s = MakeScene(fine, -120.0, 90.0, 64.0, SceneOptions{-2.0, 1.0, 0.25, 5});
    MoldMatch m;
    std::string why;
    ASSERT_TRUE(fitter->Match(s.blob, s.view, &m, &why)) << why;
    // The visible part biases the centroid anchor, ICP must pull it back to a few mm.
    EXPECT_LT(std::hypot(m.x - s.x, m.y - s.y), 4.0);
    EXPECT_LT(AngleErr(m.thetaDeg, s.thetaDeg), 2.5);
}

TEST(MoldFit, PicksTheRightTypeAmongSeveral) {
    const HeightTemplate island = Rasterize(IslandMesh(), 1.0f);
    const HeightTemplate lshape = Rasterize(LShapeMesh(), 1.0f);
    auto fitter = MakeFitter(true);
    {
        const Scene s = MakeScene(island, 50.0, -80.0, 150.0);
        MoldMatch m;
        ASSERT_TRUE(fitter->Match(s.blob, s.view, &m));
        EXPECT_EQ(m.typeId, "mold.island");
    }
    {
        const Scene s = MakeScene(lshape, -70.0, 120.0, 20.0);
        MoldMatch m;
        std::string why;
        ASSERT_TRUE(fitter->Match(s.blob, s.view, &m, &why)) << why;
        EXPECT_EQ(m.typeId, "mold.lshape");
        EXPECT_LT(std::hypot(m.x - s.x, m.y - s.y), 2.5);
        EXPECT_LT(AngleErr(m.thetaDeg, s.thetaDeg), 1.5);
    }
}

TEST(MoldFit, RejectsAnObjectThatIsNotAKnownMold) {
    auto fitter = MakeFitter(); // only the island is known
    const HeightTemplate lshape = Rasterize(LShapeMesh(), 1.0f);
    const Scene other = MakeScene(lshape, 0, 0, 33.0);
    MoldMatch m;
    std::string why;
    EXPECT_FALSE(fitter->Match(other.blob, other.view, &m, &why)) << "an L-shape must not be accepted as the island";
    EXPECT_FALSE(why.empty());

    // A flat book-like slab of similar footprint and height.
    std::vector<Tri> slab;
    AddBox(&slab, -60, 60, -40, 40, 0, 30);
    const Scene book = MakeScene(Rasterize(slab, 1.0f), 10, 10, 15.0);
    EXPECT_FALSE(fitter->Match(book.blob, book.view, &m, &why));
}

TEST(MoldFit, GatesRejectWrongSizeAndHeight) {
    auto fitter = MakeFitter();
    // Same shape, three times larger footprint: area gate.
    std::vector<Tri> big;
    AddBox(&big, -120, 120, -75, 75, 0, 20);
    AddBox(&big, 45, 105, 0, 60, 0, 35);
    const Scene bigScene = MakeScene(Rasterize(big, 1.0f), 0, 0, 0);
    MoldMatch m;
    std::string why;
    EXPECT_FALSE(fitter->Match(bigScene.blob, bigScene.view, &m, &why));
    EXPECT_NE(why.find("area"), std::string::npos) << why;
    // Same footprint, much lower: height gate.
    const HeightTemplate island = Rasterize(IslandMesh(), 1.0f);
    std::vector<Tri> flat;
    AddBox(&flat, -40, 40, -25, 25, 0, 12);
    AddBox(&flat, 15, 35, 0, 20, 0, 14);
    AddBox(&flat, -40, -20, 25, 45, 0, 12);
    const Scene flatScene = MakeScene(Rasterize(flat, 1.0f), 0, 0, 0);
    EXPECT_FALSE(fitter->Match(flatScene.blob, flatScene.view, &m, &why));
    (void)island;
}

TEST(MoldFit, SymmetryTypesFoldTheAngle) {
    const HeightTemplate c2 = Rasterize(C2Mesh(), 1.0f);
    std::vector<MoldFitter::TypeInput> in;
    MoldFitter::TypeInput t;
    t.typeId = "mold.c2";
    t.symmetry = 2;
    t.tpl = Rasterize(C2Mesh(), 4.0f);
    in.push_back(std::move(t));
    auto fitter = MoldFitter::FromTemplates(std::move(in), MoldConfig{});
    for (double th : {20.0, 100.0, 200.0, 310.0}) {
        const Scene s = MakeScene(c2, 30.0, -40.0, th);
        MoldMatch m;
        std::string why;
        ASSERT_TRUE(fitter->Match(s.blob, s.view, &m, &why)) << th << ": " << why;
        EXPECT_GE(m.thetaDeg, 0.0);
        EXPECT_LT(m.thetaDeg, 180.0);
        EXPECT_LT(AngleErr(m.thetaDeg, th, 180.0), 1.5) << th;
        EXPECT_LT(std::hypot(m.x - s.x, m.y - s.y), 2.5) << th;
    }
}

TEST(MoldFit, DeclinesGracefullyOnBadInput) {
    auto fitter = MakeFitter();
    const HeightTemplate fine = Rasterize(IslandMesh(), 1.0f);
    Scene s = MakeScene(fine, 0, 0, 0);
    MoldMatch m;
    std::string why;
    HeightMapView none;
    EXPECT_FALSE(fitter->Match(s.blob, none, &m, &why));
    // Blob entirely outside the map.
    DepthBlob far = s.blob;
    far.bboxMin = Vec2{1e6, 1e6};
    far.bboxMax = Vec2{1e6 + 10, 1e6 + 10};
    EXPECT_FALSE(fitter->Match(far, s.view, &m, &why));
    // A tiny blob: too few footprint cells.
    std::vector<Tri> tiny;
    AddBox(&tiny, -8, 8, -8, 8, 0, 20);
    const Scene t = MakeScene(Rasterize(tiny, 1.0f), 0, 0, 0);
    EXPECT_FALSE(fitter->Match(t.blob, t.view, &m, &why));
    // No types at all.
    auto empty = MoldFitter::FromTemplates({}, MoldConfig{});
    EXPECT_FALSE(empty->Match(s.blob, s.view, &m, &why));
    EXPECT_EQ(empty->typeCount(), 0u);
    // All-NaN patch.
    std::fill(s.map.begin(), s.map.end(), std::nanf(""));
    EXPECT_FALSE(fitter->Match(s.blob, s.view, &m, &why));
}

TEST(MoldFit, MatchingIsDeterministicAndFast) {
    const HeightTemplate fine = Rasterize(IslandMesh(), 1.0f);
    auto fitter = MakeFitter(true, 1);
    const Scene s = MakeScene(fine, 77.0, -33.0, 250.0);
    MoldMatch a, b;
    ASSERT_TRUE(fitter->Match(s.blob, s.view, &a));
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_TRUE(fitter->Match(s.blob, s.view, &b));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_EQ(a.x, b.x);
    EXPECT_EQ(a.y, b.y);
    EXPECT_EQ(a.thetaDeg, b.thetaDeg);
    EXPECT_EQ(a.typeId, b.typeId);
    std::cout << "[ INFO ] mold match with 3 types: " << ms << " ms\n";
    EXPECT_LT(ms, 250.0); // generous: Release builds take a few ms; guards against accidental O(n^2) blowups
}

TEST(MoldFit, CreateLoadsCatalogueTemplatesAndSkipsBrokenOnes) {
    const fs::path dir = fs::temp_directory_path() / ("pmtrack_moldfit_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir / "mold.good");
    fs::create_directories(dir / "mold.bad");
    auto writeStl = [](const fs::path& p, const std::vector<Tri>& tris) {
        std::ofstream f(p, std::ios::binary);
        std::vector<char> hdr(80, 0);
        f.write(hdr.data(), 80);
        const uint32_t n = static_cast<uint32_t>(tris.size());
        f.write(reinterpret_cast<const char*>(&n), 4);
        for (const Tri& t : tris) {
            const float nrm[3] = {0, 0, 0};
            f.write(reinterpret_cast<const char*>(nrm), 12);
            for (const auto& v : t)
                f.write(reinterpret_cast<const char*>(v.data()), 12);
            const uint16_t attr = 0;
            f.write(reinterpret_cast<const char*>(&attr), 2);
        }
    };
    auto writeObj = [](const fs::path& p, const std::string& id) {
        std::ofstream(p) << R"({"schema":"pmartgen.object/1","typeId":")" << id
                         << R"(","class":"mold","displayName":"T","status":"draft","sizeMm":[80,50],"heightMm":35,)"
                         << R"("outline":[[-40,-25],[40,-25],[40,25],[-40,25]],"model":"model.stl","symmetry":"none","canonicalX":"+x"})";
    };
    writeStl(dir / "mold.good" / "model.stl", IslandMesh());
    writeObj(dir / "mold.good" / "object.json", "mold.good");
    std::ofstream(dir / "mold.bad" / "model.stl") << "this is not an stl";
    writeObj(dir / "mold.bad" / "object.json", "mold.bad");

    Catalog cat;
    ASSERT_TRUE(Catalog::LoadDir(dir.string(), &cat));
    std::unique_ptr<MoldFitter> f;
    std::vector<std::string> warnings;
    TemplateOptions o;
    o.writeCache = false;
    ASSERT_TRUE(MoldFitter::Create(cat, o, MoldConfig{}, &f, &warnings));
    EXPECT_EQ(f->typeCount(), 1u);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("mold.bad"), std::string::npos);
    EXPECT_FALSE(fs::exists(dir / "mold.good" / "template_4mm.bin")) << "runtime must not write the cache";

    // DepthPerception puts the mold fitter in front of the book fitter.
    std::shared_ptr<const RigContext> rig;
    ASSERT_TRUE(RigContext::Load(std::string(PMTRACK_TEST_DATA_DIR) + "/rigs/sim-pooltable-8ft.json", &rig));
    std::unique_ptr<DepthPerception> withMold, without;
    ASSERT_TRUE(DepthPerception::Create(rig->frame, rig->profile.playArea, &cat, {}, &withMold));
    ASSERT_TRUE(DepthPerception::Create(rig->frame, rig->profile.playArea, nullptr, {}, &without));
    EXPECT_EQ(without->fitterCount(), 1u);
    EXPECT_EQ(withMold->fitterCount(), 2u);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST(MoldFit, AccuracyOverRandomPoses) {
    const HeightTemplate fine = Rasterize(IslandMesh(), 1.0f);
    auto fitter = MakeFitter();
    std::mt19937 rng(2024);
    std::uniform_real_distribution<double> ux(-350, 350), uy(-250, 250), uth(0, 360);
    constexpr int N = 60;
    int found = 0;
    double maxPos = 0, sumPos = 0, maxAng = 0, sumAng = 0;
    for (int i = 0; i < N; ++i) {
        const double x = ux(rng), y = uy(rng), th = uth(rng);
        const Scene s = MakeScene(fine, x, y, th, SceneOptions{-2.0 + 0.1 * (i % 5), 1.0, 0.0, static_cast<unsigned>(100 + i)});
        MoldMatch m;
        if (!fitter->Match(s.blob, s.view, &m))
            continue;
        ++found;
        const double pe = std::hypot(m.x - x, m.y - y), ae = AngleErr(m.thetaDeg, th);
        maxPos = std::max(maxPos, pe);
        sumPos += pe;
        maxAng = std::max(maxAng, ae);
        sumAng += ae;
    }
    std::cout << "[ INFO ] " << found << "/" << N << " found; position error mean " << sumPos / found << " max " << maxPos
              << " mm; angle error mean " << sumAng / found << " max " << maxAng << " deg\n";
    EXPECT_EQ(found, N);
    EXPECT_LT(maxPos, 2.0);
    EXPECT_LT(maxAng, 1.5);
}
