/**
 * @file ReadabilityMap.cpp
 * @brief Local mm/px grid from the lens model (C5).
 */
#include "PMTrack/Calib/ReadabilityMap.h"

#include <algorithm>
#include <cmath>

namespace pmt {

Result ReadabilityMap::Build(const TableFrame& frame, const RigProfile& profile,
                             ReadabilityMap* out) {
    const double cell = profile.readabilityCellMm;
    if (!(cell > 0.0) || !(profile.tableWidthMm > 0.0) || !(profile.tableHeightMm > 0.0)) {
        return Result::Fail("readability: invalid cell or table size");
    }
    const double cols = std::ceil(profile.tableWidthMm / cell),
                 rows = std::ceil(profile.tableHeightMm / cell);
    if (cols * rows > 4.0e6)
        return Result::Fail("readability: grid too large (increase readability.cellMm)");
    ReadabilityMap m;
    m.cols_ = static_cast<int>(cols);
    m.rows_ = static_cast<int>(rows);
    m.cellMm_ = cell;
    m.pxNeeded_ = profile.readabilityPxNeeded;
    m.widthMm_ = profile.tableWidthMm;
    m.heightMm_ = profile.tableHeightMm;
    m.grid_.assign(static_cast<size_t>(m.cols_) * static_cast<size_t>(m.rows_),
                   std::numeric_limits<float>::infinity());

    const double x0 = -profile.tableWidthMm / 2.0, y0 = -profile.tableHeightMm / 2.0;
    const double h = 1.0; // mm, finite-difference half step
    for (int r = 0; r < m.rows_; ++r) {
        for (int c = 0; c < m.cols_; ++c) {
            const double x = std::min(x0 + (c + 0.5) * cell, profile.tableWidthMm / 2.0);
            const double y = std::min(y0 + (r + 0.5) * cell, profile.tableHeightMm / 2.0);
            Vec2 p0, xp, xm, yp, ym;
            if (!frame.TableToPixel(x, y, 0, &p0) || !frame.InImage(p0))
                continue;
            if (!frame.TableToPixel(x + h, y, 0, &xp) || !frame.TableToPixel(x - h, y, 0, &xm) ||
                !frame.TableToPixel(x, y + h, 0, &yp) || !frame.TableToPixel(x, y - h, 0, &ym)) {
                continue;
            }
            // J: pixels per mm. Smallest singular value of J = worst-axis (coarsest) direction.
            const double a = (xp.x - xm.x) / (2 * h), b = (yp.x - ym.x) / (2 * h);
            const double cc = (xp.y - xm.y) / (2 * h), d = (yp.y - ym.y) / (2 * h);
            const double e = a * a + cc * cc, f = a * b + cc * d, g = b * b + d * d; // J^T J
            const double tr = e + g, det = e * g - f * f;
            const double disc = std::sqrt(std::max(0.0, tr * tr / 4.0 - det));
            const double lamMin = tr / 2.0 - disc;
            if (lamMin <= 1e-12)
                continue;
            m.grid_[static_cast<size_t>(r) * static_cast<size_t>(m.cols_) +
                    static_cast<size_t>(c)] = static_cast<float>(1.0 / std::sqrt(lamMin));
        }
    }
    if (out != nullptr)
        *out = std::move(m);
    return Result::Ok();
}

float ReadabilityMap::MmPerPxAt(double xMm, double yMm) const {
    const double fx = (xMm + widthMm_ / 2.0) / cellMm_, fy = (yMm + heightMm_ / 2.0) / cellMm_;
    if (fx < 0.0 || fy < 0.0 || fx >= cols_ || fy >= rows_)
        return std::numeric_limits<float>::infinity();
    return MmPerPxCell(static_cast<int>(fx), static_cast<int>(fy));
}

double ReadabilityMap::ReadableFraction(double glyphMm) const {
    if (grid_.empty())
        return 0.0;
    size_t ok = 0;
    for (float v : grid_) {
        if (std::isfinite(v) && pxNeeded_ * static_cast<double>(v) <= glyphMm)
            ++ok;
    }
    return static_cast<double>(ok) / static_cast<double>(grid_.size());
}

} // namespace pmt
