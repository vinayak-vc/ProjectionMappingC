// Counting replacement of the global allocation functions for the whole test executable.
// Tests enable counting around a window (pmt_test::g_countAllocs) and read pmt_test::g_allocCount.
#include <atomic>
#include <cstdlib>
#include <new>

#include "AllocCounter.h"

namespace pmt_test {
std::atomic<bool> g_countAllocs{false};
std::atomic<long long> g_allocCount{0};
} // namespace pmt_test

namespace {
void* Alloc(std::size_t n) {
    if (pmt_test::g_countAllocs.load(std::memory_order_relaxed))
        pmt_test::g_allocCount.fetch_add(1, std::memory_order_relaxed);
    if (n == 0)
        n = 1;
    if (void* p = std::malloc(n))
        return p;
    throw std::bad_alloc();
}
} // namespace

void* operator new(std::size_t n) {
    return Alloc(n);
}
void* operator new[](std::size_t n) {
    return Alloc(n);
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return Alloc(n);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return Alloc(n);
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}
