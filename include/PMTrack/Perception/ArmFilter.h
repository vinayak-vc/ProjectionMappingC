/**
 * @file ArmFilter.h
 * @brief Arm/hand classification of depth blobs and occlusion zones (plan 3.5 depth step 4, D-10).
 *
 * A blob is an arm or hand (never an object) if it touches the play-area border, OR its height
 * exceeds maxObjectHeightMm, OR its area exceeds maxObjectAreaMm2. Such blobs become OcclusionZones
 * (convex hull in table mm) that the tracker uses to hold objects as OCCLUDED instead of losing them.
 *
 * Thread-safety: pure functions / value types.
 */
#pragma once

#include <cstdint>
#include <vector>

#include "PMTrack/Perception/DepthChannel.h"

namespace pmt {

/** @brief Thresholds of the arm rules. */
struct ArmConfig {
    double maxObjectHeightMm = 250.0;   ///< Taller than this is never a table object.
    double maxObjectAreaMm2 = 100000.0; ///< Larger footprint than this is never a table object (~316 x 316 mm).
};

/** @brief Why a blob was classified as an arm (bit mask). */
enum ArmReason : uint32_t {
    kArmTouchesBorder = 1u,
    kArmTooTall = 2u,
    kArmTooLarge = 4u
};

/** @brief A region of the table the camera cannot see through (an arm or hand above it). */
struct OcclusionZone {
    int blobId = -1;
    uint32_t reasons = 0;        ///< ArmReason bits.
    Vec2 centroid;
    Vec2 bboxMin, bboxMax;
    double areaMm2 = 0.0, maxHeightMm = 0.0;
    std::vector<Vec2> hull;      ///< Convex hull, counter-clockwise (table mm).

    /** @brief True if @p p lies inside the hull grown by @p marginMm. */
    bool Contains(Vec2 p, double marginMm = 0.0) const noexcept;
};

/** @brief Result of splitting the blobs of one frame. */
struct ArmClassification {
    std::vector<OcclusionZone> zones;     ///< One per arm blob.
    std::vector<size_t> objectBlobIndex;  ///< Indices into the blob vector that may be objects.
};

/** @brief Apply the arm rules to the blobs of one frame. */
ArmClassification ClassifyArms(const std::vector<DepthBlob>& blobs, const ArmConfig& cfg);

} // namespace pmt
