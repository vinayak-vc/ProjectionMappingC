/**
 * @file BookFit.h
 * @brief Book fitter (plan 3.5 depth step 5): rectangularity, flat top, height range, size range ->
 *        x, y, theta (mod 180) from the oriented rectangle.
 *
 * Defaults mirror the `book.generic` catalogue entry (D-12): height 15-60 mm, footprint between
 * 120 x 90 and 320 x 240 mm. FromCatalog() reads sizeRangeMm / heightRangeMm of that entry.
 */
#pragma once

#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Perception/ObjectFit.h"

namespace pmt {

struct BookConfig {
    std::string typeId = "book.generic";
    double minRectangularity = 0.9;
    double maxTopStdMm = 4.0;              ///< Flat-top test: interior height std dev.
    double minHeightMm = 15.0, maxHeightMm = 60.0;
    double minLongMm = 120.0, minShortMm = 90.0; ///< Footprint range (long >= short).
    double maxLongMm = 320.0, maxShortMm = 240.0;
    double sizeToleranceMm = 8.0;          ///< Slack on the size range (measured sizes read a few mm small).

    /** @brief Defaults overridden by the catalogue entry @p typeId when present. */
    static BookConfig FromCatalog(const Catalog* catalog, const std::string& typeId = "book.generic");
};

class BookFitter final : public IObjectFitter {
public:
    explicit BookFitter(BookConfig cfg = {}) : cfg_(std::move(cfg)) {}
    bool Fit(const DepthBlob& blob, ObjectCandidate* out) const override;
    const BookConfig& config() const noexcept { return cfg_; }

private:
    BookConfig cfg_;
};

} // namespace pmt
