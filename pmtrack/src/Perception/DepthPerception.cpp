/**
 * @file DepthPerception.cpp
 */
#include "PMTrack/Perception/DepthPerception.h"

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
    p->fitters_.push_back(std::make_unique<BookFitter>(p->cfg_.book));
    *out = std::move(p);
    return Result::Ok();
}

bool DepthPerception::Process(const uint16_t* depthMm, int w, int h, PerceptionFrame* out) {
    out->zones.clear();
    out->candidates.clear();
    out->unclassified.clear();
    if (!channel_->Process(depthMm, w, h, &out->depth))
        return false;
    ArmClassification arms = ClassifyArms(out->depth.blobs, cfg_.arm);
    out->zones = std::move(arms.zones);
    for (size_t idx : arms.objectBlobIndex) {
        const DepthBlob& b = out->depth.blobs[idx];
        ObjectCandidate c;
        bool accepted = false;
        for (const auto& f : fitters_) {
            if (f->Fit(b, &c)) {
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
