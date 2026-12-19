/**
 * @file TrackerCore.cpp
 * @brief Tracker object: rig/catalogue loading, capture and perception threads, snapshots.
 */
#include "PMTrack/Pipeline/TrackerCore.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "PMTrack/Core/Log.h"
#include <nlohmann/json.hpp>

#include "PMTrack/Device/OakFrameSource.h"
#include "PMTrack/Pipeline/ReplayFrameSource.h"
#include "PMTrack/Pipeline/SyntheticFrameSource.h"

namespace pmt {

namespace {
const char* StateName(int s) {
    switch (s) {
    case PMT_STATE_APPEARING:
        return "APPEARING";
    case PMT_STATE_MOVING:
        return "MOVING";
    case PMT_STATE_SETTLING:
        return "SETTLING";
    case PMT_STATE_PLACED:
        return "PLACED";
    case PMT_STATE_OCCLUDED:
        return "OCCLUDED";
    case PMT_STATE_LIFTED:
        return "LIFTED";
    case PMT_STATE_REMOVED:
        return "REMOVED";
    default:
        return "?";
    }
}
} // namespace

Result RigContext::Load(const std::string& path, std::shared_ptr<const RigContext>* out) {
    auto ctx = std::make_shared<RigContext>();
    Result r = RigProfile::Load(path, &ctx->profile);
    if (!r)
        return r;
    const CameraRig* cam = ctx->profile.PrimaryCamera();
    if (cam == nullptr)
        return Result::Fail(path + ": cameras: no camera has a T_cam_table transform");
    ctx->cameraName = cam->name;
    r = TableFrame::Create(*cam, &ctx->frame);
    if (!r)
        return Result::Fail(path + ": " + r.message);
    r = ReadabilityMap::Build(ctx->frame, ctx->profile, &ctx->readability);
    if (!r)
        return Result::Fail(path + ": " + r.message);
    if (out != nullptr)
        *out = std::move(ctx);
    return Result::Ok();
}

TrackerCore::TrackerCore(const pmt_config_t& cfg) : cfg_(cfg) {}

TrackerCore::~TrackerCore() {
    Stop();
}

Result TrackerCore::Init(pmt_status_t* status) {
    if (cfg_.rigProfilePath[0] != '\0') {
        std::shared_ptr<const RigContext> ctx;
        Result r = RigContext::Load(cfg_.rigProfilePath, &ctx);
        if (!r) {
            *status = PMT_ERROR_CALIBRATION;
            if (log::Enabled(pmsdk::LogLevel::Error))
                log::Error("rig profile rejected: " + r.message);
            return r;
        }
        if (log::Enabled(pmsdk::LogLevel::Info)) {
            log::Info("rig profile loaded: " + ctx->profile.rigId +
                      (ctx->profile.synthetic ? " (synthetic)" : "") + ", camera " +
                      ctx->cameraName + ", readability grid " +
                      std::to_string(ctx->readability.cols()) + "x" +
                      std::to_string(ctx->readability.rows()));
        }
        std::lock_guard<std::mutex> lock(rigMutex_);
        rig_ = std::move(ctx);
    }
    if (cfg_.cataloguePath[0] != '\0') {
        auto cat = std::make_shared<Catalog>();
        Result r = Catalog::LoadDir(cfg_.cataloguePath, cat.get());
        if (!r) {
            *status = PMT_ERROR_IO;
            if (log::Enabled(pmsdk::LogLevel::Error))
                log::Error("catalogue rejected: " + r.message);
            return r;
        }
        if (log::Enabled(pmsdk::LogLevel::Info)) {
            log::Info("catalogue loaded: " + std::to_string(cat->types().size()) + " types, " +
                      std::to_string(cat->glyphCount()) + " glyph ids");
        }
        std::lock_guard<std::mutex> lock(catalogMutex_);
        catalog_ = std::move(cat);
        catalogGen_.fetch_add(1);
    }
    return Result::Ok();
}

std::shared_ptr<const Catalog> TrackerCore::catalog() const {
    std::lock_guard<std::mutex> lock(catalogMutex_);
    return catalog_;
}

Result TrackerCore::ReloadCatalog(pmt_status_t* status) {
    if (cfg_.cataloguePath[0] == '\0') {
        *status = PMT_ERROR_IO;
        return Result::Fail("no catalogue configured (cataloguePath is empty)");
    }
    auto cat = std::make_shared<Catalog>();
    Result r = Catalog::LoadDir(cfg_.cataloguePath, cat.get());
    if (!r) {
        *status = PMT_ERROR_IO;
        if (log::Enabled(pmsdk::LogLevel::Error))
            log::Error("catalogue reload failed, keeping previous catalogue: " + r.message);
        return r;
    }
    if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("catalogue reloaded: " + std::to_string(cat->types().size()) + " types, " +
                  std::to_string(cat->glyphCount()) + " glyph ids");
    std::lock_guard<std::mutex> lock(catalogMutex_);
    catalog_ = std::move(cat);
    catalogGen_.fetch_add(1);
    return Result::Ok();
}

Result TrackerCore::ReloadRig(pmt_status_t* status) {
    if (cfg_.rigProfilePath[0] == '\0') {
        *status = PMT_ERROR_CALIBRATION;
        return Result::Fail("no rig profile configured (rigProfilePath is empty)");
    }
    std::shared_ptr<const RigContext> ctx;
    Result r = RigContext::Load(cfg_.rigProfilePath, &ctx);
    if (!r) {
        *status = PMT_ERROR_CALIBRATION;
        if (log::Enabled(pmsdk::LogLevel::Error))
            log::Error("rig reload failed, keeping previous profile: " + r.message);
        return r;
    }
    if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("rig profile reloaded: " + ctx->profile.rigId);
    std::lock_guard<std::mutex> lock(rigMutex_);
    rig_ = std::move(ctx);
    return Result::Ok();
}

std::shared_ptr<const RigContext> TrackerCore::rig() const {
    std::lock_guard<std::mutex> lock(rigMutex_);
    return rig_;
}

Result TrackerCore::Start(pmt_status_t* status) {
    std::lock_guard<std::mutex> lock(lifecycleMutex_);
    if (running_.load()) {
        if (log::Enabled(pmsdk::LogLevel::Warn))
            log::Warn("start ignored: already running");
        return Result::Ok();
    }
    const std::string spec = cfg_.replayPath;
    std::unique_ptr<IFrameSource> src;
    const bool live = spec.empty() || spec == "oak" || spec.compare(0, 4, "oak:") == 0;
    if (live) {
        // Live OAK device (M2-01): "" = defaults, or "oak:fps=..,exp=.." (OakFrameSource.h).
        OakOptions opt;
        Result r = OakOptions::Parse(spec, &opt);
        if (!r) {
            *status = PMT_ERROR_INVALID_ARGUMENT;
            return r;
        }
        auto oak = std::make_unique<OakFrameSource>(std::move(opt));
        // While the link is down (watchdog, reconnect) report deviceState 3; 1 again once frames resume.
        oak->SetLinkListener([this](bool lost) { stats_.SetDeviceState(lost ? 3 : 1); });
        src = std::move(oak);
    } else if (spec.compare(0, 10, "synthetic:") == 0) {
        SyntheticOptions opt;
        Result r = SyntheticOptions::Parse(spec, &opt);
        if (!r) {
            *status = PMT_ERROR_INVALID_ARGUMENT;
            return r;
        }
        src = std::make_unique<SyntheticFrameSource>(opt);
    } else {
        ReplayOptions opt;
        Result r = ReplayOptions::Parse(spec, &opt);
        if (!r) {
            *status = PMT_ERROR_INVALID_ARGUMENT;
            return Result::Fail("replay: " + r.message);
        }
        src = std::make_unique<ReplayFrameSource>(std::move(opt));
    }
    Result r = src->Open();
    if (!r) {
        *status = live ? PMT_ERROR_DEVICE : PMT_ERROR_IO;
        return Result::Fail((live ? "live device: " : "replay: ") + r.message);
    }
    // Size every buffer now; the threads never allocate per frame.
    const int32_t w = src->Width(), h = src->Height();
    ring_ = std::make_unique<FrameRing>(w, h);
    ring_->SetLossless(src->Lossless());
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (DebugSet* d : {&debugPub_, &debugScratch_}) {
        d->depth.assign(n, 0);
        d->ir.assign(n, 0);
        d->height.assign(n, 0);
        d->w = w;
        d->h = h;
        d->hw = w;
        d->hh = h;
        d->valid = d->hasDepth = d->hasIr = false;
    }
    stats_.Reset();
    captured_.store(0);
    processed_.store(0);
    sourceEnded_.store(false);
    sourceFailed_.store(false);
    runFrames_ = 0;
    lastState_.fill(-1);
    objectCount_ = 0;
    tracker_.Reset();
    trackStates_.clear();
    if (perc_)
        perc_->Reset();
    if (cards_)
        cards_->Reset();
    {
        std::lock_guard<std::mutex> sumLock(summaryMutex_);
        summary_ = PerceptionSummary{};
        corners_ = {};
        latestCornerTsUs_ = 0;
    }
    driftEvery_ = 0;
    driftState_.store(0);
    health_.Reset();
    cardFramesSkipped_.store(0);
    driftMm_.store(-1.0f);
    source_ = std::move(src);
    health_.SetOverloadEnabled(!source_->Lossless()); // a fast replay must stay deterministic
    percFailedLogged_ = false;
    (void)EnsurePerception(w, h); // build the ray LUT now (about 0.3 s) instead of on the first frame
    stats_.SetDeviceState(1);
    running_.store(true);
    capture_ = std::thread([this] { CaptureLoop(); });
    perception_ = std::thread([this] { PerceptionLoop(); });
    if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("tracker started: " + source_->Describe());
    return Result::Ok();
}

void TrackerCore::Stop() {
    std::lock_guard<std::mutex> lock(lifecycleMutex_);
    if (!running_.load() && !capture_.joinable() && !perception_.joinable())
        return;
    if (source_)
        source_->Close();
    if (ring_)
        ring_->Shutdown();
    StopRecordingLocked();
    if (capture_.joinable())
        capture_.join();
    if (perception_.joinable())
        perception_.join();
    running_.store(false);
    stats_.SetDeviceState(0);
    // Publish an empty snapshot so consumers do not keep stale objects after stop.
    {
        std::lock_guard<std::mutex> outlineLock(outlineMutex_);
        outlines_.clear();
    }
    snapshots_.Publish(++publishSeq_, 0, nullptr, 0);
    source_.reset();
    ring_.reset();
    if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("tracker stopped");
}

void TrackerCore::CaptureLoop() {
    for (;;) {
        Frame* f = ring_->BeginWrite();
        if (f == nullptr)
            break;
        if (!source_->Read(*f)) {
            ring_->AbortWrite(f);
            break;
        }
        stats_.OnFrameArrived(f->hasDepth, f->hasIr, SteadyNowUs());
        {
            std::shared_ptr<SessionRecorder> rec;
            {
                std::lock_guard<std::mutex> lock(recMutex_);
                rec = recorder_;
            }
            if (rec)
                rec->Submit(*f);
        }
        captured_.fetch_add(1, std::memory_order_acq_rel);
        ring_->CommitWrite(f);
        stats_.SetDropped(ring_->dropped());
    }
    if (source_->Failed()) {
        // Device lost / source failure: deviceState 3 (a live source that gives up after its retry limit).
        sourceFailed_.store(true, std::memory_order_release);
        stats_.SetDeviceState(3);
        if (log::Enabled(pmsdk::LogLevel::Error))
            log::Error("frame source failed: " + source_->Describe());
    }
    sourceEnded_.store(true, std::memory_order_release);
    CheckFinished();
}

// Device state 2 = the source ended (end of a replay) and every captured frame was processed.
void TrackerCore::CheckFinished() {
    if (!sourceEnded_.load(std::memory_order_acquire) || !running_.load() ||
        sourceFailed_.load(std::memory_order_acquire))
        return;
    if (processed_.load(std::memory_order_acquire) + ring_->dropped() >=
        captured_.load(std::memory_order_acquire))
        stats_.SetDeviceState(2);
}

void TrackerCore::PerceptionLoop() {
    while (Frame* f = ring_->WaitRead()) {
        const int64_t t0 = SteadyNowUs();
        Process(*f);
        const int64_t t1 = SteadyNowUs();
        const float perceptionMs = static_cast<float>(t1 - t0) / 1000.0f;
        const float latencyMs = static_cast<float>(t1 - f->hostTimestampUs) / 1000.0f;
        stats_.OnProcessed(perceptionMs, latencyMs, publishSeq_, f->deviceTimestampUs,
                           objectCount_);
        ring_->ReleaseRead(f);
        processed_.fetch_add(1, std::memory_order_acq_rel);
        CheckFinished();
    }
}

// Builds (or rebuilds after a rig reload) the depth path for this frame's size; false if the depth
// path cannot be used (no rig, frame does not match the rig camera): placeholder perception is used.
bool TrackerCore::EnsurePerception(int32_t fw, int32_t fh) {
    std::shared_ptr<const RigContext> rig = this->rig();
    if (!rig)
        return false;
    if (fw != rig->frame.width() || fh != rig->frame.height()) {
        if (!percFailedLogged_ && log::Enabled(pmsdk::LogLevel::Warn)) {
            log::Warn("depth path disabled: frame " + std::to_string(fw) + "x" +
                      std::to_string(fh) + " does not match rig camera " + rig->cameraName + " (" +
                      std::to_string(rig->frame.width()) + "x" + std::to_string(rig->frame.height()) +
                      "), using placeholder objects");
            percFailedLogged_ = true;
        }
        return false;
    }
    if (perc_ && percRig_ == rig && percCatalogGen_ == catalogGen_.load())
        return true;
    std::unique_ptr<DepthPerception> p;
    const int gen = catalogGen_.load();
    std::shared_ptr<const Catalog> catalogue = catalog();
    const int64_t t0 = SteadyNowUs();
    DepthPerceptionConfig pc;
    pc.depth = depthCfg_;
    Result r = DepthPerception::Create(rig->frame, rig->profile.playArea, catalogue.get(), pc, &p);
    if (!r) {
        if (!percFailedLogged_ && log::Enabled(pmsdk::LogLevel::Error))
            log::Error("depth path unavailable: " + r.message);
        percFailedLogged_ = true;
        return false;
    }
    perc_ = std::move(p);
    percRig_ = rig;
    percCatalog_ = catalogue;
    percCatalogGen_ = gen;
    cards_.reset();
    if (catalogue) {
        Result cr = CardChannel::Create(rig->frame, catalogue.get(), {}, &cards_);
        if (!cr && log::Enabled(pmsdk::LogLevel::Warn))
            log::Warn("card channel unavailable: " + cr.message);
    }
    sil_.reset();
    silCands_.clear();
    silStaleFrames_ = 1000;
    if (silEnabled_) {
        if (catalogue == nullptr || catalogue->FindType(silCfg_.typeId) == nullptr) {
            if (log::Enabled(pmsdk::LogLevel::Warn))
                log::Warn("silhouette channel off: the catalogue has no '" + silCfg_.typeId + "' type");
        } else if (Result sr = SilhouetteChannel::Create(rig->frame, rig->profile.playArea, silCfg_, &sil_); !sr) {
            if (log::Enabled(pmsdk::LogLevel::Warn))
                log::Warn("silhouette channel unavailable: " + sr.message);
        } else if (log::Enabled(pmsdk::LogLevel::Info)) {
            log::Info("silhouette channel on: dark objects in the IR image become '" + silCfg_.typeId + "'");
        }
    }
    tracker_.Reset();
    trackStates_.clear();
    {
        // Size the height debug images to the table grid (done once per build).
        std::lock_guard<std::mutex> lock(debugMutex_);
        const size_t cells = static_cast<size_t>(perc_->channel().cols()) * static_cast<size_t>(perc_->channel().rows());
        for (DebugSet* d : {&debugPub_, &debugScratch_}) {
            d->height.assign(cells, 0);
            d->hw = perc_->channel().cols();
            d->hh = perc_->channel().rows();
        }
    }
    if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("depth path ready: grid " + std::to_string(perc_->channel().cols()) + "x" +
                  std::to_string(perc_->channel().rows()) + " @ " +
                  std::to_string(perc_->channel().cellMm()) + " mm, ray LUT " +
                  std::to_string((SteadyNowUs() - t0) / 1000) + " ms");
    return true;
}

void TrackerCore::Process(const Frame& f) {
    ++runFrames_;
    if ((f.hasDepth || f.hasIr) && EnsurePerception(f.width, f.height)) {
        if (f.hasDepth || cards_)
            ProcessRealPath(f);
        else
            PublishObjects(f); // IR-only frame without a card channel: keep the last objects
    } else {
        ProcessPlaceholder(f);
    }
}

// Real perception: depth channel -> arm filter -> fitters (books), card channel on the IR frame, then
// fusion and tracking (TrackManager). Either channel may be absent in a frame.
void TrackerCore::ProcessRealPath(const Frame& f) {
    DebugSet& d = debugScratch_;
    const size_t n = static_cast<size_t>(f.width) * static_cast<size_t>(f.height);
    static const std::vector<ObjectCandidate> kNoCands;
    static const std::vector<OcclusionZone> kNoZones;
    const bool depthRan = f.hasDepth;
    // Under overload (p95 over budget) glyph detection runs on every second frame; the tracker copes with a
    // channel that did not run (plan section 8).
    const bool skipCards = health_.SkipCardsThisFrame(runFrames_);
    if (skipCards && f.hasIr && cards_ != nullptr)
        cardFramesSkipped_.fetch_add(1, std::memory_order_relaxed);
    const bool cardsRan = f.hasIr && cards_ != nullptr && !skipCards;
    if (depthRan) {
        perc_->Process(f.depthMm.data(), f.width, f.height, &pframe_);
        if (health_.OnDepthRatio(perc_->channel().ValidCellRatio()) && log::Enabled(pmsdk::LogLevel::Warn)) {
            if (health_.LowDepth())
                log::Warn("depth data covers only " + std::to_string(static_cast<int>(health_.depthRatio() * 100.0)) +
                          " % of the play area (sunlight or IR flooding?)");
            else
                log::Info("depth coverage recovered");
        }
    }
    if (cardsRan) {
        if (!cards_->Process(f.ir.data(), f.width, f.height, &perc_->channel(), &cframe_))
            cframe_ = CardFrame{};
    }
    if (depthRan) {
        const int planeMm = static_cast<int>(percRig_->frame.cameraPosition().z);
        for (size_t i = 0; i < n; ++i)
            d.depth[i] = static_cast<uint8_t>(std::clamp((static_cast<int>(f.depthMm[i]) - (planeMm - 100)) * 255 / 200, 0, 255));
        const size_t cells = static_cast<size_t>(perc_->channel().cols()) * static_cast<size_t>(perc_->channel().rows());
        if (d.height.size() != cells)
            d.height.assign(cells, 0);
        perc_->channel().RenderHeightImage(d.height.data());
        d.hw = perc_->channel().cols();
        d.hh = perc_->channel().rows();
    }
    if (f.hasIr)
        std::memcpy(d.ir.data(), f.ir.data(), n);
    d.valid = true;
    {
        std::lock_guard<std::mutex> lock(debugMutex_);
        if (depthRan) {
            debugPub_.depth.swap(d.depth);
            debugPub_.height.swap(d.height);
            debugPub_.hw = d.hw;
            debugPub_.hh = d.hh;
            debugPub_.hasDepth = true;
        }
        if (f.hasIr) {
            debugPub_.ir.swap(d.ir);
            debugPub_.hasIr = true;
        }
        debugPub_.valid = true;
    }
    {
        std::lock_guard<std::mutex> lock(summaryMutex_);
        summary_.valid = true;
        summary_.deviceTimestampUs = f.deviceTimestampUs;
        if (depthRan) {
            summary_.blobCount = static_cast<int>(pframe_.depth.blobs.size());
            summary_.candidateCount = static_cast<int>(pframe_.candidates.size());
            summary_.unclassifiedCount = static_cast<int>(pframe_.unclassified.size());
            summary_.depthMs = pframe_.depth.totalMs;
            summary_.projectMs = pframe_.depth.projectMs;
            summary_.filterMs = pframe_.depth.filterMs;
            summary_.blobMs = pframe_.depth.blobMs;
            summary_.zones = pframe_.zones;
            summary_.blobs = pframe_.depth.blobs;
        }
        if (cardsRan) {
            summary_.cardsValid = true;
            summary_.cardCount = static_cast<int>(cframe_.cards.size());
            summary_.markersSeen = cframe_.markersSeen;
            summary_.rejectedSize = cframe_.rejectedSize;
            summary_.rejectedUnknown = cframe_.rejectedUnknown;
            summary_.cardMs = cframe_.ms;
            summary_.cardFullFrame = cframe_.fullFrame;
            summary_.cornerMarkers = cframe_.cornerMarkers;
            latestCornerTsUs_ = f.deviceTimestampUs;
            for (const MarkerPose& m : cframe_.cornerMarkers) {
                if (m.id < 46 || m.id > 49)
                    continue;
                CornerObs& c = corners_[static_cast<size_t>(m.id - 46)];
                c.pos[static_cast<size_t>(c.head)] = m.center;
                c.head = (c.head + 1) % kObs;
                c.n = std::min(c.n + 1, kObs);
                c.lastTsUs = f.deviceTimestampUs;
            }
        }
    }
    if (cardsRan)
        AutoCheckDrift();
    // Silhouette channel: its generic objects replace the depth ones of the same type (depth classes stay).
    const std::vector<ObjectCandidate>* depthCands = depthRan ? &pframe_.candidates : &kNoCands;
    bool silRan = false;
    if (sil_ && f.hasIr && sil_->Process(f.ir.data(), f.width, f.height, &silCands_)) {
        silRan = true;
        silStaleFrames_ = 0;
    } else if (sil_ && depthRan && ++silStaleFrames_ <= 3) {
        // The live source pairs IR with depth only when it has already arrived, so some frames carry depth only:
        // reuse the latest silhouette result for a few frames instead of reporting the objects gone.
        silRan = true;
    }
    if (silRan) {
        fusedCands_.clear();
        if (depthRan)
            for (const ObjectCandidate& c : pframe_.candidates)
                if (c.typeId != silCfg_.typeId)
                    fusedCands_.push_back(c);
        fusedCands_.insert(fusedCands_.end(), silCands_.begin(), silCands_.end());
        depthCands = &fusedCands_;
    }
    objectCount_ = tracker_.Update(*depthCands, depthRan || silRan,
                                   cardsRan ? cframe_.cards : kNoCands, cardsRan,
                                   // Silhouette mode is for surfaces where depth fails, so its arm zones are noise
                                   // (hands are dark and come out of the silhouette channel anyway).
                                   (depthRan && !silRan) ? pframe_.zones : kNoZones, f.deviceTimestampUs, objects_.data(),
                                   static_cast<int>(objects_.size()));
    if (health_.ShouldEvaluate(runFrames_)) {
        const StatsReport hr = stats_.Report(SteadyNowUs());
        if (health_.EvaluateOverload(runFrames_, static_cast<double>(hr.perceptionP95Ms)) && log::Enabled(pmsdk::LogLevel::Warn)) {
            if (health_.Overloaded())
                log::Warn("perception overloaded (p95 " + std::to_string(hr.perceptionP95Ms) +
                          " ms): glyph detection now runs on every second frame");
            else
                log::Info("perception load back within budget");
        }
    }
    // Debug log of every state transition (plan 3.9).
    if (log::Enabled(pmsdk::LogLevel::Debug)) {
        std::map<int, int> now;
        for (int i = 0; i < objectCount_; ++i) {
            const pmt_object_t& o = objects_[static_cast<size_t>(i)];
            now[o.trackId] = o.state;
            auto it = trackStates_.find(o.trackId);
            if (it == trackStates_.end() || it->second != o.state)
                log::Debug("track " + std::to_string(o.trackId) + " (" + o.typeId + "): " +
                           (it == trackStates_.end() ? "NEW" : StateName(it->second)) + " -> " + StateName(o.state));
        }
        for (const auto& kv : trackStates_)
            if (now.find(kv.first) == now.end())
                log::Debug("track " + std::to_string(kv.first) + ": " + StateName(kv.second) + " -> REMOVED");
        trackStates_ = std::move(now);
    }
    PublishObjects(f);
}

void TrackerCore::PublishOutlines() {
    std::lock_guard<std::mutex> lock(outlineMutex_);
    std::map<int, OutlineEntry> next;
    for (int i = 0; i < objectCount_; ++i) {
        const int id = objects_[static_cast<size_t>(i)].trackId;
        uint32_t ver = 0;
        const std::vector<Vec2>* pts = tracker_.Outline(id, &ver);
        if (pts == nullptr)
            continue;
        auto it = outlines_.find(id);
        if (it != outlines_.end() && it->second.version == ver)
            next.emplace(id, std::move(it->second)); // unchanged: no copy of the points
        else
            next.emplace(id, OutlineEntry{ver, *pts});
    }
    outlines_.swap(next);
}

bool TrackerCore::GetOutline(int trackId, std::vector<Vec2>* points, uint32_t* version) const {
    std::lock_guard<std::mutex> lock(outlineMutex_);
    auto it = outlines_.find(trackId);
    if (it == outlines_.end())
        return false;
    if (points != nullptr)
        *points = it->second.points;
    if (version != nullptr)
        *version = it->second.version;
    return true;
}

void TrackerCore::PublishObjects(const Frame& f) {
    PublishOutlines(); // before the snapshot, so an observer / reader of seq N finds N's outlines
    snapshots_.Publish(++publishSeq_, f.deviceTimestampUs, objects_.data(), objectCount_);
    if (observer_)
        observer_(publishSeq_, f.deviceTimestampUs, objects_.data(), objectCount_);
}

TrackerCore::PerceptionSummary TrackerCore::LastPerception() const {
    std::lock_guard<std::mutex> lock(summaryMutex_);
    return summary_;
}

// Placeholder perception (used without a rig profile or when the frame does not match the rig
// camera): renders the debug images and publishes three deterministic objects whose fields all
// derive from the frame sequence, which lets tests detect torn snapshots.
void TrackerCore::ProcessPlaceholder(const Frame& f) {
    DebugSet& d = debugScratch_;
    const size_t n = static_cast<size_t>(f.width) * static_cast<size_t>(f.height);
    d.hasDepth = f.hasDepth;
    d.hasIr = f.hasIr;
    if (d.height.size() != n)
        d.height.assign(n, 0);
    d.hw = f.width;
    d.hh = f.height;
    if (f.hasDepth) {
        const int plane = SyntheticFrameSource::kTableDepthMm;
        for (size_t i = 0; i < n; ++i) {
            const int depth = f.depthMm[i];
            d.depth[i] = static_cast<uint8_t>(std::clamp((depth - 1100) * 255 / 200, 0, 255));
            d.height[i] = static_cast<uint8_t>(std::clamp((plane - depth) * 4, 0, 252));
        }
    }
    if (f.hasIr)
        std::memcpy(d.ir.data(), f.ir.data(), n);
    d.valid = true;
    {
        std::lock_guard<std::mutex> lock(debugMutex_);
        // Swap pixel data, keep the other flags: a stream absent from this frame keeps its last
        // image.
        if (f.hasDepth) {
            debugPub_.depth.swap(d.depth);
            debugPub_.height.swap(d.height);
            debugPub_.hw = d.hw;
            debugPub_.hh = d.hh;
            debugPub_.hasDepth = true;
        }
        if (f.hasIr) {
            debugPub_.ir.swap(d.ir);
            debugPub_.hasIr = true;
        }
        debugPub_.valid = true;
    }

    const double base = static_cast<double>(f.seq);
    for (size_t i = 0; i < 3; ++i) {
        pmt_object_t& o = objects_[i];
        std::memset(&o, 0, sizeof o);
        o.trackId = static_cast<int32_t>(i) + 1;
        static_assert(sizeof o.typeId > sizeof "synthetic.box", "typeId must fit");
        std::memcpy(o.typeId, "synthetic.box",
                    sizeof "synthetic.box"); // NUL included; rest already zeroed
        o.instanceId = static_cast<int32_t>(i);
        o.team = -1;
        o.cls = PMT_CLASS_BOOK;
        const int state = runFrames_ <= 3 ? PMT_STATE_APPEARING : PMT_STATE_PLACED;
        o.state = static_cast<pmt_state_t>(state);
        if (lastState_[i] != state) {
            if (log::Enabled(pmsdk::LogLevel::Debug)) {
                log::Debug("track " + std::to_string(o.trackId) + ": " +
                           (lastState_[i] < 0 ? "NEW" : StateName(lastState_[i])) + " -> " +
                           StateName(state));
            }
            lastState_[i] = state;
        }
        o.x_mm = static_cast<float>(base + 10.0 * static_cast<double>(i));
        o.y_mm = -static_cast<float>(base);
        o.theta_deg = static_cast<float>(std::fmod(base, 360.0));
        o.vx_mm_s = 1.0f;
        o.vy_mm_s = -1.0f;
        o.confidence = 1.0f;
        o.deviceTimestampUs = f.deviceTimestampUs;
    }
    objectCount_ = 3;
    PublishObjects(f);
}

Result TrackerCore::StartRecording(const std::string& dir, pmt_status_t* status) {
    std::lock_guard<std::mutex> lock(lifecycleMutex_);
    if (!running_.load() || !source_) {
        *status = PMT_ERROR_DEVICE;
        return Result::Fail("recording needs a started tracker");
    }
    {
        std::lock_guard<std::mutex> l2(recMutex_);
        if (recorder_ && recorder_->active()) {
            *status = PMT_ERROR_INVALID_ARGUMENT;
            return Result::Fail("a recording is already active");
        }
    }
    // Factory-style calibration dump from the rig profile (replay can rebuild lenses from it).
    nlohmann::json cal = nlohmann::json::object();
    if (auto rig = this->rig()) {
        cal["image_size"] = {source_->Width(), source_->Height()};
        cal["translation_unit"] = "mm";
        nlohmann::json sockets = nlohmann::json::object();
        for (const CameraRig& c : rig->profile.cameras) {
            nlohmann::json d = nlohmann::json::array();
            for (int i = 0; i < 14; ++i)
                d.push_back(c.lens.coeff(i));
            sockets[c.name] = {{"sensor", c.sensor},
                               {"camera_matrix",
                                {{c.lens.fx(), 0.0, c.lens.cx()},
                                 {0.0, c.lens.fy(), c.lens.cy()},
                                 {0.0, 0.0, 1.0}}},
                               {"distortion_coeffs", d}};
        }
        cal["sockets"] = sockets;
        cal["note"] = "written by PMTrack from the rig profile " + rig->profile.rigId;
    }
    auto rec = std::make_shared<SessionRecorder>();
    Result r = rec->Start(dir, source_->Width(), source_->Height(), cal.dump());
    if (!r) {
        *status = PMT_ERROR_IO;
        return r;
    }
    {
        std::lock_guard<std::mutex> l2(recMutex_);
        recorder_ = std::move(rec);
    }
    if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("recording started: " + dir);
    return Result::Ok();
}

Result TrackerCore::StopRecording(pmt_status_t* status) {
    std::lock_guard<std::mutex> lock(lifecycleMutex_);
    Result r = StopRecordingLocked();
    if (!r)
        *status = PMT_ERROR_IO;
    return r;
}

Result TrackerCore::StopRecordingLocked() {
    std::shared_ptr<SessionRecorder> rec;
    {
        std::lock_guard<std::mutex> lock(recMutex_);
        rec = std::move(recorder_);
    }
    if (!rec)
        return Result::Ok();
    Result r = rec->Stop(); // drains the queue; the capture thread may still hold a shared_ptr copy
    if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("recording stopped: " + std::to_string(rec->framesWritten()) + " frames, " +
                  std::to_string(rec->queueDrops()) + " dropped");
    return r;
}

StatsReport TrackerCore::Stats() const {
    StatsReport r = stats_.Report(SteadyNowUs());
    r.calibDriftMm = driftMm_.load();
    r.calibFlags = (driftState_.load() == 2 ? PMT_STATS_FLAG_CALIB_DRIFT : 0) | health_.Flags();
    return r;
}

// C6: drift of the detected corner markers against table.cornerMarkersMm (max over the markers seen).
Result TrackerCore::EvalDrift(DriftReport* out, pmt_status_t* status) const {
    auto rig = this->rig();
    if (!rig) {
        *status = PMT_ERROR_CALIBRATION;
        return Result::Fail("health check needs a rig profile");
    }
    const std::vector<Vec2>& expected = rig->profile.cornerMarkersMm;
    if (expected.empty()) {
        *status = PMT_ERROR_CALIBRATION;
        return Result::Fail("rig profile has no table.cornerMarkersMm: health check unavailable");
    }
    constexpr int64_t kMaxAgeUs = 30LL * 1000000LL;
    DriftReport rep;
    double worst = 0.0;
    {
        std::lock_guard<std::mutex> lock(summaryMutex_);
        for (size_t i = 0; i < expected.size() && i < corners_.size(); ++i) {
            const CornerObs& c = corners_[i];
            if (c.n == 0 || latestCornerTsUs_ - c.lastTsUs > kMaxAgeUs)
                continue;
            double mx = 0.0, my = 0.0;
            for (int k = 0; k < c.n; ++k) {
                mx += c.pos[static_cast<size_t>(k)].x;
                my += c.pos[static_cast<size_t>(k)].y;
            }
            mx /= c.n;
            my /= c.n;
            worst = std::max(worst, std::hypot(mx - expected[i].x, my - expected[i].y));
            ++rep.markersUsed;
        }
    }
    if (rep.markersUsed == 0) {
        *status = PMT_ERROR_DEVICE;
        return Result::Fail("no corner marker (ids 46..49) detected yet");
    }
    rep.driftMm = static_cast<float>(worst);
    rep.flagged = rep.driftMm > PMT_CALIB_DRIFT_THRESHOLD_MM;
    *out = rep;
    return Result::Ok();
}

void TrackerCore::AutoCheckDrift() {
    // First evaluation as soon as a marker is known, then about once a second at 30 fps.
    if (driftState_.load() != 0 && ++driftEvery_ < 30)
        return;
    driftEvery_ = 0;
    DriftReport rep;
    pmt_status_t st = PMT_OK;
    if (!EvalDrift(&rep, &st))
        return;
    const int prev = driftState_.exchange(rep.flagged ? 2 : 1);
    driftMm_.store(rep.driftMm);
    if (prev != (rep.flagged ? 2 : 1) && log::Enabled(pmsdk::LogLevel::Info)) {
        const std::string msg = "corner-marker drift " + std::to_string(rep.driftMm) + " mm over " +
                                std::to_string(rep.markersUsed) + " marker(s)";
        if (rep.flagged)
            log::Warn(msg + ": above " + std::to_string(PMT_CALIB_DRIFT_THRESHOLD_MM) + " mm, recalibration advised");
        else
            log::Info(msg + ": ok");
    }
}

Result TrackerCore::HealthCheck(DriftReport* out, pmt_status_t* status) {
    DriftReport rep;
    Result r = EvalDrift(&rep, status);
    if (!r)
        return r;
    driftState_.store(rep.flagged ? 2 : 1);
    driftMm_.store(rep.driftMm);
    if (rep.flagged && log::Enabled(pmsdk::LogLevel::Warn))
        log::Warn("health check: corner-marker drift " + std::to_string(rep.driftMm) + " mm exceeds " +
                  std::to_string(PMT_CALIB_DRIFT_THRESHOLD_MM) + " mm, recalibration advised");
    else if (log::Enabled(pmsdk::LogLevel::Info))
        log::Info("health check: corner-marker drift " + std::to_string(rep.driftMm) + " mm (ok)");
    if (out != nullptr)
        *out = rep;
    return Result::Ok();
}

pmt_status_t TrackerCore::CopyDebugImage(int32_t which, uint8_t* buf, size_t cap, int32_t* w,
                                         int32_t* h, std::string* msg) const {
    if (which < PMT_IMAGE_DEPTH || which > PMT_IMAGE_HEIGHT) {
        *msg = "unknown image selector";
        return PMT_ERROR_INVALID_ARGUMENT;
    }
    if (which == PMT_IMAGE_COLOUR) {
        *msg = "colour image is not available from the synthetic source";
        return PMT_ERROR_DEVICE;
    }
    std::lock_guard<std::mutex> lock(debugMutex_);
    if (!debugPub_.valid) {
        *w = *h = 0;
        return PMT_OK;
    }
    const std::vector<uint8_t>& src = which == PMT_IMAGE_DEPTH ? debugPub_.depth
                                      : which == PMT_IMAGE_IR  ? debugPub_.ir
                                                               : debugPub_.height;
    const bool have = which == PMT_IMAGE_IR ? debugPub_.hasIr : debugPub_.hasDepth;
    if (!have) {
        *w = *h = 0;
        return PMT_OK;
    }
    *w = which == PMT_IMAGE_HEIGHT ? debugPub_.hw : debugPub_.w;
    *h = which == PMT_IMAGE_HEIGHT ? debugPub_.hh : debugPub_.h;
    if (buf == nullptr && cap == 0)
        return PMT_OK; // size query
    if (buf == nullptr || cap < src.size()) {
        *msg = "buffer too small: need " + std::to_string(src.size()) + " bytes";
        return PMT_ERROR_INVALID_ARGUMENT;
    }
    std::memcpy(buf, src.data(), src.size());
    return PMT_OK;
}

} // namespace pmt
