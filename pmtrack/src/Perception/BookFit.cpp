/**
 * @file BookFit.cpp
 */
#include "PMTrack/Perception/BookFit.h"

#include <algorithm>
#include <cmath>

namespace pmt {

BookConfig BookConfig::FromCatalog(const Catalog* catalog, const std::string& typeId) {
    BookConfig c;
    c.typeId = typeId;
    const ObjectType* t = catalog != nullptr ? catalog->FindType(typeId) : nullptr;
    if (t == nullptr)
        return c;
    if (t->hasHeightRange) {
        c.minHeightMm = t->heightRangeMm[0];
        c.maxHeightMm = t->heightRangeMm[1];
    }
    if (t->hasSizeRange) {
        c.minLongMm = std::max(t->sizeRangeMinMm[0], t->sizeRangeMinMm[1]);
        c.minShortMm = std::min(t->sizeRangeMinMm[0], t->sizeRangeMinMm[1]);
        c.maxLongMm = std::max(t->sizeRangeMaxMm[0], t->sizeRangeMaxMm[1]);
        c.maxShortMm = std::min(t->sizeRangeMaxMm[0], t->sizeRangeMaxMm[1]);
    }
    return c;
}

bool BookFitter::Fit(const DepthBlob& b, ObjectCandidate* out) const {
    if (b.rectangularity < cfg_.minRectangularity)
        return false;
    if (b.heightStdMm >= cfg_.maxTopStdMm)
        return false;
    if (b.meanHeightMm < cfg_.minHeightMm || b.meanHeightMm > cfg_.maxHeightMm)
        return false;
    // Size check against the catalogue range (pose sizes read a few mm small: see DepthBlob).
    const double tol = cfg_.sizeToleranceMm;
    const double lg = b.poseLongMm, sh = b.poseShortMm;
    if (lg < cfg_.minLongMm - tol || lg > cfg_.maxLongMm + tol || sh < cfg_.minShortMm - tol ||
        sh > cfg_.maxShortMm + tol)
        return false;
    out->cls = PMT_CLASS_BOOK;
    out->typeId = cfg_.typeId;
    out->instanceId = -1;
    out->team = -1;
    out->x = b.poseCenter.x;
    out->y = b.poseCenter.y;
    out->thetaDeg = b.thetaDeg; // already in [0, 180): books are symmetric in v1
    out->heightMm = b.meanHeightMm;
    out->longMm = lg;
    out->shortMm = sh;
    // Confidence: how rectangular and how flat (a clean rectangle with a flat top is 1.0).
    const double rect = std::clamp((b.rectangularity - cfg_.minRectangularity) /
                                       std::max(1e-6, 1.0 - cfg_.minRectangularity),
                                   0.0, 1.0);
    const double flat = std::clamp(1.0 - b.heightStdMm / cfg_.maxTopStdMm, 0.0, 1.0);
    out->confidence = 0.5 + 0.25 * rect + 0.25 * flat;
    out->blobId = b.id;
    return true;
}

} // namespace pmt
