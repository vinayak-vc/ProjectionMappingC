/**
 * @file MoldFit.h
 * @brief Mold matcher (plan 3.5 depth step 6, M4-03): identifies a 3D-printed mold anywhere on the table
 *        and returns its pose, by comparing the observed height map with the catalogue's templates.
 *
 * Pipeline per blob (blobs the arm filter already rejected never get here):
 *  1. **Gate** each mold type: footprint area ratio, max height, and the earth-mover distance of the
 *     height distributions (a histogram L1 distance is useless here: a flat top on a bin edge flips
 *     bins under a 2 mm depth bias). Cheap, rejects grossly different objects before any search.
 *  2. **NCC sweep**: zero-mean normalised cross-correlation between the observed height patch and the
 *     template rotated by theta, over theta in [0, period) at coarseStepDeg, then +-fineRangeDeg around
 *     the best three coarse peaks at fineStepDeg. For every theta the template origin is placed so that
 *     the footprint centroids coincide. Cells without data (NaN, occlusion shadows) are skipped; cells
 *     where neither side is above the footprint threshold are ignored.
 *  3. **3-DOF ICP** (x, y, theta) on the observed points above the footprint threshold against the
 *     template's points (nearest neighbour in 3D, trimmed at icpPairRadiusMm, closed-form 2D rigid fit).
 *     A free height offset (|dz| <= maxHeightBiasMm) absorbs the stereo depth bias; it is not reported.
 *  4. **Accept** if NCC >= minNcc, ICP RMS <= maxIcpRmsMm and at least minMatchedFraction of the
 *     observed points found a partner. The best type/candidate by score wins.
 *
 * Pose convention (same as the template, D-073): x, y = table mm of the STL origin; thetaDeg = rotation of
 * the model about +Z, CCW from +X, in [0, 360) (folded into [0, 360/k) for c2/c4 symmetry types).
 *
 * Thread-safety: immutable after Create(); Fit/Match are const and keep no state.
 */
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "PMTrack/Catalog/MoldTemplate.h"
#include "PMTrack/Perception/ObjectFit.h"

namespace pmt {

struct MoldConfig {
    double minNcc = 0.75;
    double maxIcpRmsMm = 3.0;
    double minMatchedFraction = 0.7;
    double coarseStepDeg = 5.0;
    double fineStepDeg = 0.5;
    double fineRangeDeg = 5.0;
    int coarsePeaks = 3;              ///< Coarse candidates refined (distinct by > 3 steps).
    double areaRatioMin = 0.6, areaRatioMax = 1.5; ///< Observed footprint / template footprint.
    double heightTolMm = 10.0;        ///< |observed max height - template max height|.
    double histEmdMaxMm = 8.0;        ///< Earth-mover distance between the height distributions (mm); smooth under depth bias.
    int icpMaxIterations = 30;
    double icpPairRadiusMm = 14.0;
    double maxHeightBiasMm = 6.0;
    double footprintThresholdMm = kFootprintThresholdMm;
    int minPoints = 30;               ///< Fewer footprint cells than this: decline.
};

/** @brief Result of matching one blob (also used by tests). */
struct MoldMatch {
    int typeIndex = -1;
    std::string typeId;
    double x = 0.0, y = 0.0, thetaDeg = 0.0;
    double ncc = 0.0;            ///< NCC at the refined pose.
    double nccCoarse = 0.0;      ///< NCC of the winning sweep candidate before ICP.
    double icpRmsMm = 0.0;
    double matchedFraction = 0.0;
    double heightBiasMm = 0.0;
    int icpIterations = 0;
    double score = 0.0;
};

class MoldFitter final : public IObjectFitter {
public:
    /**
     * @brief Load the templates of every catalogue mold that has a model. Types whose STL is missing or
     * invalid are skipped and described in @p warnings (a bad STL must not disable the whole tracker).
     * Templates are read from / generated into the cache per @p tpl (runtime default: do not write).
     */
    static Result Create(const Catalog& catalog, const TemplateOptions& tpl, const MoldConfig& cfg,
                         std::unique_ptr<MoldFitter>* out, std::vector<std::string>* warnings = nullptr);

    /** @brief Build from already loaded templates (tests, tools). */
    struct TypeInput {
        std::string typeId;
        int symmetry = 1; ///< 1 none, 2 c2, 4 c4.
        HeightTemplate tpl;
    };
    static std::unique_ptr<MoldFitter> FromTemplates(std::vector<TypeInput> types, const MoldConfig& cfg);

    size_t typeCount() const noexcept { return types_.size(); }

    /** @brief Best match of @p blob against all types, or false (with @p why filled if given). */
    bool Match(const DepthBlob& blob, const HeightMapView& map, MoldMatch* out, std::string* why = nullptr) const;

    bool Fit(const DepthBlob& /*blob*/, ObjectCandidate* /*out*/) const override { return false; } // needs the map
    bool FitWithMap(const DepthBlob& blob, const HeightMapView& map, ObjectCandidate* out) const override;

    const MoldConfig& config() const noexcept { return cfg_; }

private:
    struct Type {
        std::string typeId;
        int symmetry = 1;
        HeightTemplate tpl;
        double centroidX = 0.0, centroidY = 0.0; ///< Footprint centroid in the model frame (mm).
        std::vector<float> hist;                 ///< Height histogram of the footprint cells.
    };
    MoldFitter() = default;
    static void Prepare(Type* t, const MoldConfig& cfg);

    MoldConfig cfg_;
    std::vector<Type> types_;
};

} // namespace pmt
