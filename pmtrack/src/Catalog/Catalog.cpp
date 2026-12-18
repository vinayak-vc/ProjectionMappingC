/**
 * @file Catalog.cpp
 * @brief pmartgen.object/1 loader with field-level errors and cross-type glyph validation.
 */
#include "PMTrack/Catalog/Catalog.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace pmt {
namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

struct FieldError {
    std::string path, what;
};

[[noreturn]] void Fail(const std::string& path, const std::string& what) {
    throw FieldError{path, what};
}

const json& Require(const json& obj, const char* key, const std::string& parent) {
    if (!obj.is_object())
        Fail(parent, "expected an object");
    auto it = obj.find(key);
    if (it == obj.end())
        Fail(parent.empty() ? key : parent + "." + key, "required field is missing");
    return *it;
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

/// ^[a-z][a-z0-9]*(\.[a-z0-9]+)+$ and at most 31 characters.
bool ValidTypeId(const std::string& s) {
    if (s.empty() || s.size() > 31)
        return false;
    auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    auto alnum = [&](char c) { return lower(c) || (c >= '0' && c <= '9'); };
    if (!lower(s[0]))
        return false;
    size_t dots = 0;
    bool prevDot = false;
    for (size_t i = 1; i < s.size(); ++i) {
        if (s[i] == '.') {
            if (prevDot)
                return false;
            prevDot = true;
            ++dots;
        } else if (alnum(s[i])) {
            prevDot = false;
        } else {
            return false;
        }
    }
    return dots >= 1 && !prevDot;
}

void ParseInto(const json& j, ObjectType* t) {
    if (!j.is_object())
        Fail("", "document root must be an object");
    if (String(Require(j, "schema", ""), "schema") != "pmartgen.object/1") {
        Fail("schema", "unsupported schema '" + String(Require(j, "schema", ""), "schema") +
                           "' (expected pmartgen.object/1)");
    }
    t->typeId = String(Require(j, "typeId", ""), "typeId");
    if (!ValidTypeId(t->typeId))
        Fail("typeId", "must match ^[a-z][a-z0-9]*(\\.[a-z0-9]+)+$ and be at most 31 characters");

    const std::string cls = String(Require(j, "class", ""), "class");
    if (cls == "card")
        t->cls = 0;
    else if (cls == "book")
        t->cls = 1;
    else if (cls == "mold")
        t->cls = 2;
    else
        Fail("class", "expected one of card, book, mold");

    t->displayName = String(Require(j, "displayName", ""), "displayName");
    if (t->displayName.empty() || t->displayName.size() > 64)
        Fail("displayName", "length must be 1..64");

    if (auto it = j.find("status"); it != j.end()) {
        t->status = String(*it, "status");
        if (t->status != "draft" && t->status != "approved")
            Fail("status", "expected draft or approved");
    }

    const json& size = Require(j, "sizeMm", "");
    if (!size.is_array() || size.size() != 2)
        Fail("sizeMm", "expected [x, y]");
    for (size_t i = 0; i < 2; ++i) {
        t->sizeMm[i] = Number(size[i], "sizeMm[" + std::to_string(i) + "]");
        if (t->sizeMm[i] <= 0)
            Fail("sizeMm[" + std::to_string(i) + "]", "must be > 0");
    }

    t->heightMm = Number(Require(j, "heightMm", ""), "heightMm");
    if (t->heightMm < 0)
        Fail("heightMm", "must be >= 0");

    const json& outline = Require(j, "outline", "");
    if (!outline.is_array() || outline.size() < 3)
        Fail("outline", "expected a polygon of at least 3 [x, y] points");
    for (size_t i = 0; i < outline.size(); ++i) {
        const std::string p = "outline[" + std::to_string(i) + "]";
        if (!outline[i].is_array() || outline[i].size() != 2)
            Fail(p, "expected [x, y]");
        t->outline.push_back({Number(outline[i][0], p + "[0]"), Number(outline[i][1], p + "[1]")});
    }

    t->symmetry = String(Require(j, "symmetry", ""), "symmetry");
    if (t->symmetry != "none" && t->symmetry != "c2" && t->symmetry != "c4")
        Fail("symmetry", "expected none, c2 or c4");

    if (auto it = j.find("model"); it != j.end() && !it->is_null())
        t->model = String(*it, "model");

    if (auto it = j.find("heightRangeMm"); it != j.end()) {
        if (!it->is_array() || it->size() != 2)
            Fail("heightRangeMm", "expected [min, max]");
        const double lo = Number((*it)[0], "heightRangeMm[0]"),
                     hi = Number((*it)[1], "heightRangeMm[1]");
        if (lo < 0 || hi < lo)
            Fail("heightRangeMm", "expected 0 <= min <= max");
        t->hasHeightRange = true;
        t->heightRangeMm = {lo, hi};
    }

    if (auto it = j.find("sizeRangeMm"); it != j.end()) {
        if (!it->is_object())
            Fail("sizeRangeMm", "expected {min: [x, y], max: [x, y]}");
        const json& mn = Require(*it, "min", "sizeRangeMm");
        const json& mx = Require(*it, "max", "sizeRangeMm");
        if (!mn.is_array() || mn.size() != 2 || !mx.is_array() || mx.size() != 2)
            Fail("sizeRangeMm", "min and max must be [x, y]");
        for (size_t i = 0; i < 2; ++i) {
            t->sizeRangeMinMm[i] = Number(mn[i], "sizeRangeMm.min[" + std::to_string(i) + "]");
            t->sizeRangeMaxMm[i] = Number(mx[i], "sizeRangeMm.max[" + std::to_string(i) + "]");
            if (t->sizeRangeMinMm[i] <= 0 || t->sizeRangeMaxMm[i] < t->sizeRangeMinMm[i])
                Fail("sizeRangeMm", "expected 0 < min <= max");
        }
        t->hasSizeRange = true;
    }

    if (auto it = j.find("glyph"); it != j.end()) {
        const json& g = *it;
        t->glyphDictionary = String(Require(g, "dictionary", "glyph"), "glyph.dictionary");
        if (auto s = g.find("glyphSizeMm"); s != g.end()) {
            t->glyphSizeMm = Number(*s, "glyph.glyphSizeMm");
            if (t->glyphSizeMm <= 0)
                Fail("glyph.glyphSizeMm", "must be > 0");
        }
        const json& ids = Require(g, "ids", "glyph");
        if (!ids.is_object() || ids.empty())
            Fail("glyph.ids", "expected a non-empty object keyed by glyph id");
        for (auto e = ids.begin(); e != ids.end(); ++e) {
            const std::string p = "glyph.ids." + e.key();
            const std::string& k = e.key();
            if (k.empty() || k.size() > 6 ||
                !std::all_of(k.begin(), k.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                Fail(p, "glyph id must be a non-negative decimal integer");
            }
            if (!e.value().is_object())
                Fail(p, "expected an object");
            if (auto tm = e.value().find("team"); tm != e.value().end()) {
                if (!tm->is_number_integer() || tm->get<long long>() < -1 ||
                    tm->get<long long>() > 7)
                    Fail(p + ".team", "expected an integer in -1..7");
            }
            if (auto in = e.value().find("instance"); in != e.value().end()) {
                if (!in->is_number_integer() || in->get<long long>() < 0)
                    Fail(p + ".instance", "expected an integer >= 0");
            }
            t->glyphIds.push_back(std::stoi(k));
        }
    }
}

std::string Prefix(const std::string& origin, const FieldError& e) {
    return origin + ": " + (e.path.empty() ? std::string("<root>") : e.path) + ": " + e.what;
}

} // namespace

Result Catalog::ParseType(const std::string& jsonText, const std::string& origin, ObjectType* out) {
    try {
        json j = json::parse(jsonText);
        ObjectType t;
        t.sourceFile = origin;
        ParseInto(j, &t);
        // Re-read glyph team/instance later in LoadDir; ParseType keeps ids only.
        if (out != nullptr)
            *out = std::move(t);
        return Result::Ok();
    } catch (const FieldError& e) {
        return Result::Fail(Prefix(origin, e));
    } catch (const json::exception& e) {
        return Result::Fail(origin + ": invalid JSON: " + e.what());
    } catch (const std::exception& e) {
        return Result::Fail(origin + ": " + e.what());
    }
}

Result Catalog::LoadDir(const std::string& dir, Catalog* out) {
    try {
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
            return Result::Fail(dir + ": not a directory");
        std::vector<fs::path> files;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (e.is_directory(ec)) {
                const fs::path f = e.path() / "object.json";
                if (fs::is_regular_file(f, ec))
                    files.push_back(f);
            }
        }
        std::sort(files.begin(), files.end());
        if (files.empty())
            return Result::Fail(dir + ": no <type>/object.json files found");

        Catalog cat;
        std::vector<std::string> errors;
        std::map<std::string, std::string> typeOrigin;                 // typeId -> file
        std::map<int, std::pair<std::string, std::string>> glyphOwner; // glyph -> (typeId, file)
        for (const auto& f : files) {
            const std::string origin = f.parent_path().filename().string() + "/object.json";
            std::ifstream in(f, std::ios::binary);
            if (!in) {
                errors.push_back(origin + ": cannot open file");
                continue;
            }
            std::stringstream ss;
            ss << in.rdbuf();
            ObjectType t;
            Result r = ParseType(ss.str(), origin, &t);
            if (!r) {
                errors.push_back(r.message);
                continue;
            }
            t.dirPath = f.parent_path().string();
            if (auto it = typeOrigin.find(t.typeId); it != typeOrigin.end()) {
                errors.push_back(origin + ": typeId: duplicate type id '" + t.typeId +
                                 "' (also in " + it->second + ")");
                continue;
            }
            typeOrigin[t.typeId] = origin;
            // Second pass over the raw JSON for team/instance (ParseType validated them).
            const json j = json::parse(ss.str());
            bool dup = false;
            if (j.contains("glyph")) {
                for (auto e = j["glyph"]["ids"].begin(); e != j["glyph"]["ids"].end(); ++e) {
                    const int id = std::stoi(e.key());
                    if (auto o = glyphOwner.find(id); o != glyphOwner.end()) {
                        errors.push_back(origin + ": glyph.ids." + e.key() +
                                         ": duplicate glyph id (already used by '" +
                                         o->second.first + "' in " + o->second.second + ")");
                        dup = true;
                        continue;
                    }
                    glyphOwner[id] = {t.typeId, origin};
                    GlyphEntry g;
                    g.glyphId = id;
                    g.typeId = t.typeId;
                    g.team = e.value().value("team", -1);
                    g.instance = e.value().value("instance", 0);
                    cat.glyphs_[id] = g;
                }
            }
            if (dup)
                continue;
            cat.types_.push_back(std::move(t));
        }
        if (!errors.empty()) {
            std::string msg;
            for (size_t i = 0; i < errors.size(); ++i)
                msg += (i ? "\n" : "") + errors[i];
            return Result::Fail(msg);
        }
        if (out != nullptr)
            *out = std::move(cat);
        return Result::Ok();
    } catch (const std::exception& e) {
        return Result::Fail(dir + ": " + e.what());
    }
}

const GlyphEntry* Catalog::FindGlyph(int glyphId) const {
    auto it = glyphs_.find(glyphId);
    return it == glyphs_.end() ? nullptr : &it->second;
}

const ObjectType* Catalog::FindType(const std::string& typeId) const {
    for (const auto& t : types_) {
        if (t.typeId == typeId)
            return &t;
    }
    return nullptr;
}

} // namespace pmt
