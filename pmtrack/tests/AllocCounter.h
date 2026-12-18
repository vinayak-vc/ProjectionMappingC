#pragma once
#include <atomic>

namespace pmt_test {
extern std::atomic<bool> g_countAllocs;
extern std::atomic<long long> g_allocCount;
} // namespace pmt_test
