/**
 * @file ReadabilityMap.h
 * @brief Grid of local resolution (mm per pixel) over the play surface, from the lens model (C5).
 *
 * mm/px at a cell is taken along the worst axis: 1 / smallest singular value of the Jacobian of
 * table-mm -> pixel. minGlyphMm = pxNeeded x mm/px (doc 01 section 4.4: 24 px minimum glyph).
 * Cells outside the image are unreadable (mm/px = +infinity).
 *
 * Thread-safety: immutable after Build(); all methods const.
 */
#pragma once

#include <limits>
#include <vector>

#include "PMTrack/Calib/TableFrame.h"

namespace pmt {

/** @brief Readability grid. */
class ReadabilityMap {
public:
    /** @brief Build from a table frame and the profile's table size / cellMm / pxNeeded. */
    static Result Build(const TableFrame& frame, const RigProfile& profile, ReadabilityMap* out);

    int cols() const noexcept { return cols_; }
    int rows() const noexcept { return rows_; }
    double cellMm() const noexcept { return cellMm_; }
    double pxNeeded() const noexcept { return pxNeeded_; }
    double widthMm() const noexcept { return widthMm_; }
    double heightMm() const noexcept { return heightMm_; }

    /** @brief mm/px of cell (col,row); row-major, origin at (-width/2, -height/2). */
    float MmPerPxCell(int col, int row) const {
        return grid_[static_cast<size_t>(row) * static_cast<size_t>(cols_) +
                     static_cast<size_t>(col)];
    }

    /** @brief mm/px at a table point (nearest cell); +infinity outside the table or image. */
    float MmPerPxAt(double xMm, double yMm) const;

    /** @brief Smallest readable glyph (mm) at a table point: pxNeeded x mm/px. */
    float MinGlyphMmAt(double xMm, double yMm) const {
        return static_cast<float>(pxNeeded_) * MmPerPxAt(xMm, yMm);
    }

    /** @brief Fraction of table cells where a glyph of @p glyphMm is readable. */
    double ReadableFraction(double glyphMm) const;

    /** @brief Raw grid (rows*cols mm/px values). */
    const std::vector<float>& grid() const noexcept { return grid_; }

private:
    int cols_ = 0, rows_ = 0;
    double cellMm_ = 10.0, pxNeeded_ = 24.0, widthMm_ = 0.0, heightMm_ = 0.0;
    std::vector<float> grid_;
};

} // namespace pmt
