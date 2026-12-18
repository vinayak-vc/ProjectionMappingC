/**
 * @file RigProfile.h
 * @brief Rig calibration profile (schema pmartgen.rig/1): cameras, projectors, table, play area.
 *
 * Convention: T_a_b maps points FROM frame a INTO frame b (p_b = T_a_b * p_a); row-major 4x4,
 * millimetres. Camera and projector frames are OpenCV (+X right, +Y down, +Z forward).
 * Table frame: origin at the play-surface centre, +X toward the 'A' end, +Y across, +Z up.
 *
 * Thread-safety: plain value type; Load() has no shared state.
 */
#pragma once

#include <array>
#include <string>
#include <vector>

#include "PMTrack/Calib/Lens.h"
#include "PMTrack/Core/Result.h"

namespace pmt {

/** @brief Row-major 4x4 matrix. */
using Mat4 = std::array<double, 16>;

/** @brief One calibrated camera. */
struct CameraRig {
    std::string name;   ///< Key in the profile ("CAM_A", "CAM_B").
    std::string sensor; ///< Optional sensor name.
    int width = 0, height = 0;
    Lens lens;
    bool hasTableTransform = false; ///< T_cam_table present.
    Mat4 T_cam_table{};             ///< Table to camera.
};

/** @brief One calibrated projector. */
struct ProjectorRig {
    std::string id, model;
    int width = 0, height = 0;
    std::array<double, 9> K{};
    std::vector<double> dist;
    Mat4 T_proj_table{};
};

/** @brief Parsed and validated rig profile. */
struct RigProfile {
    std::string schema, rigId, createdUtc, notes, sourcePath;
    bool synthetic = false;
    double tableWidthMm = 0.0, tableHeightMm = 0.0; ///< table.playSurfaceMm [x, y].
    std::vector<CameraRig> cameras;                 ///< Sorted by name.
    std::vector<ProjectorRig> projectors;
    std::vector<Vec2> playArea;        ///< Polygon (table mm).
    /// table.cornerMarkersMm (optional): expected table positions (mm) of the marker centres; entry i belongs
    /// to ArUco id 46 + i (at most 4). Used by the C6 health check; empty = no health check possible.
    std::vector<Vec2> cornerMarkersMm;
    double readabilityCellMm = 10.0;   ///< readability.cellMm (default 10).
    double readabilityPxNeeded = 24.0; ///< readability.pxNeeded (default 24).

    /**
     * @brief Load and validate a profile. Errors name the file and the offending field, e.g.
     *        "rig.json: cameras.CAM_A.K: expected 3x3 array of numbers".
     * @param[out] out Filled only on success.
     */
    static Result Load(const std::string& path, RigProfile* out);

    /** @brief Same as Load() but from JSON text; @p origin is used in messages. */
    static Result Parse(const std::string& jsonText, const std::string& origin, RigProfile* out);

    /** @brief Camera by name, or null. */
    const CameraRig* FindCamera(const std::string& name) const;

    /**
     * @brief Camera used for tracking and readability: CAM_B (glyph/depth camera) if it has a
     *        table transform, else CAM_A, else the first camera that has one; null if none.
     */
    const CameraRig* PrimaryCamera() const;
};

} // namespace pmt
