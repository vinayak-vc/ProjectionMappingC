// Synthetic IR renderer (M2-14), see IrRenderer.h.
#include "IrRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <thread>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>

namespace pmt_test {

namespace {
constexpr double kPi = 3.14159265358979323846;

struct CardGeom {
    double c, s, cx, cy, u; ///< cos, sin, centre, depth below the camera of the top face.
    double halfTile, halfGlyph;
    int cells;
    std::vector<uint8_t> bits; ///< cells x cells, 255 = white, 0 = black (row 0 = glyph top).
};
struct BoxGeom {
    double c, s, cx, cy, hx, hy, h;
    int top, side;
};
} // namespace

IrRenderer::IrRenderer(const pmt::TableFrame& f) : f_(f) {
    w_ = f.width();
    h_ = f.height();
    o_ = f.cameraPosition();
    ab_.assign(static_cast<size_t>(w_) * static_cast<size_t>(h_) * 2, 0.0f);
    valid_.assign(static_cast<size_t>(w_) * static_cast<size_t>(h_), 0);
    const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < hw; ++t) {
        pool.emplace_back([&, t] {
            for (int y = static_cast<int>(h_ * t / hw); y < static_cast<int>(h_ * (t + 1) / hw); ++y)
                for (int x = 0; x < w_; ++x) {
                    pmt::Vec3 org, d;
                    const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x);
                    if (f.PixelToRay({double(x), double(y)}, &org, &d) && d.z < -1e-6) {
                        ab_[i * 2] = float(d.x / d.z);
                        ab_[i * 2 + 1] = float(d.y / d.z);
                        valid_[i] = 1;
                    }
                }
        });
    }
    for (auto& th : pool)
        th.join();
}

void IrRenderer::Render(const std::vector<IrCard>& cards, const std::vector<IrBox>& boxes, const IrOptions& opt,
                        std::vector<uint8_t>* out) const {
    const size_t W = static_cast<size_t>(w_), H = static_cast<size_t>(h_);
    std::vector<float> img(W * H, static_cast<float>(opt.tableLevel));

    std::vector<CardGeom> cg;
    std::vector<BoxGeom> bg;
    std::vector<std::array<int, 4>> boxesPx; // bounding boxes (x0, y0, x1, y1)
    auto addBounds = [&](const std::vector<std::array<double, 3>>& pts) {
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        bool any = false;
        for (const auto& p : pts) {
            pmt::Vec2 px;
            if (!f_.TableToPixel(p[0], p[1], p[2], &px))
                continue;
            any = true;
            x0 = std::min(x0, px.x);
            y0 = std::min(y0, px.y);
            x1 = std::max(x1, px.x);
            y1 = std::max(y1, px.y);
        }
        if (!any)
            boxesPx.push_back({0, 0, -1, -1});
        else
            boxesPx.push_back({std::max(0, int(std::floor(x0)) - 3), std::max(0, int(std::floor(y0)) - 3),
                               std::min(w_ - 1, int(std::ceil(x1)) + 3), std::min(h_ - 1, int(std::ceil(y1)) + 3)});
    };
    for (const IrCard& c : cards) {
        CardGeom g;
        const double th = c.thetaDeg * kPi / 180.0;
        g.c = std::cos(th);
        g.s = std::sin(th);
        g.cx = c.cx;
        g.cy = c.cy;
        const double zTop = c.baseZ + c.thicknessMm;
        g.u = o_.z - zTop;
        g.halfTile = c.tileMm / 2;
        g.halfGlyph = c.glyphMm / 2;
        cv::aruco::Dictionary dict = cv::aruco::getPredefinedDictionary(c.dictionary);
        const int bitsPerSide = dict.markerSize;
        g.cells = bitsPerSide + 2;
        cv::Mat m;
        cv::aruco::generateImageMarker(dict, c.glyphId, g.cells, m, 1);
        g.bits.assign(m.data, m.data + static_cast<size_t>(g.cells) * static_cast<size_t>(g.cells));
        std::vector<std::array<double, 3>> pts;
        for (int k = 0; k < 4; ++k) {
            const double lx = (k & 1 ? 1 : -1) * g.halfTile, ly = (k & 2 ? 1 : -1) * g.halfTile;
            pts.push_back({c.cx + g.c * lx - g.s * ly, c.cy + g.s * lx + g.c * ly, zTop});
        }
        cg.push_back(std::move(g));
        addBounds(pts);
    }
    const size_t nCards = cg.size();
    for (const IrBox& b : boxes) {
        BoxGeom g;
        const double th = b.thetaDeg * kPi / 180.0;
        g.c = std::cos(th);
        g.s = std::sin(th);
        g.cx = b.cx;
        g.cy = b.cy;
        g.hx = b.lenX / 2;
        g.hy = b.lenY / 2;
        g.h = b.height;
        g.top = b.topLevel;
        g.side = b.sideLevel;
        bg.push_back(g);
        std::vector<std::array<double, 3>> pts;
        for (int k = 0; k < 8; ++k) {
            const double lx = (k & 1 ? 1 : -1) * g.hx, ly = (k & 2 ? 1 : -1) * g.hy;
            pts.push_back({b.cx + g.c * lx - g.s * ly, b.cy + g.s * lx + g.c * ly, (k & 4) ? b.height : 0.0});
        }
        addBounds(pts);
    }
    // Union of the bounds is rendered pixel by pixel (cards first in the bounds list, then boxes).
    std::vector<uint8_t> todo(W * H, 0);
    for (const auto& bb : boxesPx)
        for (int y = bb[1]; y <= bb[3]; ++y)
            for (int x = bb[0]; x <= bb[2]; ++x)
                todo[static_cast<size_t>(y) * W + static_cast<size_t>(x)] = 1;

    const int n = std::max(1, opt.subSamples);
    auto abAt = [&](int x, int y, double* a, double* b, double* jxa, double* jxb, double* jya, double* jyb) {
        const size_t i = static_cast<size_t>(y) * W + static_cast<size_t>(x);
        *a = ab_[i * 2];
        *b = ab_[i * 2 + 1];
        const int xm = std::max(0, x - 1), xp = std::min(w_ - 1, x + 1);
        const int ym = std::max(0, y - 1), yp = std::min(h_ - 1, y + 1);
        const size_t ixm = static_cast<size_t>(y) * W + static_cast<size_t>(xm), ixp = static_cast<size_t>(y) * W + static_cast<size_t>(xp);
        const size_t iym = static_cast<size_t>(ym) * W + static_cast<size_t>(x), iyp = static_cast<size_t>(yp) * W + static_cast<size_t>(x);
        const double dx = std::max(1, xp - xm), dy = std::max(1, yp - ym);
        *jxa = (ab_[ixp * 2] - ab_[ixm * 2]) / dx;
        *jxb = (ab_[ixp * 2 + 1] - ab_[ixm * 2 + 1]) / dx;
        *jya = (ab_[iyp * 2] - ab_[iym * 2]) / dy;
        *jyb = (ab_[iyp * 2 + 1] - ab_[iym * 2 + 1]) / dy;
    };

    for (int y = 0; y < h_; ++y) {
        for (int x = 0; x < w_; ++x) {
            const size_t i = static_cast<size_t>(y) * W + static_cast<size_t>(x);
            if (!todo[i] || !valid_[i])
                continue;
            double a0, b0, jxa, jxb, jya, jyb;
            abAt(x, y, &a0, &b0, &jxa, &jxb, &jya, &jyb);
            double acc = 0.0;
            for (int sy = 0; sy < n; ++sy)
                for (int sx = 0; sx < n; ++sx) {
                    const double ox = (sx + 0.5) / n - 0.5, oy = (sy + 0.5) / n - 0.5;
                    const double a = a0 + ox * jxa + oy * jya, b = b0 + ox * jxb + oy * jyb;
                    double best = o_.z; // table plane
                    double level = opt.tableLevel;
                    // Cards: top face planes.
                    for (size_t k = 0; k < nCards; ++k) {
                        const CardGeom& g = cg[k];
                        if (g.u >= best)
                            continue;
                        const double px = o_.x - g.u * a - g.cx, py = o_.y - g.u * b - g.cy;
                        const double lu = g.c * px + g.s * py, lv = -g.s * px + g.c * py;
                        if (std::fabs(lu) > g.halfTile || std::fabs(lv) > g.halfTile)
                            continue;
                        best = g.u;
                        level = opt.paperLevel;
                        if (std::fabs(lu) < g.halfGlyph && std::fabs(lv) < g.halfGlyph) {
                            const int col = std::min(g.cells - 1, int((lu + g.halfGlyph) / (2 * g.halfGlyph) * g.cells));
                            const int row = std::min(g.cells - 1, int((g.halfGlyph - lv) / (2 * g.halfGlyph) * g.cells));
                            level = g.bits[static_cast<size_t>(row * g.cells + col)] ? opt.paperLevel : opt.inkLevel;
                        }
                    }
                    // Boxes: slab test in the box frame; the ray point at depth p below the camera is
                    // (o.x - p a, o.y - p b, o.z - p).
                    for (const BoxGeom& g : bg) {
                        const double ox0 = o_.x - g.cx, oy0 = o_.y - g.cy;
                        const double lx0 = g.c * ox0 + g.s * oy0, ly0 = -g.s * ox0 + g.c * oy0;
                        const double lxa = g.c * a + g.s * b, lya = -g.s * a + g.c * b;
                        double p0 = o_.z - g.h, p1 = o_.z; // z slab: [0, h] below the camera
                        bool zEntry = true;
                        auto slab = [&](double o, double d, double half) {
                            // o - p d in [-half, half]
                            if (std::fabs(d) < 1e-12)
                                return std::fabs(o) <= half;
                            double lo = (o - half) / d, hi = (o + half) / d;
                            if (lo > hi)
                                std::swap(lo, hi);
                            if (lo > p0) {
                                p0 = lo;
                                zEntry = false;
                            }
                            p1 = std::min(p1, hi);
                            return p0 <= p1;
                        };
                        if (slab(lx0, lxa, g.hx) && slab(ly0, lya, g.hy) && p0 < best) {
                            best = p0;
                            level = zEntry ? g.top : g.side;
                        }
                    }
                    acc += level;
                }
            img[i] = static_cast<float>(acc / (n * n));
        }
    }

    // Flood-light falloff and projected content.
    double abMax2 = 1e-9;
    for (size_t i = 0; i < W * H; ++i)
        if (valid_[i])
            abMax2 = std::max(abMax2, double(ab_[i * 2]) * ab_[i * 2] + double(ab_[i * 2 + 1]) * ab_[i * 2 + 1]);
    for (size_t i = 0; i < W * H; ++i) {
        float v = img[i];
        if (valid_[i]) {
            const double a = ab_[i * 2], b = ab_[i * 2 + 1];
            v = static_cast<float>(v * (1.0 - opt.vignette * (a * a + b * b) / abMax2));
            if (opt.content) {
                const double tx = o_.x - o_.z * a, ty = o_.y - o_.z * b, t = opt.contentTimeS;
                const double pat = 0.5 + 0.5 * std::sin(tx / 41.0 + 0.9 * t) * std::sin(ty / 29.0 - 0.6 * t) +
                                   0.35 * std::sin((tx + ty) / 13.0 + 1.7 * t);
                v += static_cast<float>(opt.contentAmp * pat);
            }
        }
        img[i] = v;
    }
    cv::Mat m32(h_, w_, CV_32F, img.data());
    if (opt.blurSigmaPx > 0.0)
        cv::GaussianBlur(m32, m32, cv::Size(0, 0), opt.blurSigmaPx);
    if (opt.noiseSigma > 0.0) {
        cv::Mat noise(h_, w_, CV_32F);
        cv::RNG rng(opt.seed * 2654435761u + 12345u);
        rng.fill(noise, cv::RNG::NORMAL, 0.0, opt.noiseSigma);
        m32 += noise;
    }
    out->resize(W * H);
    cv::Mat m8(h_, w_, CV_8U, out->data());
    m32.convertTo(m8, CV_8U);
}

} // namespace pmt_test
