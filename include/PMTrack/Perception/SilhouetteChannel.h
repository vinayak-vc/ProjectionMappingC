/**
 * @file SilhouetteChannel.h
 * @brief Camera-image object detection for a projected table: objects are much darker than the projected
 *        light around them in the IR (mono) image, so dark-on-bright regions inside the play area become
 *        `object.generic` candidates. A fallback for surfaces where stereo depth fails under projection
 *        (projector light swamps the IR dot pattern; translucent or glossy tops).
 *
 * Steps per frame: 5x5 median (removes the IR dots) -> local brightness estimate (1/8 scale, max filter
 * of about the largest object, then box blur) -> dark mask (pixel < darkRatio * local brightness, where the
 * brightness shows the projection is on) -> table grid via a per-pixel LUT (ray hits the table plane z = 0;
 * a cell is dark when most of its pixels are) -> open/close -> components -> rotated rectangle.
 *
 * Limits: needs bright content under and around objects (a dark scene hides them); objects darker than the
 * surface only; dark pieces within groupGapMm are one object; positions are the footprint on the table plane as seen from the camera, so tall objects are
 * displaced away from the camera by their height (parallax). Hands are dark too and come out as objects.
 *
 * Thread-safety: single thread (the perception thread).
 */
#pragma once

#include <memory>
#include <vector>

#include "PMTrack/Calib/TableFrame.h"
#include "PMTrack/Perception/ObjectFit.h"

namespace pmt {

struct SilhouetteConfig {
    std::string typeId = "object.generic";
    double cellMm = 4.0;
    /// A pixel is dark below this fraction of the local brightness. Bench: objects 0.1-0.3, orange Liquid swirl
    /// arms 0.6-0.7 (0.55 let the swirls merge objects into one blob).
    double darkRatio = 0.4;
    int minBrightness = 40;      ///< Local brightness (0..255) below which nothing is judged (projection off).
    double cellDarkShare = 0.5;  ///< Share of a cell's pixels that must be dark.
    double minAreaMm2 = 1500.0;  ///< Smaller components are noise.
    double groupGapMm = 16.0;    ///< Dark pieces closer than this are one object (light parts split dark objects).
    double maxAreaMm2 = 150000.0; ///< Larger ones (an arm across the table, the projector switched off) are ignored.
    /// Outline (SKIN-01): the group's dark cells with gaps up to groupGapMm closed, traced at 1/4 cell and
    /// simplified (Douglas-Peucker) to at most this many points. 0 = no outline.
    int outlineMaxPoints = 64;
    double outlineToleranceMm = 2.0; ///< Douglas-Peucker tolerance (raised if the point limit needs it).
};

/**
 * @brief Outline of one binary region on a grid (exposed for tests): @p mask (CV_8U, 0/255, rows along +Y) cells of
 *        @p cellMm with cell (0, 0)'s min corner at @p origin; gaps up to @p closeCells closed; traced at 1/4 cell;
 *        simplified to <= @p maxPoints with tolerance >= @p tolMm. Returns a counter-clockwise polygon in TABLE mm
 *        (largest outer contour), or empty when there is none.
 */
std::vector<Vec2> TraceGridOutline(const uint8_t* mask, int cols, int rows, double cellMm, Vec2 origin, int closeCells,
                                   int maxPoints, double tolMm);

/** @brief Table-frame polygon -> local frame of a pose (origin x/y, +X along thetaDeg). */
std::vector<Vec2> ToLocalFrame(const std::vector<Vec2>& table, double x, double y, double thetaDeg);

class SilhouetteChannel {
public:
    ~SilhouetteChannel();
    SilhouetteChannel(const SilhouetteChannel&) = delete;
    SilhouetteChannel& operator=(const SilhouetteChannel&) = delete;

    /** @brief Build the pixel -> cell LUT for the camera of @p frame over the play-area polygon. */
    static Result Create(const TableFrame& frame, const std::vector<Vec2>& playArea, const SilhouetteConfig& cfg,
                         std::unique_ptr<SilhouetteChannel>* out);

    /**
     * @brief Detect dark objects in one IR frame (8-bit, row-major w x h, the camera's size).
     * @return false if the frame size differs from the camera size.
     */
    bool Process(const uint8_t* ir, int w, int h, std::vector<ObjectCandidate>* out);

    /** @brief Milliseconds spent in the last Process(). */
    double lastMs() const noexcept;

private:
    SilhouetteChannel();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace pmt
