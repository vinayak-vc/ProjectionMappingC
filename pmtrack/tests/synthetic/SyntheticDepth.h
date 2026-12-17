// Test helper: renders depth frames of the synthetic rig (table plane + oriented boxes) the way the
// OAK would see them: optical-axis depth in mm, 0 = invalid, Gaussian noise, random dropouts.
// Independent of DepthChannel: it casts the rays with TableFrame::PixelToRay and intersects them with
// exact box geometry (side walls included), so projection bugs in the channel show up as errors.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <thread>
#include <vector>

#include "PMTrack/Calib/TableFrame.h"

namespace pmt_test {

/** @brief A rotated box standing on the table plane (footprint centred at cx, cy). */
struct SceneBox {
    double cx = 0, cy = 0;     ///< Footprint centre (table mm).
    double thetaDeg = 0;       ///< Rotation of the local x axis, CCW from table +X.
    double lenX = 100, lenY = 100; ///< Footprint size along the local axes (mm).
    double height = 30;        ///< Top face height above the table (mm).
};

class DepthRenderer {
public:
    explicit DepthRenderer(const pmt::TableFrame& f) : f_(f) {
        w_ = f.width();
        h_ = f.height();
        o_ = f.cameraPosition();
        const pmt::Vec3 a = f.CameraDirToTable({0, 0, 1});
        dirs_.resize(static_cast<size_t>(w_) * static_cast<size_t>(h_) * 4);
        const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < hw; ++t) {
            pool.emplace_back([&, t] {
                for (int y = static_cast<int>(h_ * t / hw); y < static_cast<int>(h_ * (t + 1) / hw); ++y)
                    for (int x = 0; x < w_; ++x) {
                        pmt::Vec3 org, d;
                        float* p = &dirs_[(static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)) * 4];
                        if (f.PixelToRay({double(x), double(y)}, &org, &d)) {
                            p[0] = float(d.x);
                            p[1] = float(d.y);
                            p[2] = float(d.z);
                            p[3] = float(d.x * a.x + d.y * a.y + d.z * a.z); // cos to the optical axis
                        } else {
                            p[0] = p[1] = p[2] = p[3] = 0.0f;
                        }
                    }
            });
        }
        for (auto& t : pool)
            t.join();
    }

    int width() const { return w_; }
    int height() const { return h_; }

    /** @brief Render one frame. @param sigmaMm per-pixel noise, @param dropout invalid fraction. */
    void Render(const std::vector<SceneBox>& boxes, double sigmaMm, double dropout, uint32_t seed,
                std::vector<uint16_t>* out) const {
        out->assign(static_cast<size_t>(w_) * static_cast<size_t>(h_), 0);
        struct B {
            double c, s, cx, cy, hx, hy, h;
        };
        std::vector<B> bs;
        for (const SceneBox& b : boxes) {
            const double th = b.thetaDeg * 3.14159265358979323846 / 180.0;
            bs.push_back({std::cos(th), std::sin(th), b.cx, b.cy, b.lenX / 2, b.lenY / 2, b.height});
        }
        const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < hw; ++t) {
            pool.emplace_back([&, t] {
                std::mt19937 rng(seed * 7919u + t);
                std::normal_distribution<double> nd(0.0, std::max(1e-9, sigmaMm));
                std::uniform_real_distribution<double> ud(0.0, 1.0);
                for (int y = static_cast<int>(h_ * t / hw); y < static_cast<int>(h_ * (t + 1) / hw); ++y)
                    for (int x = 0; x < w_; ++x) {
                        const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x);
                        const float* d = &dirs_[i * 4];
                        if (d[3] <= 0.0f)
                            continue;
                        double best = 1e30;
                        if (d[2] < -1e-9)
                            best = -o_.z / d[2]; // table plane z = 0
                        for (const B& b : bs) {
                            // Ray in the box frame, slab test.
                            const double ox = o_.x - b.cx, oy = o_.y - b.cy;
                            const double lox = b.c * ox + b.s * oy, loy = -b.s * ox + b.c * oy;
                            const double ldx = b.c * d[0] + b.s * d[1], ldy = -b.s * d[0] + b.c * d[1];
                            double t0 = 0.0, t1 = 1e30;
                            auto slab = [&](double o, double dd, double lo, double hi) {
                                if (std::fabs(dd) < 1e-12)
                                    return o >= lo && o <= hi;
                                double a = (lo - o) / dd, c = (hi - o) / dd;
                                if (a > c)
                                    std::swap(a, c);
                                t0 = std::max(t0, a);
                                t1 = std::min(t1, c);
                                return t0 <= t1;
                            };
                            if (slab(lox, ldx, -b.hx, b.hx) && slab(loy, ldy, -b.hy, b.hy) &&
                                slab(o_.z, d[2], 0.0, b.h))
                                best = std::min(best, t0);
                        }
                        if (best > 1e29)
                            continue;
                        if (dropout > 0.0 && ud(rng) < dropout)
                            continue;
                        const double z = best * d[3] + (sigmaMm > 0 ? nd(rng) : 0.0);
                        out->at(i) = static_cast<uint16_t>(std::clamp(std::lround(z), 0L, 65535L));
                    }
            });
        }
        for (auto& th : pool)
            th.join();
    }

private:
    const pmt::TableFrame& f_;
    int w_ = 0, h_ = 0;
    pmt::Vec3 o_;
    std::vector<float> dirs_; ///< Per pixel: table-frame unit dir (3) + cos to the optical axis.
};

} // namespace pmt_test
