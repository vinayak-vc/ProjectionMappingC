/**
 * @file MoldTemplate.h
 * @brief STL -> top-down height-map template generator and cache for mold matching (M4-02).
 *
 * Canonical pose: the STL's own origin is the object pose reference and +X is the canonical X (the
 * same convention the Unity twin uses). Units are millimetres, +Z is up, and the mold's base must sit
 * on z = 0 (a base within 0.5 mm of 0 is accepted and clamped; otherwise the model is rejected unless
 * `ground` is set, which shifts it down to z = 0).
 *
 * Template: a square, odd-sized grid (n = 2K+1 cells per side, cell size `cellMm`, default 4 mm like
 * the depth height map) centred on the model origin, row-major with y rows from -K to +K. Every cell
 * holds the maximum surface height (mm, >= 0) at its centre, 0 where there is no model. K is chosen
 * from the largest XY distance of any vertex to the origin, so the template can be rotated about the
 * origin by any angle without leaving the grid.
 *
 * File `template_<cell>mm.bin` next to object.json (little-endian):
 *   0   char[8]  "PMTPLT01"
 *   8   u32      format version (1)
 *   12  u32      n (cells per side, odd)
 *   16  f32      cellMm
 *   20  f32      maxHeightMm
 *   24  f32      footprintAreaMm2 (cells above kFootprintThresholdMm times cell area)
 *   28  u64      sourceHash (FNV-1a of the STL bytes and the generator parameters)
 *   36  u32      reserved (0)
 *   40  f32[n*n] heights
 * No timestamps: regenerating the same STL with the same parameters gives identical bytes.
 *
 * The cache is valid when the stored sourceHash matches the current STL and parameters. Files are
 * written to a temporary name and renamed, so a failure never leaves a half-written template.
 *
 * Thread-safety: free functions, no shared state.
 */
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Core/Result.h"

namespace pmt {

/** @brief Cells higher than this (mm) count as footprint (same threshold as the depth channel). */
constexpr float kFootprintThresholdMm = 8.0f;

/** @brief Triangle soup in millimetres. */
struct StlMesh {
    std::vector<std::array<std::array<float, 3>, 3>> tris;
};

/** @brief Rasterised top-down height map of a mold in its canonical pose. */
struct HeightTemplate {
    int n = 0;                 ///< Cells per side (odd).
    float cellMm = 4.0f;
    float maxHeightMm = 0.0f;
    float footprintAreaMm2 = 0.0f;
    uint64_t sourceHash = 0;
    std::vector<float> h;      ///< n*n heights, row-major (row = y, column = x).

    int half() const noexcept { return (n - 1) / 2; }
    /** @brief Height at cell (ix, iy), 0 outside the grid. Cell (half, half) contains the origin. */
    float At(int ix, int iy) const noexcept {
        return (ix < 0 || iy < 0 || ix >= n || iy >= n) ? 0.0f
                                                         : h[static_cast<size_t>(iy) * static_cast<size_t>(n) + static_cast<size_t>(ix)];
    }
};

/** @brief Generator options. */
struct TemplateOptions {
    float cellMm = 4.0f;       ///< 1 .. 20 mm.
    bool ground = false;       ///< Shift the model so its lowest point is z = 0 instead of rejecting it.
    bool force = false;        ///< Regenerate even if the cache is valid.
    bool checkOnly = false;    ///< Never write: fail if the cache is missing or stale (CI).
    bool writeCache = true;    ///< false: generate in memory when stale but do not write (read-only installs, runtime).
};

/** @brief What LoadOrGenerateTemplate did. */
struct TemplateReport {
    std::string path;                  ///< template file.
    bool regenerated = false;          ///< Generated (and written) this call.
    std::vector<std::string> warnings; ///< e.g. model height differs from object.json heightMm.
};

/** @brief Parse a binary or ASCII STL (<= 256 MB, <= 5 M triangles, finite coordinates). */
Result LoadStl(const std::vector<uint8_t>& bytes, StlMesh* out);

/** @brief Rasterise @p mesh to a height template. @p sourceHash is stored verbatim. */
Result RasterizeTopDown(const StlMesh& mesh, const TemplateOptions& opt, uint64_t sourceHash,
                        HeightTemplate* out, std::vector<std::string>* warnings = nullptr);

/** @brief Serialise to the file format above. */
std::vector<uint8_t> SerializeTemplate(const HeightTemplate& t);
/** @brief Parse and validate a template file. */
Result ParseTemplate(const std::vector<uint8_t>& bytes, HeightTemplate* out);

/** @brief FNV-1a 64 of the STL bytes followed by the parameters that change the output. */
uint64_t TemplateSourceHash(const std::vector<uint8_t>& stlBytes, const TemplateOptions& opt);

/** @brief File name for a cell size, e.g. "template_4mm.bin", "template_2.5mm.bin". */
std::string TemplateFileName(float cellMm);

/**
 * @brief Load the cached template of a mold type, regenerating it from its STL when missing or stale.
 * The STL path is `type.model` relative to the folder of object.json (no absolute paths, no `..`).
 */
Result LoadOrGenerateTemplate(const ObjectType& type, const TemplateOptions& opt, HeightTemplate* out,
                              TemplateReport* report = nullptr);

/** @brief Fractions of footprint cells per height bin (bin i covers [i, i+1) * binMm; last bin open). */
std::vector<float> HeightHistogram(const HeightTemplate& t, float binMm, int bins);

} // namespace pmt
