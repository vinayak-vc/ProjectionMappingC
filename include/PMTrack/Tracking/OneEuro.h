/**
 * @file OneEuro.h
 * @brief One-Euro filter (Casiez, Roussel, Vogel 2012): low-pass with a speed-dependent cutoff, heavy
 *        smoothing when the signal is still (jitter), little lag when it moves.
 *
 *   dx_hat = lowpass(dCutoff)((x - x_prev_raw) / dt)
 *   cutoff = minCutoff + beta * max(0, |dx_hat| - deadband)
 *   x_hat  = lowpass(cutoff)(x)
 *
 * The derivative is taken against the previous RAW sample (not the previous output, as in the original
 * pseudo code) so that dx_hat is an unbiased velocity usable as the object velocity.
 * Header-only, no allocation. Thread-safety: none (one filter per signal, one thread).
 */
#pragma once

#include <algorithm>
#include <cmath>

namespace pmt {

struct OneEuroParams {
    double minCutoffHz = 1.0; ///< Cutoff when the signal does not move (jitter smoothing).
    double beta = 0.1;        ///< Cutoff increase per unit of speed (Hz per signal-unit/s).
    double dCutoffHz = 3.0;   ///< Cutoff of the derivative low-pass.
    double deadband = 0.0;    ///< Speeds below this (signal-units/s) do not raise the cutoff: the derivative of a noisy
                              ///< signal is never exactly 0, and without a deadband that noise opens the filter.
};

class OneEuro {
public:
    explicit OneEuro(OneEuroParams p = {}) : p_(p) {}
    void SetParams(const OneEuroParams& p) noexcept { p_ = p; }
    const OneEuroParams& params() const noexcept { return p_; }

    /** @brief Forget the history; the next sample initialises the output. */
    void Reset() noexcept { init_ = false; }
    /** @brief Restart at @p x (output = x, derivative 0). */
    void Reset(double x) noexcept {
        init_ = true;
        xHat_ = xRaw_ = x;
        dxHat_ = 0.0;
    }
    /** @brief Move the output state to @p x without touching the derivative history. */
    void Rebase(double x) noexcept { xHat_ = x; dxHat_ = 0.0; }
    bool initialised() const noexcept { return init_; }

    /** @brief Filter one sample taken @p dt seconds after the previous one (dt > 0). */
    double Filter(double x, double dt) noexcept {
        if (!init_) {
            Reset(x);
            return x;
        }
        if (!(dt > 0.0))
            return xHat_;
        const double dx = (x - xRaw_) / dt;
        dxHat_ += Alpha(p_.dCutoffHz, dt) * (dx - dxHat_);
        const double cutoff = p_.minCutoffHz + p_.beta * std::max(0.0, std::fabs(dxHat_) - p_.deadband);
        xHat_ += Alpha(cutoff, dt) * (x - xHat_);
        xRaw_ = x;
        return xHat_;
    }

    double value() const noexcept { return xHat_; }
    /** @brief Filtered derivative (signal units per second). */
    double derivative() const noexcept { return dxHat_; }
    /** @brief Add @p d to the stored state (keeps the filter continuous when the angle unwrap shifts). */
    void Shift(double d) noexcept {
        xHat_ += d;
        xRaw_ += d;
    }

private:
    static double Alpha(double cutoffHz, double dt) noexcept {
        const double tau = 1.0 / (2.0 * 3.14159265358979323846 * cutoffHz);
        return 1.0 / (1.0 + tau / dt);
    }
    OneEuroParams p_;
    bool init_ = false;
    double xHat_ = 0.0, xRaw_ = 0.0, dxHat_ = 0.0;
};

} // namespace pmt
