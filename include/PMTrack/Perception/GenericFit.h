/**
 * @file GenericFit.h
 * @brief Catch-all fitter: any solid, non-arm blob that no class fitter accepted (a phone, a power strip,
 *        a screwdriver) becomes an `object.generic` candidate posed from the blob's oriented rectangle.
 *
 * Opt-in through the catalogue: DepthPerception adds it LAST, and only when the catalogue holds the type
 * id (default "object.generic", class "book" so it travels as a depth-only rigid object). Size and height
 * limits come from that entry's sizeRangeMm / heightRangeMm when present. Experiences that do not list
 * the type simply ignore it, so a show catalogue without the entry behaves exactly as before.
 *
 * Thread-safety: immutable after construction (const Fit()).
 */
#pragma once

#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Perception/ObjectFit.h"

namespace pmt {

struct GenericConfig {
    std::string typeId = "object.generic";
    double minHeightMm = 6.0, maxHeightMm = 300.0; ///< Max height over the blob.
    double minLongMm = 40.0, minShortMm = 8.0;     ///< Footprint range (long >= short).
    double maxLongMm = 500.0, maxShortMm = 400.0;
    double minAreaMm2 = 2000.0;                    ///< Rejects depth speckle (bench: false blobs ~900 mm2; a phone ~11000).

    /** @brief Defaults overridden by the catalogue entry @p typeId; @p found tells whether it exists. */
    static GenericConfig FromCatalog(const Catalog* catalog, bool* found,
                                     const std::string& typeId = "object.generic");
};

class GenericFitter final : public IObjectFitter {
public:
    explicit GenericFitter(GenericConfig cfg = {}) : cfg_(std::move(cfg)) {}
    bool Fit(const DepthBlob& blob, ObjectCandidate* out) const override;
    const GenericConfig& config() const noexcept { return cfg_; }

private:
    GenericConfig cfg_;
};

} // namespace pmt
