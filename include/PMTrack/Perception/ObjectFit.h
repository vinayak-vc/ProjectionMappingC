/**
 * @file ObjectFit.h
 * @brief Object candidates produced from depth blobs and the fitter extension point.
 *
 * IObjectFitter is where further depth-based classes plug in: the M4 mold matcher (height-map template
 * NCC + ICP, plan 3.5 step 6) implements it next to BookFitter, and a fitter list in DepthPerception
 * is tried in order (first that accepts a blob wins). Card (glyph) detection is a separate channel and
 * will feed the same ObjectCandidate type into fusion.
 *
 * Thread-safety: fitters are immutable after construction (const Fit()).
 */
#pragma once

#include <string>
#include <vector>

#include "PMTrack/C_API/Types.h"
#include "PMTrack/Perception/DepthChannel.h"

namespace pmt {

/** @brief A classified, posed object seen in one frame (table frame, mm / degrees). */
struct ObjectCandidate {
    pmt_class_t cls = PMT_CLASS_BOOK;
    std::string typeId;           ///< Catalogue type id (e.g. "book.generic").
    int instanceId = -1;
    int team = -1;
    double x = 0.0, y = 0.0;      ///< Table mm.
    double thetaDeg = 0.0;        ///< Degrees; for symmetric classes folded into [0, 180).
    double heightMm = 0.0;
    double longMm = 0.0, shortMm = 0.0;
    double confidence = 0.0;      ///< [0, 1].
    int blobId = -1;
    /// Optional exact footprint outline (SKIN-01): a simple polygon, counter-clockwise, in the candidate's LOCAL
    /// frame (mm, origin at x/y, +X along thetaDeg). Empty = unknown (the rectangle longMm x shortMm is all there is).
    std::vector<Vec2> outline;
};

/** @brief Read-only view of the filtered height map of the frame (table mm; NaN = no data). */
struct HeightMapView {
    const float* h = nullptr; ///< rows x cols, row-major.
    int cols = 0, rows = 0;
    double cellMm = 4.0;
    Vec2 origin;              ///< Table mm of the min corner of cell (0, 0).
    /** @brief Table mm of the centre of cell (ix, iy). */
    Vec2 Centre(int ix, int iy) const noexcept {
        return Vec2{origin.x + (static_cast<double>(ix) + 0.5) * cellMm, origin.y + (static_cast<double>(iy) + 0.5) * cellMm};
    }
};

/** @brief Turns one non-arm blob into an object candidate, or declines. */
class IObjectFitter {
public:
    virtual ~IObjectFitter() = default;
    /** @return true and fill @p out if the blob is this fitter's class. */
    virtual bool Fit(const DepthBlob& blob, ObjectCandidate* out) const = 0;
    /**
     * @brief Same as Fit() for fitters that need the height cells (the mold matcher). The default ignores
     * the map. DepthPerception calls this one.
     */
    virtual bool FitWithMap(const DepthBlob& blob, const HeightMapView& /*map*/, ObjectCandidate* out) const {
        return Fit(blob, out);
    }
};

} // namespace pmt
