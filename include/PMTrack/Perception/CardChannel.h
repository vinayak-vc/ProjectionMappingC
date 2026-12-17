/**
 * @file CardChannel.h
 * @brief Card (glyph tile) perception, plan 3.5 "Card channel" (M2-07): ArUco detection on the IR/mono
 *        frame with sub-pixel corners, table pose from the 4 corners, size check, catalogue mapping.
 *
 * Pipeline per IR frame:
 *  1. Detection: full frame every `fullFrameEvery`-th frame, otherwise only regions of interest around
 *     the markers seen recently (cuts the cost; new cards wait at most one frame for the next full
 *     frame). Corner refinement is cv::aruco::CORNER_REFINE_SUBPIX (same as the Python lab tool).
 *  2. Pose: the detector's 4 corners are refined by fitting the glyph's four straight edges: sub-pixel edge
 *     points (half-level crossings along the side normals, ~8 per side) are undistorted individually (Lens, via
 *     TableFrame::PixelToTable; no image remap), intersected with the plane at the card top, fitted with
 *     lines ON THE PLANE and intersected again (this removes the corner bias that lens-curved edges cause in
 *     the detector's corner refinement; falls back to the detector corners if a fit fails).
 *     Corner rays are cast onto the plane the same way; centre = mean of the corners, theta = direction of the
 *     glyph's right edge (corner 0 -> corner 1), CCW from table +X in [0, 360) (doc 06 canonical
 *     orientation: glyph right = +X, glyph up = +Y at theta 0). If a depth channel is given and the card
 *     rests on something taller than ~8 mm (a book), the plane height is taken from the height map and
 *     the pose re-solved (otherwise the parallax of a 30 mm book is ~15 mm at the table edge).
 *  3. Size check: measured side vs the catalogue type's glyphSizeMm (+-15 %), and the four sides must agree
 *     (rejects misreads, edge-on views).
 *  4. Mapping: glyph id -> typeId / instance / team via the Catalog. Unknown ids are counted, not
 *     reported. Ids 46..49 (corner markers, D-21) never become objects; they are returned separately for
 *     the C6 health check.
 *
 * Thread-safety: not thread-safe; use from the perception thread.
 */
#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "PMTrack/Calib/TableFrame.h"
#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Perception/DepthChannel.h"
#include "PMTrack/Perception/ObjectFit.h"

namespace pmt {

struct CardConfig {
    std::string dictionary;          ///< "aruco-4x4-50" style; empty = taken from the catalogue (card types).
    int fullFrameEvery = 2;          ///< Full-frame detection period in frames (1 = every frame).
    int roiMemoryFrames = 8;         ///< A marker keeps its ROI alive this many frames after the last sighting.
    double sizeTolerance = 0.15;     ///< +-15 % of the catalogue glyph size.
    double maxSideRatio = 1.3;       ///< Longest / shortest measured side of the glyph quad.
    int cornerMarkerIdMin = 46, cornerMarkerIdMax = 49; ///< Reserved ids (never objects).
    double minPerimeterPx = 48.0;    ///< Detector: smaller candidate quads are ignored.
    double maxPerimeterPx = 640.0;   ///< ... larger ones too.
    double roiMarginPx = 20.0;       ///< ROI = marker bounding box grown by this + roiMarginRel x size.
    double roiMarginRel = 0.75;
    double supportMinHeightMm = 8.0; ///< Heights above this under a card count as a supporting book.
    double threshConstant = 12.0;    ///< Adaptive threshold offset (grey levels): higher = fewer speckle contours on a noisy/cluttered image.
    int threshWinMin = 3, threshWinMax = 23, threshWinStep = 10; ///< Adaptive threshold window sizes tried by the detector (px).
    bool edgeRefine = true;          ///< Fit the 4 glyph edges (sub-pixel edge points, straight lines on the table plane) instead of trusting the detector corners.
    int refineWinPx = 5;             ///< Sub-pixel corner refinement: max window half size (px) ...
    float refineRelWin = 0.3f;       ///< ... and window relative to the glyph cell size (OpenCV relativeCornerRefinmentWinSize).
    double defaultGlyphMm = 80.0;    ///< For types without glyphSizeMm.
};

/** @brief One accepted corner marker (ids 46..49) for the health check. */
struct MarkerPose {
    int id = -1;
    std::array<Vec2, 4> px{};  ///< Sub-pixel corners as detected (TL, TR, BR, BL of the glyph).
    std::array<Vec2, 4> mm{};  ///< Corners on the table plane (table mm).
    Vec2 center;
    double thetaDeg = 0.0, sizeMm = 0.0;
};

/** @brief Everything the card channel found in one frame. */
struct CardFrame {
    std::vector<ObjectCandidate> cards;        ///< Accepted cards (cls CARD, typeId, instance, team set).
    std::vector<MarkerPose> cornerMarkers;     ///< Reserved ids 46..49.
    int markersSeen = 0;                       ///< Raw detections.
    int rejectedSize = 0, rejectedUnknown = 0, rejectedShape = 0, rejectedDuplicate = 0;
    bool fullFrame = false;
    int roiCount = 0;
    double ms = 0.0;                           ///< Time of this Process() call.
};

class CardChannel {
public:
    ~CardChannel();
    CardChannel(const CardChannel&) = delete;
    CardChannel& operator=(const CardChannel&) = delete;

    /**
     * @param catalog Supplies the glyph map and sizes (required: without it no id has a meaning).
     * @return failure for an unknown dictionary, no card types, or inconsistent dictionaries.
     */
    static Result Create(const TableFrame& frame, const Catalog* catalog, CardConfig cfg,
                         std::unique_ptr<CardChannel>* out);

    /** @brief Forget the ROI memory and restart the full-frame cycle (call when a stream restarts). */
    void Reset();

    /**
     * @brief Process one IR frame (8-bit, row-major w x h).
     * @param depth Optional: the depth channel whose last height map gives the support height under
     *              each card (card on a book). May be null.
     * @return false if the frame size differs from the camera size.
     */
    bool Process(const uint8_t* ir, int w, int h, const DepthChannel* depth, CardFrame* out);

    /** @brief Support height (mm above the table, 0 = on the table) under a table point from a height map. */
    static double SupportHeight(const DepthChannel& depth, double x, double y, double minHeightMm);

    const CardConfig& config() const noexcept { return cfg_; }

private:
    CardChannel();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    CardConfig cfg_;
};

} // namespace pmt
