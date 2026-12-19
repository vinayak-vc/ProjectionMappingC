/**
 * @file DepthChannel.h
 * @brief Depth perception front end (plan 3.5, depth steps 1-3): per-pixel ray LUT, height-above-table
 *        map on a fixed grid, 3-frame median, small hole fill, threshold, morphology and connected
 *        components with oriented rectangles.
 *
 * Geometry. The OAK depth image is the StereoDepth output in the rectified, undistorted geometry of
 * CAM_B and its rectified intrinsics are not recorded (session format section 7). The rig profile only
 * knows CAM_B's raw intrinsics (+ distortion) and T_cam_table, so this module APPROXIMATES the depth
 * pixel rays with the CAM_B lens model including its distortion (see docs/decisions.md D-063). The
 * error is largest at the image corners; the table plane is a free calibration check (the height
 * map of an empty table should be flat, see the tests and the acc60 smoke tool).
 * Depth is the distance along the optical axis (z), so a pixel's point is z * (nx, ny, 1).
 *
 * Table frame: millimetres, +Z up; the grid covers the bounding box of the play-area polygon, cells
 * outside the polygon carry no data. Heights are z in table coordinates.
 *
 * Thread-safety: not thread-safe; use from one thread (the perception thread). Process() allocates
 * only inside OpenCV for the component analysis (grid sized, ~100 KB per frame), none for the
 * projection and filter steps.
 */
#pragma once

#include <memory>
#include <vector>

#include "PMTrack/Calib/TableFrame.h"

namespace pmt {

/** @brief Tunables of the depth channel (plan 3.5 defaults). */
struct DepthConfig {
    double cellMm = 4.0;             ///< Height-map grid cell.
    double thresholdMm = 8.0;        ///< Height above the table that counts as "something".
    int medianFrames = 3;            ///< Temporal median length (1 disables, max 3 supported).
    int holeFillCells = 2;           ///< Holes are filled from valid cells within this radius.
    int holeFillMinNeighbours = 6;   ///< ... if at least this many valid cells surround the hole.
    double holeFillMaxRangeMm = 6.0; ///< ... and their valid neighbours differ by at most this (else it is an occlusion shadow).
    double topGradientMm = 2.5;      ///< Top-surface samples differ from each image neighbour by at most this (excludes walls/edges).
    double minTopCoverage = 0.55;    ///< Below this share of the blob area seen as top surface, the pose uses the rectangle instead.
    double poseMaxAreaMm2 = 150000.0; ///< Blobs larger / taller / touching the border skip the sample-based pose (they are arms).
    double poseMaxHeightMm = 400.0;
    int openIterations = 1;          ///< Morphological opening (3x3) iterations.
    int closeIterations = 2;         ///< Morphological closing (3x3) iterations.
    double minBlobAreaMm2 = 600.0;   ///< Smaller components are dropped as noise.
    double interiorMarginMm = 8.0;   ///< Cells closer than this to a blob edge are excluded from height stats.
    double borderMarginMm = 8.0;     ///< A blob within this distance of the play-area edge touches the border.
    uint16_t minDepthMm = 150;       ///< Depth outside [min, max] is invalid.
    uint16_t maxDepthMm = 6000;
    /// Empty-table reference (0 = off): the first N frames after Create() are averaged per cell and that
    /// height is subtracted from every later frame, cancelling a static depth bias of the surface (a
    /// translucent or glossy top under projector light reads several mm off and in bands). No blobs are
    /// reported while learning; the table must be empty then. Cells seen in fewer than half of the
    /// learning frames keep the plain plane height.
    int backgroundFrames = 0;
};

/** @brief One connected component above the threshold. */
struct DepthBlob {
    int id = 0;                  ///< Index within the frame, 0-based (stable ordering: raster scan).
    int cellCount = 0;
    double areaMm2 = 0.0;
    double maxHeightMm = 0.0;    ///< Max over the interior cells (all cells when there is no interior).
    double meanHeightMm = 0.0;   ///< Mean over the interior cells.
    double heightStdMm = 0.0;    ///< Std dev over the interior cells (flatness of the top).
    Vec2 centroid;               ///< Cell centroid (table mm).
    // Smallest rotated rectangle around the thresholded cells (cell corners): geometry/shape test.
    Vec2 rectCenter;             ///< Table mm.
    double rectLongMm = 0.0, rectShortMm = 0.0;
    double rectangularity = 0.0; ///< areaMm2 / (rectLong * rectShort).
    // Pose from coverage-weighted second moments (weight = clamp(h / plateau height, 0, 1) per cell):
    // sub-cell accurate, because partial edge cells contribute in proportion to their coverage. For a
    // flat-topped rectangle these are its centre, side lengths and orientation.
    Vec2 poseCenter;             ///< Table mm.
    double poseLongMm = 0.0, poseShortMm = 0.0;
    double thetaDeg = 0.0;       ///< Direction of the long axis, CCW from +X in the table frame, in [0, 180).
    double topCoverage = 0.0;    ///< Footprint area of the top-surface samples / blob area (about 0.8-1.0 when the top is fully seen).
    bool poseFromSamples = false; ///< False: the pose fell back to the rectangle (top partly hidden in this frame, or no samples).
    Vec2 bboxMin, bboxMax;       ///< Axis-aligned bounds (table mm).
    bool touchesBorder = false;  ///< Within borderMarginMm of the play-area edge.
    std::vector<Vec2> hull;      ///< Convex hull (table mm), counter-clockwise.
};

/** @brief Output of one Process() call. */
struct DepthResult {
    std::vector<DepthBlob> blobs;
    int validPixels = 0;  ///< Depth pixels used.
    int filledCells = 0;  ///< Cells created by hole filling.
    double projectMs = 0.0, filterMs = 0.0, blobMs = 0.0, totalMs = 0.0;
};

class DepthChannel {
public:
    ~DepthChannel();
    DepthChannel(const DepthChannel&) = delete;
    DepthChannel& operator=(const DepthChannel&) = delete;

    /**
     * @brief Build the ray LUT and the grid. Takes ~0.1-1 s for 1280x800 (computed on all cores).
     * @param frame Camera (depth image geometry = this camera's size) and T_cam_table.
     * @param playArea Polygon in table mm (>= 3 points).
     */
    static Result Create(const TableFrame& frame, const std::vector<Vec2>& playArea,
                         const DepthConfig& cfg, std::unique_ptr<DepthChannel>* out);

    /** @brief Forget the temporal history (call when a stream restarts). A learned background is kept. */
    void Reset();

    /** @brief True while the empty-table reference is still being learned (see DepthConfig::backgroundFrames). */
    bool LearningBackground() const noexcept;
    /** @brief Drop the learned reference and learn it again from the next frames (no-op when disabled). */
    void RelearnBackground();

    /**
     * @brief Process one depth frame (uint16 mm, 0 = invalid), row-major w x h.
     * @return false if the frame size differs from the camera size.
     */
    bool Process(const uint16_t* depthMm, int w, int h, DepthResult* out);

    int cols() const noexcept;
    int rows() const noexcept;
    double cellMm() const noexcept;
    /** @brief Table mm of the grid's min corner (cell (0,0) covers [origin, origin + cell)). */
    Vec2 origin() const noexcept;
    /** @brief Filtered height map of the last frame, row-major rows x cols; NaN = no data. */
    const std::vector<float>& heightMap() const noexcept;
    /** @brief Grey debug image: 4 levels per mm above the table (0 for no data), saturating at 255. */
    void RenderHeightImage(uint8_t* out) const;

    /** @brief Share (0..1) of the play-area cells that hold data in the last frame; 1 if the area is empty. */
    double ValidCellRatio() const noexcept;

    /** @brief Table mm of the centre of grid cell (ix, iy). */
    Vec2 CellCentre(double ix, double iy) const noexcept;

private:
    DepthChannel();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace pmt
