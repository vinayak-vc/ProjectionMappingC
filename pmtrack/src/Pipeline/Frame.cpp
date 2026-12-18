/**
 * @file Frame.cpp
 * @brief Steady clock helper and the SyntheticFrameSource.
 */
#include "PMTrack/Pipeline/Frame.h"

#include <chrono>

namespace pmt {

int64_t SteadyNowUs() noexcept {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace pmt
