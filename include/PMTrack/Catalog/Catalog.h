/**
 * @file Catalog.h
 * @brief Object catalogue (schema pmartgen.object/1): types plus the glyph-id lookup map.
 *
 * LoadDir(dir) reads every `<dir>/<name>/object.json`. Errors name the file and the field
 * ("card.fuel/object.json: glyph.ids.25.team: expected an integer in -1..7"); all files are checked
 * and all errors reported (newline separated). Glyph ids must be unique across types.
 *
 * Thread-safety: immutable after LoadDir(); all methods const.
 */
#pragma once

#include <array>
#include <map>
#include <string>
#include <vector>

#include "PMTrack/Core/Result.h"

namespace pmt {

/** @brief Resolved meaning of one fiducial glyph id. */
struct GlyphEntry {
    int glyphId = 0;
    std::string typeId;
    int team = -1; ///< -1 = none.
    int instance = 0;
};

/** @brief One object type from object.json. */
struct ObjectType {
    std::string typeId, displayName, status = "draft", symmetry, glyphDictionary, sourceFile;
    int cls = 0; ///< 0 card, 1 book, 2 mold (matches pmt_class_t).
    std::array<double, 2> sizeMm{};
    double heightMm = 0.0;
    bool hasHeightRange = false;
    std::array<double, 2> heightRangeMm{}; ///< [min, max] accepted height (optional in object.json).
    bool hasSizeRange = false;
    std::array<double, 2> sizeRangeMinMm{}, sizeRangeMaxMm{}; ///< Accepted footprint [x, y] range (optional).
    double glyphSizeMm = 0.0; ///< 0 if not given.
    std::vector<std::array<double, 2>> outline;
    std::string model;         ///< Empty if null/absent.
    std::string dirPath;       ///< Folder of object.json (set by LoadDir; empty for ParseType).
    std::vector<int> glyphIds; ///< Ids mapped to this type.
};

/** @brief Loaded catalogue. */
class Catalog {
public:
    /** @brief Load and validate a directory of object types. @param[out] out Set only on success.
     */
    static Result LoadDir(const std::string& dir, Catalog* out);

    /** @brief Validate one object.json text into @p out; @p origin names it in errors. */
    static Result ParseType(const std::string& jsonText, const std::string& origin,
                            ObjectType* out);

    const std::vector<ObjectType>& types() const noexcept { return types_; }
    /** @brief Number of distinct glyph ids across all types. */
    size_t glyphCount() const noexcept { return glyphs_.size(); }
    /** @brief Lookup by glyph id; null if unmapped. */
    const GlyphEntry* FindGlyph(int glyphId) const;
    /** @brief Lookup by type id; null if unknown. */
    const ObjectType* FindType(const std::string& typeId) const;

private:
    std::vector<ObjectType> types_;
    std::map<int, GlyphEntry> glyphs_;
};

} // namespace pmt
