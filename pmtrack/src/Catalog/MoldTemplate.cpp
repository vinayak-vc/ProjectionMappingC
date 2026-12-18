/**
 * @file MoldTemplate.cpp
 * @brief STL parsing, top-down rasterisation and the template cache (M4-02).
 */
#include "PMTrack/Catalog/MoldTemplate.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

static_assert(std::endian::native == std::endian::little, "template files are little-endian");

namespace pmt {

namespace {

constexpr size_t kMaxStlBytes = 256u * 1024u * 1024u;
constexpr size_t kMaxTriangles = 5000000u;
constexpr float kMaxCoordMm = 10000.0f; // 10 m: anything larger is not a tabletop mold
constexpr uint32_t kFormatVersion = 1;
constexpr size_t kHeaderBytes = 40;
constexpr char kMagic[8] = {'P', 'M', 'T', 'P', 'L', 'T', '0', '1'};
constexpr float kBaseToleranceMm = 0.5f;

bool Finite3(const std::array<float, 3>& v) {
    for (float c : v)
        if (!std::isfinite(c) || std::fabs(c) > kMaxCoordMm)
            return false;
    return true;
}

uint64_t Fnv1a(uint64_t h, const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

void PutU32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFu));
}
void PutU64(std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; ++i)
        b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFu));
}
void PutF32(std::vector<uint8_t>& b, float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    PutU32(b, u);
}
uint32_t GetU32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
uint64_t GetU64(const uint8_t* p) {
    uint64_t v = 0;
    std::memcpy(&v, p, 8);
    return v;
}
float GetF32(const uint8_t* p) {
    float f = 0;
    std::memcpy(&f, p, 4);
    return f;
}

bool ReadFile(const std::filesystem::path& p, std::vector<uint8_t>* out, std::string* err) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec) {
        *err = "cannot read " + p.string() + ": " + ec.message();
        return false;
    }
    if (size > kMaxStlBytes) {
        *err = p.string() + ": file too large";
        return false;
    }
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        *err = "cannot open " + p.string();
        return false;
    }
    out->resize(static_cast<size_t>(size));
    if (size > 0)
        f.read(reinterpret_cast<char*>(out->data()), static_cast<std::streamsize>(size));
    if (!f && size > 0) {
        *err = "short read on " + p.string();
        return false;
    }
    return true;
}

// Only plain relative paths inside the object folder are allowed.
bool SafeRelative(const std::string& rel) {
    if (rel.empty())
        return false;
    std::filesystem::path p(rel);
    if (p.is_absolute() || p.has_root_name() || p.has_root_directory())
        return false;
    for (const auto& part : p)
        if (part == "..")
            return false;
    return true;
}

} // namespace

// ---------------------------------------------------------------------------------------------
Result LoadStl(const std::vector<uint8_t>& bytes, StlMesh* out) {
    if (bytes.size() > kMaxStlBytes)
        return Result::Fail("STL too large");
    StlMesh mesh;
    // Binary: 80-byte header, u32 count, 50 bytes per triangle (exact size match).
    bool binary = false;
    uint32_t count = 0;
    if (bytes.size() >= 84) {
        count = GetU32(bytes.data() + 80);
        binary = (84ull + 50ull * count == bytes.size());
    }
    if (binary) {
        if (count == 0)
            return Result::Fail("STL has no triangles");
        if (count > kMaxTriangles)
            return Result::Fail("STL has too many triangles");
        mesh.tris.resize(count);
        const uint8_t* p = bytes.data() + 84;
        for (uint32_t i = 0; i < count; ++i, p += 50) {
            for (int v = 0; v < 3; ++v)
                for (int c = 0; c < 3; ++c)
                    mesh.tris[i][static_cast<size_t>(v)][static_cast<size_t>(c)] =
                        GetF32(p + 12 + 12 * v + 4 * c);
            for (const auto& vert : mesh.tris[i])
                if (!Finite3(vert))
                    return Result::Fail("STL has a non-finite or out-of-range vertex (triangle " +
                                        std::to_string(i) + ")");
        }
        *out = std::move(mesh);
        return Result::Ok();
    }
    // ASCII.
    const std::string text(bytes.begin(), bytes.end());
    if (text.find("facet") == std::string::npos || text.find("vertex") == std::string::npos)
        return Result::Fail("not an STL file (neither binary size match nor ASCII facets)");
    std::istringstream in(text);
    std::string tok;
    std::vector<std::array<float, 3>> verts;
    while (in >> tok) {
        if (tok == "vertex") {
            std::array<float, 3> v{};
            std::string a, b, c;
            if (!(in >> a >> b >> c))
                return Result::Fail("ASCII STL: truncated vertex");
            char* end = nullptr;
            for (int i = 0; i < 3; ++i) {
                const std::string& s = i == 0 ? a : (i == 1 ? b : c);
                const double d = std::strtod(s.c_str(), &end);
                if (end == s.c_str() || *end != '\0')
                    return Result::Fail("ASCII STL: bad number '" + s + "'");
                v[static_cast<size_t>(i)] = static_cast<float>(d);
            }
            if (!Finite3(v))
                return Result::Fail("ASCII STL: non-finite or out-of-range vertex");
            verts.push_back(v);
            if (verts.size() / 3 > kMaxTriangles)
                return Result::Fail("STL has too many triangles");
        }
    }
    if (verts.empty() || verts.size() % 3 != 0)
        return Result::Fail("ASCII STL: vertex count is not a multiple of 3");
    mesh.tris.resize(verts.size() / 3);
    for (size_t i = 0; i < mesh.tris.size(); ++i)
        mesh.tris[i] = {verts[3 * i], verts[3 * i + 1], verts[3 * i + 2]};
    *out = std::move(mesh);
    return Result::Ok();
}

// ---------------------------------------------------------------------------------------------
Result RasterizeTopDown(const StlMesh& mesh, const TemplateOptions& opt, uint64_t sourceHash,
                        HeightTemplate* out, std::vector<std::string>* warnings) {
    if (!(opt.cellMm >= 1.0f && opt.cellMm <= 20.0f))
        return Result::Fail("cellMm must be within 1..20");
    if (mesh.tris.empty())
        return Result::Fail("mesh has no triangles");

    double minZ = 1e30, maxZ = -1e30, maxR2 = 0.0;
    for (const auto& t : mesh.tris)
        for (const auto& v : t) {
            minZ = std::min(minZ, static_cast<double>(v[2]));
            maxZ = std::max(maxZ, static_cast<double>(v[2]));
            maxR2 = std::max(maxR2, static_cast<double>(v[0]) * v[0] + static_cast<double>(v[1]) * v[1]);
        }
    double shift = 0.0;
    if (std::fabs(minZ) > static_cast<double>(kBaseToleranceMm)) {
        if (!opt.ground)
            return Result::Fail("the model's base is at z = " + std::to_string(minZ) +
                                " mm; export it with the base on z = 0 (or generate with ground=true)");
        shift = -minZ;
        if (warnings)
            warnings->push_back("model grounded: shifted by " + std::to_string(shift) + " mm");
    }
    const double cell = static_cast<double>(opt.cellMm);
    const double radius = std::sqrt(maxR2);
    const int K = static_cast<int>(std::ceil(radius / cell)) + 1;
    if (K > 2000)
        return Result::Fail("model too large for the template grid");
    const int n = 2 * K + 1;

    HeightTemplate t;
    t.n = n;
    t.cellMm = opt.cellMm;
    t.sourceHash = sourceHash;
    t.h.assign(static_cast<size_t>(n) * static_cast<size_t>(n), 0.0f);

    constexpr double kEps = 1e-9;
    for (const auto& tri : mesh.tris) {
        const double x0 = tri[0][0], y0 = tri[0][1], z0 = tri[0][2] + shift;
        const double x1 = tri[1][0], y1 = tri[1][1], z1 = tri[1][2] + shift;
        const double x2 = tri[2][0], y2 = tri[2][1], z2 = tri[2][2] + shift;
        const double d = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2);
        if (std::fabs(d) < 1e-12)
            continue; // vertical or degenerate: no top-down footprint
        const double minx = std::min({x0, x1, x2}), maxx = std::max({x0, x1, x2});
        const double miny = std::min({y0, y1, y2}), maxy = std::max({y0, y1, y2});
        const int i0 = std::max(0, static_cast<int>(std::floor(minx / cell)) + K - 1);
        const int i1 = std::min(n - 1, static_cast<int>(std::ceil(maxx / cell)) + K + 1);
        const int j0 = std::max(0, static_cast<int>(std::floor(miny / cell)) + K - 1);
        const int j1 = std::min(n - 1, static_cast<int>(std::ceil(maxy / cell)) + K + 1);
        for (int j = j0; j <= j1; ++j) {
            const double py = (j - K) * cell;
            for (int i = i0; i <= i1; ++i) {
                const double px = (i - K) * cell;
                const double l0 = ((y1 - y2) * (px - x2) + (x2 - x1) * (py - y2)) / d;
                const double l1 = ((y2 - y0) * (px - x2) + (x0 - x2) * (py - y2)) / d;
                const double l2 = 1.0 - l0 - l1;
                if (l0 < -kEps || l1 < -kEps || l2 < -kEps)
                    continue;
                const double z = l0 * z0 + l1 * z1 + l2 * z2;
                float& cellRef = t.h[static_cast<size_t>(j) * static_cast<size_t>(n) + static_cast<size_t>(i)];
                if (z > static_cast<double>(cellRef))
                    cellRef = static_cast<float>(z); // max over triangles: order independent
            }
        }
    }
    int footprint = 0;
    for (float v : t.h) {
        t.maxHeightMm = std::max(t.maxHeightMm, v);
        if (v > kFootprintThresholdMm)
            ++footprint;
    }
    t.footprintAreaMm2 = static_cast<float>(static_cast<double>(footprint) * cell * cell);
    if (t.maxHeightMm <= kFootprintThresholdMm)
        return Result::Fail("the model is not taller than " + std::to_string(static_cast<int>(kFootprintThresholdMm)) +
                            " mm anywhere: the depth channel could not see it");
    (void)maxZ;
    *out = std::move(t);
    return Result::Ok();
}

// ---------------------------------------------------------------------------------------------
std::vector<uint8_t> SerializeTemplate(const HeightTemplate& t) {
    std::vector<uint8_t> b;
    b.reserve(kHeaderBytes + t.h.size() * 4);
    b.insert(b.end(), kMagic, kMagic + 8);
    PutU32(b, kFormatVersion);
    PutU32(b, static_cast<uint32_t>(t.n));
    PutF32(b, t.cellMm);
    PutF32(b, t.maxHeightMm);
    PutF32(b, t.footprintAreaMm2);
    PutU64(b, t.sourceHash);
    PutU32(b, 0);
    for (float v : t.h)
        PutF32(b, v);
    return b;
}

Result ParseTemplate(const std::vector<uint8_t>& b, HeightTemplate* out) {
    if (b.size() < kHeaderBytes || std::memcmp(b.data(), kMagic, 8) != 0)
        return Result::Fail("not a PMTrack template file");
    if (GetU32(b.data() + 8) != kFormatVersion)
        return Result::Fail("unsupported template version " + std::to_string(GetU32(b.data() + 8)));
    const uint32_t n = GetU32(b.data() + 12);
    if (n < 3 || n > 4001 || n % 2 == 0)
        return Result::Fail("template has an invalid grid size");
    const size_t cells = static_cast<size_t>(n) * n;
    if (b.size() != kHeaderBytes + cells * 4)
        return Result::Fail("template size does not match its header");
    HeightTemplate t;
    t.n = static_cast<int>(n);
    t.cellMm = GetF32(b.data() + 16);
    t.maxHeightMm = GetF32(b.data() + 20);
    t.footprintAreaMm2 = GetF32(b.data() + 24);
    t.sourceHash = GetU64(b.data() + 28);
    if (!(t.cellMm >= 1.0f && t.cellMm <= 20.0f) || !std::isfinite(t.maxHeightMm) || !std::isfinite(t.footprintAreaMm2))
        return Result::Fail("template header holds invalid values");
    t.h.resize(cells);
    for (size_t i = 0; i < cells; ++i) {
        const float v = GetF32(b.data() + kHeaderBytes + 4 * i);
        if (!std::isfinite(v) || v < 0.0f || v > 10000.0f)
            return Result::Fail("template holds an invalid height");
        t.h[i] = v;
    }
    *out = std::move(t);
    return Result::Ok();
}

uint64_t TemplateSourceHash(const std::vector<uint8_t>& stl, const TemplateOptions& opt) {
    uint64_t h = 14695981039346656037ull;
    h = Fnv1a(h, stl.data(), stl.size());
    const uint32_t ver = kFormatVersion;
    h = Fnv1a(h, &ver, sizeof ver);
    const float cell = opt.cellMm;
    h = Fnv1a(h, &cell, sizeof cell);
    const uint8_t ground = opt.ground ? 1 : 0;
    h = Fnv1a(h, &ground, 1);
    return h;
}

std::string TemplateFileName(float cellMm) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "template_%gmm.bin", static_cast<double>(cellMm));
    return buf;
}

// ---------------------------------------------------------------------------------------------
Result LoadOrGenerateTemplate(const ObjectType& type, const TemplateOptions& opt, HeightTemplate* out,
                              TemplateReport* report) {
    namespace fs = std::filesystem;
    TemplateReport local;
    TemplateReport& rep = report ? *report : local;
    rep = TemplateReport{};
    if (type.cls != 2)
        return Result::Fail(type.typeId + ": not a mold");
    if (type.model.empty())
        return Result::Fail(type.typeId + ": no model (STL) in object.json");
    if (!SafeRelative(type.model))
        return Result::Fail(type.typeId + ": model path must be a relative path inside the object folder");
    if (type.dirPath.empty())
        return Result::Fail(type.typeId + ": catalogue type has no folder (load it with Catalog::LoadDir)");
    const fs::path dir = fs::path(type.dirPath);
    const fs::path stlPath = dir / type.model;
    const fs::path tplPath = dir / TemplateFileName(opt.cellMm);
    rep.path = tplPath.string();

    std::vector<uint8_t> stlBytes;
    std::string err;
    if (!ReadFile(stlPath, &stlBytes, &err))
        return Result::Fail(type.typeId + ": " + err);
    const uint64_t hash = TemplateSourceHash(stlBytes, opt);

    if (!opt.force) {
        std::vector<uint8_t> cached;
        std::string ignore;
        HeightTemplate t;
        if (ReadFile(tplPath, &cached, &ignore) && ParseTemplate(cached, &t) && t.sourceHash == hash &&
            t.cellMm == opt.cellMm) {
            *out = std::move(t);
            return Result::Ok();
        }
    }
    if (opt.checkOnly)
        return Result::Fail(type.typeId + ": template " + tplPath.filename().string() +
                            " is missing or out of date (run pmtrack_template_gen)");

    StlMesh mesh;
    Result r = LoadStl(stlBytes, &mesh);
    if (!r)
        return Result::Fail(type.typeId + ": " + stlPath.filename().string() + ": " + r.message);
    HeightTemplate t;
    r = RasterizeTopDown(mesh, opt, hash, &t, &rep.warnings);
    if (!r)
        return Result::Fail(type.typeId + ": " + r.message);
    if (type.heightMm > 0.0 && std::fabs(static_cast<double>(t.maxHeightMm) - type.heightMm) > 2.0)
        rep.warnings.push_back("model height " + std::to_string(t.maxHeightMm) + " mm differs from heightMm " +
                               std::to_string(type.heightMm) + " in object.json");

    if (!opt.writeCache) {
        rep.regenerated = true;
        *out = std::move(t);
        return Result::Ok();
    }
    // Atomic write: temp file in the same folder, then rename over the old template.
    const std::vector<uint8_t> bytes = SerializeTemplate(t);
    const fs::path tmp = tplPath.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f)
            return Result::Fail(type.typeId + ": cannot write " + tmp.string());
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        f.flush();
        if (!f) {
            std::error_code ec;
            fs::remove(tmp, ec);
            return Result::Fail(type.typeId + ": write failed for " + tmp.string());
        }
    }
    std::error_code ec;
    fs::rename(tmp, tplPath, ec);
    if (ec) {
        std::error_code ec2;
        fs::remove(tmp, ec2);
        return Result::Fail(type.typeId + ": cannot replace " + tplPath.string() + ": " + ec.message());
    }
    rep.regenerated = true;
    *out = std::move(t);
    return Result::Ok();
}

std::vector<float> HeightHistogram(const HeightTemplate& t, float binMm, int bins) {
    std::vector<float> hist(static_cast<size_t>(std::max(bins, 0)), 0.0f);
    if (bins <= 0 || !(binMm > 0.0f))
        return hist;
    int total = 0;
    for (float v : t.h) {
        if (v <= kFootprintThresholdMm)
            continue;
        const int b = std::min(bins - 1, static_cast<int>(v / binMm));
        hist[static_cast<size_t>(b)] += 1.0f;
        ++total;
    }
    if (total > 0)
        for (float& v : hist)
            v /= static_cast<float>(total);
    return hist;
}

} // namespace pmt
