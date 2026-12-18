/**
 * @file Lens.h
 * @brief Header-only camera lens model (D-061): pinhole, OpenCV 5-coefficient and OpenCV
 *        14-coefficient rational distortion, with a Newton undistortion. No OpenCV dependency.
 *
 * Coefficient order follows OpenCV: k1 k2 p1 p2 k3 k4 k5 k6 s1 s2 s3 s4 tauX tauY. The
 * tilted-sensor terms (tauX, tauY) are not supported and must be zero.
 *
 * Distortion model (x, y normalised camera coordinates, r2 = x^2 + y^2):
 *   radial = (1 + k1 r2 + k2 r4 + k3 r6) / (1 + k4 r2 + k5 r4 + k6 r6)
 *   xd = x radial + 2 p1 x y + p2 (r2 + 2 x^2) + s1 r2 + s2 r4
 *   yd = y radial + p1 (r2 + 2 y^2) + 2 p2 x y + s3 r2 + s4 r4
 *   pixel = (fx xd + cx, fy yd + cy)
 *
 * Thread-safety: immutable after construction; all methods are const and reentrant.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace pmt {

/** @brief 2D point/vector (double precision). */
struct Vec2 {
    double x = 0.0, y = 0.0;
};

/** @brief Distortion model selector (matches the rig schema "model" enum). */
enum class LensModel { Pinhole, Opencv5, Rational14 };

/** @brief Camera intrinsics plus distortion. */
class Lens {
public:
    Lens() = default;

    /**
     * @param model Distortion model; coefficients beyond the model's terms are ignored
     *              (pinhole: all; opencv-5: first 5).
     * @param dist Up to 14 coefficients in OpenCV order (missing entries are zero).
     */
    Lens(double fx, double fy, double cx, double cy, LensModel model, const double* dist = nullptr,
         int distCount = 0)
        : fx_(fx), fy_(fy), cx_(cx), cy_(cy), model_(model) {
        int usable = distCount;
        if (model == LensModel::Pinhole)
            usable = 0;
        if (model == LensModel::Opencv5)
            usable = std::min(usable, 5);
        usable = std::min(usable, 14);
        for (int i = 0; i < usable; ++i)
            d_[static_cast<size_t>(i)] = dist[i];
    }

    double fx() const noexcept { return fx_; }
    double fy() const noexcept { return fy_; }
    double cx() const noexcept { return cx_; }
    double cy() const noexcept { return cy_; }
    LensModel model() const noexcept { return model_; }
    /** @brief Coefficient @p i (OpenCV order), 0 when unused. */
    double coeff(int i) const noexcept { return d_[static_cast<size_t>(i)]; }

    /** @brief Applies distortion to normalised undistorted coordinates. */
    Vec2 Distort(Vec2 n) const noexcept {
        if (model_ == LensModel::Pinhole)
            return n;
        const double x = n.x, y = n.y;
        const double r2 = x * x + y * y, r4 = r2 * r2, r6 = r4 * r2;
        const double num = 1.0 + d_[0] * r2 + d_[1] * r4 + d_[4] * r6;
        const double den = 1.0 + d_[5] * r2 + d_[6] * r4 + d_[7] * r6;
        const double radial = num / den;
        const double p1 = d_[2], p2 = d_[3];
        Vec2 o;
        o.x = x * radial + 2.0 * p1 * x * y + p2 * (r2 + 2.0 * x * x) + d_[8] * r2 + d_[9] * r4;
        o.y = y * radial + p1 * (r2 + 2.0 * y * y) + 2.0 * p2 * x * y + d_[10] * r2 + d_[11] * r4;
        return o;
    }

    /** @brief Normalised undistorted coordinates to pixels. */
    Vec2 Project(Vec2 n) const noexcept {
        const Vec2 d = Distort(n);
        return {fx_ * d.x + cx_, fy_ * d.y + cy_};
    }

    /**
     * @brief Pixel to normalised undistorted coordinates (Newton iteration with backtracking and
     *        several starting guesses).
     * @return false if the iteration did not converge (point outside the invertible region).
     */
    bool Undistort(Vec2 px, Vec2* out) const noexcept {
        const Vec2 target{(px.x - cx_) / fx_, (px.y - cy_) / fy_};
        if (model_ == LensModel::Pinhole) {
            *out = target;
            return true;
        }
        static constexpr double kStarts[] = {1.0, 0.8, 0.6, 0.4, 1.2};
        for (double s : kStarts) {
            Vec2 u{target.x * s, target.y * s};
            if (Newton(target, &u)) {
                *out = u;
                return true;
            }
        }
        return false;
    }

private:
    bool Newton(Vec2 target, Vec2* u) const noexcept {
        auto resid = [&](Vec2 p) {
            const Vec2 d = Distort(p);
            return Vec2{d.x - target.x, d.y - target.y};
        };
        Vec2 f = resid(*u);
        double err = std::hypot(f.x, f.y);
        for (int it = 0; it < 60; ++it) {
            if (err < 1e-13)
                return true;
            // Central-difference Jacobian of Distort.
            const double h = 1e-6;
            const Vec2 xp = Distort({u->x + h, u->y}), xm = Distort({u->x - h, u->y});
            const Vec2 yp = Distort({u->x, u->y + h}), ym = Distort({u->x, u->y - h});
            const double a = (xp.x - xm.x) / (2 * h), b = (yp.x - ym.x) / (2 * h);
            const double c = (xp.y - xm.y) / (2 * h), d = (yp.y - ym.y) / (2 * h);
            const double det = a * d - b * c;
            if (!std::isfinite(det) || std::fabs(det) < 1e-14)
                return false;
            const double dx = (d * f.x - b * f.y) / det;
            const double dy = (-c * f.x + a * f.y) / det;
            double step = 1.0;
            bool improved = false;
            for (int bt = 0; bt < 12; ++bt) {
                const Vec2 cand{u->x - step * dx, u->y - step * dy};
                const Vec2 fc = resid(cand);
                const double e = std::hypot(fc.x, fc.y);
                if (std::isfinite(e) && e < err) {
                    *u = cand;
                    f = fc;
                    err = e;
                    improved = true;
                    break;
                }
                step *= 0.5;
            }
            if (!improved)
                return err < 1e-10;
        }
        return err < 1e-10;
    }

    double fx_ = 1.0, fy_ = 1.0, cx_ = 0.0, cy_ = 0.0;
    LensModel model_ = LensModel::Pinhole;
    std::array<double, 14> d_{};
};

} // namespace pmt
