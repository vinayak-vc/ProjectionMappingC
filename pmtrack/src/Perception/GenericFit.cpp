/**
 * @file GenericFit.cpp
 */
#include "PMTrack/Perception/GenericFit.h"

#include <algorithm>

namespace pmt {

GenericConfig GenericConfig::FromCatalog(const Catalog* catalog, bool* found, const std::string& typeId) {
    GenericConfig c;
    c.typeId = typeId;
    const ObjectType* t = catalog != nullptr ? catalog->FindType(typeId) : nullptr;
    if (found != nullptr)
        *found = t != nullptr;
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

bool GenericFitter::Fit(const DepthBlob& b, ObjectCandidate* out) const {
    if (b.areaMm2 < cfg_.minAreaMm2)
        return false;
    if (b.maxHeightMm < cfg_.minHeightMm || b.maxHeightMm > cfg_.maxHeightMm)
        return false;
    // The rectangle sizes are robust for any shape; the sample-based pose only for flat tops.
    const double lg = std::max(b.rectLongMm, b.rectShortMm), sh = std::min(b.rectLongMm, b.rectShortMm);
    if (lg < cfg_.minLongMm || lg > cfg_.maxLongMm || sh < cfg_.minShortMm || sh > cfg_.maxShortMm)
        return false;
    out->cls = PMT_CLASS_BOOK; // depth-only rigid object, theta mod 180
    out->typeId = cfg_.typeId;
    out->instanceId = -1;
    out->team = -1;
    out->x = b.poseCenter.x;
    out->y = b.poseCenter.y;
    out->thetaDeg = b.thetaDeg;
    out->heightMm = b.maxHeightMm;
    out->longMm = lg;
    out->shortMm = sh;
    out->confidence = 0.6; // shape-agnostic: a fixed, modest confidence
    out->blobId = b.id;
    return true;
}

} // namespace pmt
