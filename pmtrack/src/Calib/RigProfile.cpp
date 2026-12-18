/**
 * @file RigProfile.cpp
 * @brief Rig profile (pmartgen.rig/1) parsing and validation with field-level errors.
 */
#include "PMTrack/Calib/RigProfile.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace pmt {
namespace {

using json = nlohmann::json;

/// Thrown internally only; always converted to a Result inside this file.
struct FieldError {
    std::string path;
    std::string what;
};

[[noreturn]] void Fail(const std::string& path, const std::string& what) {
    throw FieldError{path, what};
}

const json& Require(const json& obj, const char* key, const std::string& parent) {
    const std::string path = parent.empty() ? key : parent + "." + key;
    if (!obj.is_object())
        Fail(parent, "expected an object");
    auto it = obj.find(key);
    if (it == obj.end())
        Fail(path, "required field is missing");
    return *it;
}

std::string Join(const std::string& parent, const std::string& key) {
    return parent.empty() ? key : parent + "." + key;
}

double Number(const json& v, const std::string& path) {
    if (!v.is_number())
        Fail(path, "expected a number");
    const double d = v.get<double>();
    if (!std::isfinite(d))
        Fail(path, "number is not finite");
    return d;
}

std::string String(const json& v, const std::string& path) {
    if (!v.is_string())
        Fail(path, "expected a string");
    return v.get<std::string>();
}

int PositiveInt(const json& v, const std::string& path) {
    if (!v.is_number_integer())
        Fail(path, "expected an integer");
    const auto n = v.get<long long>();
    if (n < 1 || n > 1000000)
        Fail(path, "expected an integer >= 1");
    return static_cast<int>(n);
}

void Size(const json& v, const std::string& path, int* w, int* h) {
    if (!v.is_array() || v.size() != 2)
        Fail(path, "expected [width, height]");
    *w = PositiveInt(v[0], path + "[0]");
    *h = PositiveInt(v[1], path + "[1]");
}

template <size_t N>
void Matrix(const json& v, const std::string& path, size_t rows, size_t cols,
            std::array<double, N>* out) {
    const std::string shape = std::to_string(rows) + "x" + std::to_string(cols);
    if (!v.is_array() || v.size() != rows)
        Fail(path, "expected " + shape + " array of numbers");
    for (size_t r = 0; r < rows; ++r) {
        if (!v[r].is_array() || v[r].size() != cols)
            Fail(path, "expected " + shape + " array of numbers");
        for (size_t c = 0; c < cols; ++c) {
            (*out)[r * cols + c] =
                Number(v[r][c], path + "[" + std::to_string(r) + "][" + std::to_string(c) + "]");
        }
    }
}

void RigidTransform(const json& v, const std::string& path, Mat4* out) {
    Matrix(v, path, 4, 4, out);
    const Mat4& m = *out;
    const double last[4] = {0, 0, 0, 1};
    for (int c = 0; c < 4; ++c) {
        if (std::fabs(m[12 + static_cast<size_t>(c)] - last[c]) > 1e-9)
            Fail(path, "last row must be [0, 0, 0, 1]");
    }
    // R^T R == I and det(R) == +1 (tolerance 1e-3 covers rounded exports).
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            double dot = 0;
            for (int k = 0; k < 3; ++k)
                dot += m[static_cast<size_t>(k * 4 + i)] * m[static_cast<size_t>(k * 4 + j)];
            if (std::fabs(dot - (i == j ? 1.0 : 0.0)) > 1e-3)
                Fail(path, "rotation part is not orthonormal (not a rigid transform)");
        }
    }
    const double det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) +
                       m[2] * (m[4] * m[9] - m[5] * m[8]);
    if (std::fabs(det - 1.0) > 1e-3)
        Fail(path, "rotation determinant is not +1 (not a proper rigid transform)");
}

bool ValidRigId(const std::string& s) {
    if (s.empty())
        return false;
    auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!alnum(s[0]))
        return false;
    return std::all_of(s.begin(), s.end(), [&](char c) { return alnum(c) || c == '-'; });
}

LensModel ParseModel(const std::string& s, const std::string& path) {
    if (s == "opencv-rational-14")
        return LensModel::Rational14;
    if (s == "opencv-5")
        return LensModel::Opencv5;
    if (s == "pinhole")
        return LensModel::Pinhole;
    Fail(path, "unknown lens model '" + s + "' (expected opencv-rational-14, opencv-5 or pinhole)");
}

void ParseCamera(const json& c, const std::string& name, const std::string& path, CameraRig* cam) {
    if (!c.is_object())
        Fail(path, "expected an object");
    cam->name = name;
    if (auto it = c.find("sensor"); it != c.end())
        cam->sensor = String(*it, path + ".sensor");
    Size(Require(c, "size", path), path + ".size", &cam->width, &cam->height);
    std::array<double, 9> K{};
    Matrix(Require(c, "K", path), path + ".K", 3, 3, &K);
    if (K[0] <= 0 || K[4] <= 0)
        Fail(path + ".K", "focal lengths must be positive");
    const LensModel model =
        ParseModel(String(Require(c, "model", path), path + ".model"), path + ".model");
    const json& dist = Require(c, "dist", path);
    if (!dist.is_array() || dist.size() > 14)
        Fail(path + ".dist", "expected an array of at most 14 numbers");
    double d[14] = {};
    for (size_t i = 0; i < dist.size(); ++i)
        d[i] = Number(dist[i], path + ".dist[" + std::to_string(i) + "]");
    if (d[12] != 0.0 || d[13] != 0.0)
        Fail(path + ".dist", "tilted-sensor terms (tauX, tauY) are not supported");
    cam->lens = Lens(K[0], K[4], K[2], K[5], model, d, static_cast<int>(dist.size()));
    if (auto it = c.find("T_cam_table"); it != c.end()) {
        RigidTransform(*it, path + ".T_cam_table", &cam->T_cam_table);
        cam->hasTableTransform = true;
    }
}

void ParseProjector(const json& p, const std::string& path, ProjectorRig* pr) {
    if (!p.is_object())
        Fail(path, "expected an object");
    pr->id = String(Require(p, "id", path), path + ".id");
    if (auto it = p.find("model"); it != p.end())
        pr->model = String(*it, path + ".model");
    Size(Require(p, "size", path), path + ".size", &pr->width, &pr->height);
    Matrix(Require(p, "K", path), path + ".K", 3, 3, &pr->K);
    const json& dist = Require(p, "dist", path);
    if (!dist.is_array() || dist.size() > 5)
        Fail(path + ".dist", "expected an array of at most 5 numbers");
    for (size_t i = 0; i < dist.size(); ++i)
        pr->dist.push_back(Number(dist[i], path + ".dist[" + std::to_string(i) + "]"));
    RigidTransform(Require(p, "T_proj_table", path), path + ".T_proj_table", &pr->T_proj_table);
}

void ParseInto(const json& j, RigProfile* r) {
    if (!j.is_object())
        Fail("", "document root must be an object");
    r->schema = String(Require(j, "schema", ""), "schema");
    if (r->schema != "pmartgen.rig/1")
        Fail("schema", "unsupported schema '" + r->schema + "' (expected pmartgen.rig/1)");
    r->rigId = String(Require(j, "rigId", ""), "rigId");
    if (!ValidRigId(r->rigId))
        Fail("rigId", "must match ^[a-z0-9][a-z0-9-]*$");
    r->createdUtc = String(Require(j, "createdUtc", ""), "createdUtc");
    if (auto it = j.find("synthetic"); it != j.end()) {
        if (!it->is_boolean())
            Fail("synthetic", "expected a boolean");
        r->synthetic = it->get<bool>();
    }
    if (auto it = j.find("notes"); it != j.end())
        r->notes = String(*it, "notes");

    const json& table = Require(j, "table", "");
    const json& ps = Require(table, "playSurfaceMm", "table");
    if (!ps.is_array() || ps.size() != 2)
        Fail("table.playSurfaceMm", "expected [x, y]");
    r->tableWidthMm = Number(ps[0], "table.playSurfaceMm[0]");
    r->tableHeightMm = Number(ps[1], "table.playSurfaceMm[1]");
    if (r->tableWidthMm <= 0 || r->tableHeightMm <= 0)
        Fail("table.playSurfaceMm", "dimensions must be > 0");
    if (auto it = table.find("cornerMarkersMm"); it != table.end()) {
        if (!it->is_array() || it->size() > 4)
            Fail("table.cornerMarkersMm", "expected an array of at most 4 [x, y] points (ids 46..49)");
        for (size_t i = 0; i < it->size(); ++i) {
            const std::string p = "table.cornerMarkersMm[" + std::to_string(i) + "]";
            if (!(*it)[i].is_array() || (*it)[i].size() != 2)
                Fail(p, "expected [x, y]");
            r->cornerMarkersMm.push_back({Number((*it)[i][0], p + "[0]"), Number((*it)[i][1], p + "[1]")});
        }
    }

    const json& cams = Require(j, "cameras", "");
    if (!cams.is_object() || cams.empty())
        Fail("cameras", "expected an object with at least one camera");
    for (auto it = cams.begin(); it != cams.end(); ++it) {
        CameraRig cam;
        ParseCamera(it.value(), it.key(), "cameras." + it.key(), &cam);
        r->cameras.push_back(std::move(cam));
    }
    std::sort(r->cameras.begin(), r->cameras.end(),
              [](const CameraRig& a, const CameraRig& b) { return a.name < b.name; });

    const json& projs = Require(j, "projectors", "");
    if (!projs.is_array() || projs.empty())
        Fail("projectors", "expected an array with at least one projector");
    for (size_t i = 0; i < projs.size(); ++i) {
        ProjectorRig pr;
        ParseProjector(projs[i], "projectors[" + std::to_string(i) + "]", &pr);
        r->projectors.push_back(std::move(pr));
    }

    const json& area = Require(j, "playArea", "");
    if (!area.is_array() || area.size() < 3)
        Fail("playArea", "expected a polygon of at least 3 [x, y] points");
    for (size_t i = 0; i < area.size(); ++i) {
        const std::string p = "playArea[" + std::to_string(i) + "]";
        if (!area[i].is_array() || area[i].size() != 2)
            Fail(p, "expected [x, y]");
        r->playArea.push_back({Number(area[i][0], p + "[0]"), Number(area[i][1], p + "[1]")});
    }

    if (auto it = j.find("readability"); it != j.end()) {
        if (!it->is_object())
            Fail("readability", "expected an object");
        if (auto c = it->find("cellMm"); c != it->end()) {
            r->readabilityCellMm = Number(*c, "readability.cellMm");
            if (r->readabilityCellMm <= 0)
                Fail("readability.cellMm", "must be > 0");
        }
        if (auto c = it->find("pxNeeded"); c != it->end()) {
            r->readabilityPxNeeded = Number(*c, "readability.pxNeeded");
            if (r->readabilityPxNeeded <= 0)
                Fail("readability.pxNeeded", "must be > 0");
        }
    }
}

} // namespace

Result RigProfile::Parse(const std::string& jsonText, const std::string& origin, RigProfile* out) {
    try {
        json j = json::parse(jsonText);
        RigProfile r;
        r.sourcePath = origin;
        ParseInto(j, &r);
        if (out != nullptr)
            *out = std::move(r);
        return Result::Ok();
    } catch (const FieldError& e) {
        return Result::Fail(origin + ": " + (e.path.empty() ? std::string("<root>") : e.path) +
                            ": " + e.what);
    } catch (const json::exception& e) {
        return Result::Fail(origin + ": invalid JSON: " + e.what());
    } catch (const std::exception& e) {
        return Result::Fail(origin + ": " + e.what());
    }
}

Result RigProfile::Load(const std::string& path, RigProfile* out) {
    try {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return Result::Fail(path + ": cannot open rig profile");
        std::stringstream ss;
        ss << in.rdbuf();
        return Parse(ss.str(), path, out);
    } catch (const std::exception& e) {
        return Result::Fail(path + ": " + e.what());
    }
}

const CameraRig* RigProfile::FindCamera(const std::string& name) const {
    for (const auto& c : cameras) {
        if (c.name == name)
            return &c;
    }
    return nullptr;
}

const CameraRig* RigProfile::PrimaryCamera() const {
    for (const char* preferred : {"CAM_B", "CAM_A"}) {
        const CameraRig* c = FindCamera(preferred);
        if (c != nullptr && c->hasTableTransform)
            return c;
    }
    for (const auto& c : cameras) {
        if (c.hasTableTransform)
            return &c;
    }
    return nullptr;
}

} // namespace pmt
