/**
 * @file DepthPerception.h
 * @brief The depth path of the perception thread: DepthChannel -> arm filter -> fitters.
 *
 * Replaces the placeholder objects of TrackerCore once a rig profile is loaded and the depth frame
 * matches the rig camera. Fitters are tried in order for every non-arm blob; the default list holds
 * the BookFitter (add molds etc. with AddFitter()). Blobs no fitter accepts are reported as
 * `unclassified` (future mold matching works on those).
 *
 * Thread-safety: single thread (the perception thread).
 */
#pragma once

#include <memory>
#include <vector>

#include "PMTrack/Perception/ArmFilter.h"
#include "PMTrack/Perception/BookFit.h"
#include "PMTrack/Perception/DepthChannel.h"
#include "PMTrack/Perception/GenericFit.h"
#include "PMTrack/Perception/MoldFit.h"

namespace pmt {

struct DepthPerceptionConfig {
    DepthConfig depth;
    ArmConfig arm;
    BookConfig book;
    MoldConfig mold;
};

/** @brief Everything the depth path found in one frame. */
struct PerceptionFrame {
    DepthResult depth;                           ///< All blobs of the frame.
    std::vector<OcclusionZone> zones;            ///< Arm/hand blobs (occlusion, never objects).
    std::vector<ObjectCandidate> candidates;     ///< Accepted objects.
    std::vector<size_t> unclassified;            ///< Non-arm blobs (indices into depth.blobs) no fitter accepted.
};

class DepthPerception {
public:
    /** @brief Build for a camera/table frame; @p catalog (may be null) supplies the book ranges. */
    static Result Create(const TableFrame& frame, const std::vector<Vec2>& playArea, const Catalog* catalog,
                         DepthPerceptionConfig cfg, std::unique_ptr<DepthPerception>* out);

    /** @brief Append a fitter (tried after the existing ones). */
    void AddFitter(std::unique_ptr<IObjectFitter> f) { fitters_.push_back(std::move(f)); }
    void Reset() { channel_->Reset(); }
    /** @return false if the frame size does not match the camera. */
    bool Process(const uint16_t* depthMm, int w, int h, PerceptionFrame* out);

    const DepthChannel& channel() const noexcept { return *channel_; }
    /** @brief Number of fitters (mold matcher if any mold template loaded, books, then object.generic if catalogued). */
    size_t fitterCount() const noexcept { return fitters_.size(); }
    const DepthPerceptionConfig& config() const noexcept { return cfg_; }

private:
    DepthPerception() = default;
    DepthPerceptionConfig cfg_;
    std::unique_ptr<DepthChannel> channel_;
    std::vector<std::unique_ptr<IObjectFitter>> fitters_;
};

} // namespace pmt
