/**
 * @file DepthPerception.cpp
 */
#include "PMTrack/Perception/DepthPerception.h"

#include <algorithm>

#include "PMTrack/Core/Log.h"

namespace pmt {

Result DepthPerception::Create(const TableFrame& frame, const std::vector<Vec2>& playArea,
                               const Catalog* catalog, DepthPerceptionConfig cfg,
                               std::unique_ptr<DepthPerception>* out) {
    auto p = std::unique_ptr<DepthPerception>(new DepthPerception());
    p->cfg_ = std::move(cfg);
    if (catalog != nullptr)
        p->cfg_.book = BookConfig::FromCatalog(catalog, p->cfg_.book.typeId);
    Result r = DepthChannel::Create(frame, playArea, p->cfg_.depth, &p->channel_);
    if (!r)
        return r;
    // Molds first: their matcher is gated (area, height, histogram) and rejects books by correlation, while a
    // mold with a rectangular footprint would otherwise be taken by the book fitter. Templates are read from
    // the cache or generated in memory (never written at runtime); a broken STL only disables that mold.
    if (catalog != nullptr) {
        TemplateOptions tpl;
        tpl.cellMm = static_cast<float>(std::clamp(p->cfg_.depth.cellMm, 1.0, 20.0));
        tpl.writeCache = false;
        std::unique_ptr<MoldFitter> molds;
        std::vector<std::string> warnings;
        if (MoldFitter::Create(*catalog, tpl, p->cfg_.mold, &molds, &warnings) && molds && molds->typeCount() > 0)
            p->fitters_.push_back(std::move(molds));
        for (const std::string& w : warnings)
            if (log::Enabled(pmsdk::LogLevel::Warn))
                log::Warn(w);
    }
    p->fitters_.push_back(std::make_unique<BookFitter>(p->cfg_.book));
    // Catch-all last, opt-in by catalogue entry (object.generic): anything solid that no class took.
    bool hasGeneric = false;
    GenericConfig generic = GenericConfig::FromCatalog(catalog, &hasGeneric);
    if (hasGeneric)
        p->fitters_.push_back(std::make_unique<GenericFitter>(generic));
    *out = std::move(p);
    return Result::Ok();
}

bool DepthPerception::Process(const uint16_t* depthMm, int w, int h, PerceptionFrame* out) {
    out->zones.clear();
    out->candidates.clear();
    out->unclassified.clear();
    if (!channel_->Process(depthMm, w, h, &out->depth))
        return false;
    HeightMapView view;
    view.h = channel_->heightMap().data();
    view.cols = channel_->cols();
    view.rows = channel_->rows();
    view.cellMm = channel_->cellMm();
    view.origin = channel_->origin();
    ArmClassification arms = ClassifyArms(out->depth.blobs, cfg_.arm);
    out->zones = std::move(arms.zones);
    for (size_t idx : arms.objectBlobIndex) {
        const DepthBlob& b = out->depth.blobs[idx];
        ObjectCandidate c;
        bool accepted = false;
        for (const auto& f : fitters_) {
            if (f->FitWithMap(b, view, &c)) {
                accepted = true;
                break;
            }
        }
        if (accepted)
            out->candidates.push_back(std::move(c));
        else
            out->unclassified.push_back(idx);
    }
    return true;
}

} // namespace pmt
