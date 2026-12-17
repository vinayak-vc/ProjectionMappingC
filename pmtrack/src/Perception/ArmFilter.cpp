/**
 * @file ArmFilter.cpp
 */
#include "PMTrack/Perception/ArmFilter.h"

#include <cmath>

namespace pmt {

bool OcclusionZone::Contains(Vec2 p, double marginMm) const noexcept {
    if (p.x < bboxMin.x - marginMm || p.x > bboxMax.x + marginMm || p.y < bboxMin.y - marginMm ||
        p.y > bboxMax.y + marginMm)
        return false;
    if (hull.size() < 3) // degenerate: use the box
        return true;
    for (size_t i = 0, n = hull.size(); i < n; ++i) {
        const Vec2& a = hull[i];
        const Vec2& b = hull[(i + 1) % n];
        const double ex = b.x - a.x, ey = b.y - a.y;
        const double len = std::hypot(ex, ey);
        if (len < 1e-9)
            continue;
        // Signed distance to the edge, positive on the inside of a counter-clockwise polygon.
        const double dist = (ex * (p.y - a.y) - ey * (p.x - a.x)) / len;
        if (dist < -marginMm)
            return false;
    }
    return true;
}

ArmClassification ClassifyArms(const std::vector<DepthBlob>& blobs, const ArmConfig& cfg) {
    ArmClassification out;
    for (size_t i = 0; i < blobs.size(); ++i) {
        const DepthBlob& b = blobs[i];
        uint32_t reasons = 0;
        if (b.touchesBorder)
            reasons |= kArmTouchesBorder;
        if (b.maxHeightMm > cfg.maxObjectHeightMm)
            reasons |= kArmTooTall;
        if (b.areaMm2 > cfg.maxObjectAreaMm2)
            reasons |= kArmTooLarge;
        if (reasons == 0) {
            out.objectBlobIndex.push_back(i);
            continue;
        }
        OcclusionZone z;
        z.blobId = b.id;
        z.reasons = reasons;
        z.centroid = b.centroid;
        z.bboxMin = b.bboxMin;
        z.bboxMax = b.bboxMax;
        z.areaMm2 = b.areaMm2;
        z.maxHeightMm = b.maxHeightMm;
        z.hull = b.hull;
        out.zones.push_back(std::move(z));
    }
    return out;
}

} // namespace pmt
