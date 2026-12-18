/**
 * @file FrameRing.cpp
 * @brief 3-slot drop-oldest frame ring.
 */
#include "PMTrack/Pipeline/FrameRing.h"

namespace pmt {

FrameRing::FrameRing(int32_t w, int32_t h) {
    for (auto& f : frames_)
        f.Allocate(w, h);
    state_.fill(State::Free);
}

int FrameRing::IndexOf(const Frame* f) const {
    for (int i = 0; i < kSlots; ++i) {
        if (&frames_[static_cast<size_t>(i)] == f)
            return i;
    }
    return -1;
}

Frame* FrameRing::BeginWrite() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        if (shutdown_)
            return nullptr;
        for (int i = 0; i < kSlots; ++i) {
            if (state_[static_cast<size_t>(i)] == State::Free) {
                state_[static_cast<size_t>(i)] = State::Writing;
                return &frames_[static_cast<size_t>(i)];
            }
        }
        if (!lossless_)
            break;
        slotCv_.wait(lock);
    }
    // All slots busy: the writer holds none, the reader holds at most one, so a Ready slot exists.
    if (readyCount_ > 0) {
        const int victim = order_[0];
        for (int i = 1; i < readyCount_; ++i)
            order_[static_cast<size_t>(i - 1)] = order_[static_cast<size_t>(i)];
        --readyCount_;
        dropped_.fetch_add(1, std::memory_order_relaxed);
        state_[static_cast<size_t>(victim)] = State::Writing;
        return &frames_[static_cast<size_t>(victim)];
    }
    return nullptr; // cannot happen with a single producer/consumer
}

void FrameRing::CommitWrite(Frame* f) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const int i = IndexOf(f);
        if (i < 0)
            return;
        state_[static_cast<size_t>(i)] = State::Ready;
        order_[static_cast<size_t>(readyCount_++)] = i;
    }
    cv_.notify_one();
}

void FrameRing::AbortWrite(Frame* f) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const int i = IndexOf(f);
        if (i >= 0)
            state_[static_cast<size_t>(i)] = State::Free;
    }
    slotCv_.notify_one();
}

Frame* FrameRing::TryRead() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (readyCount_ == 0)
        return nullptr;
    const int i = order_[0];
    for (int k = 1; k < readyCount_; ++k)
        order_[static_cast<size_t>(k - 1)] = order_[static_cast<size_t>(k)];
    --readyCount_;
    state_[static_cast<size_t>(i)] = State::Reading;
    return &frames_[static_cast<size_t>(i)];
}

Frame* FrameRing::WaitRead() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] { return readyCount_ > 0 || shutdown_; });
    if (readyCount_ == 0)
        return nullptr;
    const int i = order_[0];
    for (int k = 1; k < readyCount_; ++k)
        order_[static_cast<size_t>(k - 1)] = order_[static_cast<size_t>(k)];
    --readyCount_;
    state_[static_cast<size_t>(i)] = State::Reading;
    return &frames_[static_cast<size_t>(i)];
}

void FrameRing::ReleaseRead(Frame* f) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const int i = IndexOf(f);
        if (i >= 0)
            state_[static_cast<size_t>(i)] = State::Free;
    }
    slotCv_.notify_one();
}

void FrameRing::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = true;
    }
    cv_.notify_all();
    slotCv_.notify_all();
}

int FrameRing::queued() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return readyCount_;
}

} // namespace pmt
