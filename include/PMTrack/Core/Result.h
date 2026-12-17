/**
 * @file Result.h
 * @brief Lightweight status + message value used by the C++ layer of PMTrack (no exceptions
 *        cross the C API; D-006).
 */
#pragma once

#include <string>
#include <utility>

namespace pmt {

/** @brief Outcome of an operation: success flag plus a human-readable message on failure. */
struct Result {
    bool ok = true;
    std::string message;

    /** @brief Success. */
    static Result Ok() { return Result{true, {}}; }
    /** @brief Failure with @p msg. */
    static Result Fail(std::string msg) { return Result{false, std::move(msg)}; }
    explicit operator bool() const noexcept { return ok; }
};

} // namespace pmt
