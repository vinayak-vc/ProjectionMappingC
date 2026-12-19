/**
 * @file DepthChannel.cpp
 * @brief Depth -> height map -> blobs (plan 3.5 depth steps 1-3).
 */
#include "PMTrack/Perception/DepthChannel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <thread>

#include <opencv2/imgproc.hpp>

namespace pmt {

namespace {
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

// Table-frame direction of a pixel's ray for unit optical-axis depth (x, y, z) plus the Jacobian
// det of q = (x/z, y/z) with respect to the pixel grid, which gives the footprint of a pixel on a
// horizontal plane at height h: area = (h - camZ)^2 * det.
struct Dir {
    float x, y, z, det;
};

double NowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

bool PointInPolygon(const std::vector<Vec2>& poly, double x, double y) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if (((poly[i].y > y) != (poly[j].y > y)) &&
            (x < (poly[j].x - poly[i].x) * (y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x))
            in = !in;
    }
    return in;
}

// Median of the valid (non-NaN) values among up to three: 3 -> median, 2 -> mean, 1 -> value.
inline float Median3(float a, float b, float c) {
    const bool va = a == a, vb = b == b, vc = c == c; // NaN != NaN
    const int n = int(va) + int(vb) + int(vc);
    if (n == 3)
        return std::max(std::min(a, b), std::min(std::max(a, b), c));
    if (n == 0)
        return kNaN;
    float s = 0.0f;
    if (va)
        s += a;
    if (vb)
        s += b;
    if (vc)
        s += c;
    return s / static_cast<float>(n);
}
} // namespace

struct DepthChannel::Impl {
    DepthConfig cfg;
    int w = 0, h = 0;
    Vec3 cam;
    double x0 = 0, y0 = 0;
    int cols = 0, rows = 0;
    float invCell = 0;
    std::vector<Dir> lut;            // per-pixel ray LUT (see Dir)
    std::vector<int32_t> pixCell;    // grid cell of each pixel this frame, -1 = unused
    std::vector<uint8_t> inside;     // cell inside the play-area polygon
    std::vector<uint8_t> nearBorder; // inside cell within borderMargin of the polygon edge / grid edge
    std::vector<float> sum;
    std::vector<uint16_t> cnt;
    std::vector<float> hist[3];
    int histCount = 0, histNext = 0;
    std::vector<float> median, height;
    std::vector<float> bg, bgSum; // empty-table reference (backgroundFrames > 0)
    std::vector<uint16_t> bgCnt;
    int bgSeen = 0;
    bool bgReady = false;
    cv::Mat mask, labels, dist, interior;
};

DepthChannel::DepthChannel() : impl_(std::make_unique<Impl>()) {}
DepthChannel::~DepthChannel() = default;

Result DepthChannel::Create(const TableFrame& frame, const std::vector<Vec2>& playArea,
                            const DepthConfig& cfg, std::unique_ptr<DepthChannel>* out) {
    if (playArea.size() < 3)
        return Result::Fail("depth channel: play area needs at least 3 points");
    if (!(cfg.cellMm > 0.5 && cfg.cellMm < 50.0))
        return Result::Fail("depth channel: cellMm must be in 0.5..50");
    if (cfg.medianFrames < 1 || cfg.medianFrames > 3)
        return Result::Fail("depth channel: medianFrames must be 1..3");
    if (cfg.backgroundFrames < 0 || cfg.backgroundFrames > 10000)
        return Result::Fail("depth channel: backgroundFrames must be 0..10000");
    auto ch = std::unique_ptr<DepthChannel>(new DepthChannel());
    Impl& m = *ch->impl_;
    m.cfg = cfg;
    m.w = frame.width();
    m.h = frame.height();
    if (m.w < 8 || m.h < 8)
        return Result::Fail("depth channel: camera size is not set");
    m.cam = frame.cameraPosition();

    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const Vec2& p : playArea) {
        minX = std::min(minX, p.x);
        minY = std::min(minY, p.y);
        maxX = std::max(maxX, p.x);
        maxY = std::max(maxY, p.y);
    }
    m.x0 = minX;
    m.y0 = minY;
    m.cols = static_cast<int>(std::ceil((maxX - minX) / cfg.cellMm));
    m.rows = static_cast<int>(std::ceil((maxY - minY) / cfg.cellMm));
    if (m.cols < 4 || m.rows < 4 || m.cols > 4000 || m.rows > 4000)
        return Result::Fail("depth channel: grid size out of range (play area / cellMm)");
    m.invCell = static_cast<float>(1.0 / cfg.cellMm);
    const size_t cells = static_cast<size_t>(m.cols) * static_cast<size_t>(m.rows);

    // Ray LUT: optical-axis depth z -> table point cam + z * dir.
    const size_t n = static_cast<size_t>(m.w) * static_cast<size_t>(m.h);
    m.lut.resize(n);
    const Lens& lens = frame.lens();
    const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    auto work = [&](int rowBegin, int rowEnd) {
        for (int y = rowBegin; y < rowEnd; ++y) {
            for (int x = 0; x < m.w; ++x) {
                Vec2 u;
                Dir d{kNaN, kNaN, kNaN, 0.0f};
                if (lens.Undistort({static_cast<double>(x), static_cast<double>(y)}, &u)) {
                    const Vec3 t = frame.CameraDirToTable({u.x, u.y, 1.0});
                    d = {static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.z), 0.0f};
                }
                m.lut[static_cast<size_t>(y) * static_cast<size_t>(m.w) + static_cast<size_t>(x)] = d;
            }
        }
    };
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < hw; ++i) {
        const int a = static_cast<int>(static_cast<long long>(m.h) * i / hw);
        const int b = static_cast<int>(static_cast<long long>(m.h) * (i + 1) / hw);
        pool.emplace_back(work, a, b);
    }
    for (auto& t : pool)
        t.join();
    // Pixel footprint Jacobian (central differences of q = dir.xy / dir.z, one-sided at the borders).
    auto qOf = [&](int x, int y, double* qx, double* qy) {
        const Dir& d = m.lut[static_cast<size_t>(y) * static_cast<size_t>(m.w) + static_cast<size_t>(x)];
        *qx = static_cast<double>(d.x) / d.z;
        *qy = static_cast<double>(d.y) / d.z;
        return std::isfinite(*qx) && std::isfinite(*qy);
    };
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            const int xa = std::max(0, x - 1), xb = std::min(m.w - 1, x + 1);
            const int ya = std::max(0, y - 1), yb = std::min(m.h - 1, y + 1);
            double a[2], b[2], c[2], e[2];
            Dir& d = m.lut[static_cast<size_t>(y) * static_cast<size_t>(m.w) + static_cast<size_t>(x)];
            if (!(qOf(xa, y, &a[0], &a[1]) && qOf(xb, y, &b[0], &b[1]) && qOf(x, ya, &c[0], &c[1]) &&
                  qOf(x, yb, &e[0], &e[1]))) {
                d.det = 0.0f;
                continue;
            }
            const double ux = (b[0] - a[0]) / (xb - xa), uy = (b[1] - a[1]) / (xb - xa);
            const double vx = (e[0] - c[0]) / (yb - ya), vy = (e[1] - c[1]) / (yb - ya);
            d.det = static_cast<float>(std::fabs(ux * vy - uy * vx));
        }
    }
    m.pixCell.assign(n, -1);

    // Grid masks.
    m.inside.assign(cells, 0);
    for (int iy = 0; iy < m.rows; ++iy)
        for (int ix = 0; ix < m.cols; ++ix)
            m.inside[static_cast<size_t>(iy) * static_cast<size_t>(m.cols) + static_cast<size_t>(ix)] =
                PointInPolygon(playArea, m.x0 + (ix + 0.5) * cfg.cellMm, m.y0 + (iy + 0.5) * cfg.cellMm) ? 1 : 0;
    {
        const int k = std::max(1, static_cast<int>(std::ceil(cfg.borderMarginMm / cfg.cellMm)));
        cv::Mat in(m.rows, m.cols, CV_8U, m.inside.data()), eroded;
        cv::erode(in, eroded, cv::getStructuringElement(cv::MORPH_RECT, {2 * k + 1, 2 * k + 1}),
                  {-1, -1}, 1, cv::BORDER_CONSTANT, cv::Scalar(0));
        m.nearBorder.assign(cells, 0);
        for (size_t i = 0; i < cells; ++i)
            m.nearBorder[i] = (m.inside[i] != 0 && eroded.data[i] == 0) ? 1 : 0;
    }
    m.sum.assign(cells, 0.0f);
    m.cnt.assign(cells, 0);
    for (auto& hgrid : m.hist)
        hgrid.assign(cells, kNaN);
    m.median.assign(cells, kNaN);
    m.height.assign(cells, kNaN);
    *out = std::move(ch);
    return Result::Ok();
}

bool DepthChannel::LearningBackground() const noexcept {
    return impl_->cfg.backgroundFrames > 0 && !impl_->bgReady;
}

void DepthChannel::RelearnBackground() {
    Impl& m = *impl_;
    m.bg.clear();
    m.bgSum.clear();
    m.bgCnt.clear();
    m.bgSeen = 0;
    m.bgReady = false;
}

void DepthChannel::Reset() {
    Impl& m = *impl_;
    m.histCount = 0;
    m.histNext = 0;
    for (auto& hgrid : m.hist)
        std::fill(hgrid.begin(), hgrid.end(), kNaN);
    std::fill(m.height.begin(), m.height.end(), kNaN);
}

int DepthChannel::cols() const noexcept {
    return impl_->cols;
}
int DepthChannel::rows() const noexcept {
    return impl_->rows;
}
double DepthChannel::cellMm() const noexcept {
    return impl_->cfg.cellMm;
}
Vec2 DepthChannel::origin() const noexcept {
    return {impl_->x0, impl_->y0};
}
const std::vector<float>& DepthChannel::heightMap() const noexcept {
    return impl_->height;
}
double DepthChannel::ValidCellRatio() const noexcept {
    const Impl& m = *impl_;
    if (m.cfg.backgroundFrames > 0 && !m.bgReady)
        return 1.0; // learning the empty table: no heights yet, which is not a depth problem
    size_t inside = 0, valid = 0;
    const size_t n = std::min(m.inside.size(), m.height.size());
    for (size_t i = 0; i < n; ++i) {
        if (m.inside[i] == 0)
            continue;
        ++inside;
        if (m.height[i] == m.height[i]) // not NaN
            ++valid;
    }
    return inside == 0 ? 1.0 : static_cast<double>(valid) / static_cast<double>(inside);
}
Vec2 DepthChannel::CellCentre(double ix, double iy) const noexcept {
    return {impl_->x0 + (ix + 0.5) * impl_->cfg.cellMm, impl_->y0 + (iy + 0.5) * impl_->cfg.cellMm};
}

void DepthChannel::RenderHeightImage(uint8_t* out) const {
    const Impl& m = *impl_;
    const size_t cells = m.height.size();
    for (size_t i = 0; i < cells; ++i) {
        const float v = m.height[i];
        out[i] = (v == v && v > 0.0f) ? static_cast<uint8_t>(std::min(255.0f, v * 4.0f)) : uint8_t{0};
    }
}

bool DepthChannel::Process(const uint16_t* depth, int w, int h, DepthResult* res) {
    Impl& m = *impl_;
    if (w != m.w || h != m.h || depth == nullptr)
        return false;
    const double t0 = NowMs();
    res->blobs.clear();
    res->validPixels = res->filledCells = 0;

    // ---- 1. project every valid pixel into the grid, mean height per cell
    const size_t cells = m.sum.size();
    std::fill(m.sum.begin(), m.sum.end(), 0.0f);
    std::fill(m.cnt.begin(), m.cnt.end(), static_cast<uint16_t>(0));
    const float cx = static_cast<float>(m.cam.x), cy = static_cast<float>(m.cam.y),
                cz = static_cast<float>(m.cam.z);
    const float fx0 = static_cast<float>(m.x0), fy0 = static_cast<float>(m.y0);
    const float fx1 = fx0 + static_cast<float>(m.cols) * static_cast<float>(m.cfg.cellMm);
    const float fy1 = fy0 + static_cast<float>(m.rows) * static_cast<float>(m.cfg.cellMm);
    const float inv = m.invCell;
    const uint16_t dmin = m.cfg.minDepthMm, dmax = m.cfg.maxDepthMm;
    const Dir* lut = m.lut.data();
    float* sum = m.sum.data();
    uint16_t* cnt = m.cnt.data();
    const uint8_t* inside = m.inside.data();
    const int cols = m.cols;
    int valid = 0;
    const size_t npix = static_cast<size_t>(w) * static_cast<size_t>(h);
    int32_t* pixCell = m.pixCell.data();
    for (size_t i = 0; i < npix; ++i) {
        pixCell[i] = -1;
        const uint16_t zi = depth[i];
        if (zi < dmin || zi > dmax)
            continue;
        const float z = static_cast<float>(zi);
        const Dir d = lut[i];
        const float x = cx + z * d.x, y = cy + z * d.y;
        // NaN (unprojectable pixel) fails every comparison, so it is skipped here.
        if (!(x >= fx0 && x < fx1 && y >= fy0 && y < fy1))
            continue;
        const size_t c = static_cast<size_t>((y - fy0) * inv) * static_cast<size_t>(cols) +
                         static_cast<size_t>((x - fx0) * inv);
        if (c >= cells || inside[c] == 0)
            continue;
        sum[c] += cz + z * d.z;
        ++cnt[c];
        pixCell[i] = static_cast<int32_t>(c);
        ++valid;
    }
    res->validPixels = valid;
    const double t1 = NowMs();

    // ---- 1b. empty-table reference: learn it from the first frames, then subtract it
    if (m.cfg.backgroundFrames > 0 && !m.bgReady) {
        if (m.bgSum.size() != cells) {
            m.bgSum.assign(cells, 0.0f);
            m.bgCnt.assign(cells, 0);
            m.bgSeen = 0;
        }
        for (size_t c = 0; c < cells; ++c) {
            if (cnt[c] != 0) {
                m.bgSum[c] += sum[c] / static_cast<float>(cnt[c]);
                ++m.bgCnt[c];
            }
        }
        if (++m.bgSeen >= m.cfg.backgroundFrames) {
            m.bg.assign(cells, kNaN);
            const int need = std::max(1, m.cfg.backgroundFrames / 2);
            for (size_t c = 0; c < cells; ++c)
                if (m.bgCnt[c] >= need)
                    m.bg[c] = m.bgSum[c] / static_cast<float>(m.bgCnt[c]);
            m.bgSum.clear();
            m.bgCnt.clear();
            m.bgReady = true; // this frame is processed below against the new reference
        }
        if (!m.bgReady) {
            std::fill(m.height.begin(), m.height.end(), kNaN);
            res->totalMs = NowMs() - t0;
            return true; // learning: no blobs yet
        }
    }

    // ---- 2. temporal median over the last medianFrames grids, then hole fill
    std::vector<float>& cur = m.hist[m.histNext];
    const bool useBg = m.bgReady && m.bg.size() == cells;
    for (size_t c = 0; c < cells; ++c) {
        float v = cnt[c] != 0 ? sum[c] / static_cast<float>(cnt[c]) : kNaN;
        if (useBg && m.bg[c] == m.bg[c])
            v -= m.bg[c];
        cur[c] = v;
    }
    m.histNext = (m.histNext + 1) % 3;
    m.histCount = std::min(m.histCount + 1, 3);
    const int mf = std::min(m.cfg.medianFrames, m.histCount);
    {
        const float* a = cur.data();
        const float* b = m.hist[(m.histNext + 1) % 3].data(); // previous
        const float* c3 = m.hist[m.histNext].data();           // two frames ago
        float* med = m.median.data();
        if (mf >= 3) {
            for (size_t c = 0; c < cells; ++c) {
                // Cheap common case first: nothing valid in any of the three frames.
                if (a[c] != a[c] && b[c] != b[c] && c3[c] != c3[c])
                    med[c] = kNaN;
                else
                    med[c] = Median3(a[c], b[c], c3[c]);
            }
        } else if (mf == 2) {
            for (size_t c = 0; c < cells; ++c)
                med[c] = Median3(a[c], b[c], kNaN);
        } else {
            for (size_t c = 0; c < cells; ++c)
                med[c] = a[c];
        }
    }
    {
        const int R = m.cfg.holeFillCells;
        const int rows = m.rows;
        float* out = m.height.data();
        const float* med = m.median.data();
        int filled = 0;
        // Valid-neighbour counts over the fill window (box sum): holes with too few valid neighbours
        // (large invalid regions) are skipped without scanning their window.
        cv::Mat validMask(rows, cols, CV_8U), nbCount;
        for (size_t c = 0; c < cells; ++c)
            validMask.data[c] = med[c] == med[c] ? 1 : 0;
        if (R > 0)
            cv::boxFilter(validMask, nbCount, CV_16S, {2 * R + 1, 2 * R + 1}, {-1, -1}, false, cv::BORDER_CONSTANT);
        for (int iy = 0; iy < rows; ++iy) {
            for (int ix = 0; ix < cols; ++ix) {
                const size_t c = static_cast<size_t>(iy) * static_cast<size_t>(cols) + static_cast<size_t>(ix);
                const float v = med[c];
                if (v == v || inside[c] == 0 || R <= 0) {
                    out[c] = v;
                    continue;
                }
                if (nbCount.at<int16_t>(iy, ix) < m.cfg.holeFillMinNeighbours) {
                    out[c] = kNaN;
                    continue;
                }
                float s = 0.0f, lo = 1e30f, hi = -1e30f;
                int n = 0;
                const float maxRange = static_cast<float>(m.cfg.holeFillMaxRangeMm);
                bool steep = false;
                for (int dy = std::max(0, iy - R); dy <= std::min(rows - 1, iy + R) && !steep; ++dy) {
                    const float* row = med + static_cast<size_t>(dy) * static_cast<size_t>(cols);
                    for (int dx = std::max(0, ix - R); dx <= std::min(cols - 1, ix + R); ++dx) {
                        const float q = row[dx];
                        if (q == q) {
                            s += q;
                            lo = std::min(lo, q);
                            hi = std::max(hi, q);
                            ++n;
                            if (hi - lo > maxRange) { // height step beside the hole: occlusion shadow
                                steep = true;
                                break;
                            }
                        }
                    }
                }
                if (n >= m.cfg.holeFillMinNeighbours && hi - lo <= static_cast<float>(m.cfg.holeFillMaxRangeMm)) {
                    out[c] = s / static_cast<float>(n);
                    ++filled;
                } else {
                    out[c] = kNaN;
                }
            }
        }
        res->filledCells = filled;
    }
    const double t2 = NowMs();

    // ---- 3. threshold, morphology, components
    if (m.mask.rows != m.rows || m.mask.cols != m.cols)
        m.mask.create(m.rows, m.cols, CV_8U);
    {
        const float thr = static_cast<float>(m.cfg.thresholdMm);
        const float* hm = m.height.data();
        uint8_t* mk = m.mask.data;
        for (size_t c = 0; c < cells; ++c)
            mk[c] = hm[c] > thr ? 255 : 0; // NaN compares false
    }
    const cv::Mat k3 = cv::getStructuringElement(cv::MORPH_RECT, {3, 3});
    if (m.cfg.openIterations > 0)
        cv::morphologyEx(m.mask, m.mask, cv::MORPH_OPEN, k3, {-1, -1}, m.cfg.openIterations);
    if (m.cfg.closeIterations > 0)
        cv::morphologyEx(m.mask, m.mask, cv::MORPH_CLOSE, k3, {-1, -1}, m.cfg.closeIterations);
    const int nl = cv::connectedComponents(m.mask, m.labels, 8, CV_32S);
    if (nl > 1) {
        // Interior = cells at least interiorMarginMm inside the blob (Euclidean, so a rotated rectangle
        // erodes to a smaller rectangle with the same centre and axes). The distance is measured to the
        // nearest empty cell centre, which lies half a cell beyond the blob edge.
        cv::distanceTransform(m.mask, m.dist, cv::DIST_L2, cv::DIST_MASK_5);
        const float interiorDist = static_cast<float>(m.cfg.interiorMarginMm / m.cfg.cellMm + 0.5);

        struct Acc {
            int n = 0, nInt = 0;
            double sx = 0, sy = 0, sh = 0, sh2 = 0, maxInt = -1e30, maxAll = -1e30;
            bool border = false;
            std::vector<cv::Point2f> corners;
            double w = 0, wx = 0, wy = 0, wxx = 0, wxy = 0, wyy = 0; // footprint-weighted pixel moments
        };
        std::vector<Acc> acc(static_cast<size_t>(nl));
        const int* lab = m.labels.ptr<int>();
        const float* dist = m.dist.ptr<float>();
        const float* hm = m.height.data();
        const int rows = m.rows;
        // Pass A (cells): counts, interior height statistics, border contact, boundary corner points.
        for (int iy = 0; iy < rows; ++iy) {
            for (int ix = 0; ix < cols; ++ix) {
                const size_t c = static_cast<size_t>(iy) * static_cast<size_t>(cols) + static_cast<size_t>(ix);
                const int l = lab[c];
                if (l <= 0)
                    continue;
                Acc& a = acc[static_cast<size_t>(l)];
                ++a.n;
                a.sx += ix;
                a.sy += iy;
                const double hv = static_cast<double>(hm[c] == hm[c] ? hm[c] : 0.0f);
                a.maxAll = std::max(a.maxAll, hv);
                if (dist[c] >= interiorDist) {
                    ++a.nInt;
                    a.sh += hv;
                    a.sh2 += hv * hv;
                    a.maxInt = std::max(a.maxInt, hv);
                }
                if (m.nearBorder[c] != 0)
                    a.border = true;
                const bool edge = ix == 0 || iy == 0 || ix == cols - 1 || iy == rows - 1 ||
                                  lab[c - 1] != l || lab[c + 1] != l ||
                                  lab[c - static_cast<size_t>(cols)] != l || lab[c + static_cast<size_t>(cols)] != l;
                if (edge) {
                    const float fx = static_cast<float>(ix), fy = static_cast<float>(iy);
                    a.corners.push_back({fx, fy});
                    a.corners.push_back({fx + 1, fy});
                    a.corners.push_back({fx, fy + 1});
                    a.corners.push_back({fx + 1, fy + 1});
                }
            }
        }
        // Pass B (pixels): moments of each blob's top-surface samples, every pixel weighted by its
        // footprint on the table, so the result does not depend on where pixel centres fall relative
        // to the grid (cell means of a few samples are too coarse for 2 mm poses, and cells next to an
        // occlusion shadow read full height). A pixel counts as top surface when its height is within
        // a band around the blob's plateau and it is not on a steep step (side walls of the object and
        // pixels next to invalid ones are excluded by the neighbour test), which is symmetric around
        // the object whichever side faces the camera.
        const float gradTol = static_cast<float>(m.cfg.topGradientMm);
        // Pixel pose only for blobs that can be table objects (arms and huge blobs only need the hull).
        std::vector<char> needPose(static_cast<size_t>(nl), 0);
        for (int l = 1; l < nl; ++l) {
            const Acc& a = acc[static_cast<size_t>(l)];
            needPose[static_cast<size_t>(l)] = !a.border && a.n * m.cfg.cellMm * m.cfg.cellMm <= m.cfg.poseMaxAreaMm2 &&
                                               a.maxAll <= m.cfg.poseMaxHeightMm;
        }
        auto heightAt = [&](size_t i, float* hOut) {
            const uint16_t zi = depth[i];
            if (zi < dmin || zi > dmax || lut[i].z != lut[i].z)
                return false;
            *hOut = cz + static_cast<float>(zi) * lut[i].z;
            return true;
        };
        for (int py = 1; py < h - 1; ++py) {
            for (int px = 1; px < w - 1; ++px) {
                const size_t i = static_cast<size_t>(py) * static_cast<size_t>(w) + static_cast<size_t>(px);
                const int32_t c = pixCell[i];
                if (c < 0)
                    continue;
                const int l = lab[c];
                if (l <= 0 || !needPose[static_cast<size_t>(l)])
                    continue;
                Acc& a = acc[static_cast<size_t>(l)];
                const Dir d = lut[i];
                const float z = static_cast<float>(depth[i]);
                const float hh = cz + z * d.z; // height of this sample
                const double plateau = a.nInt > 0 ? a.sh / a.nInt : a.maxAll;
                if (std::fabs(static_cast<double>(hh) - plateau) > std::max(4.0, 0.2 * plateau))
                    continue; // not on the top surface
                float n0, n1, n2, n3;
                if (!(heightAt(i - 1, &n0) && heightAt(i + 1, &n1) && heightAt(i - static_cast<size_t>(w), &n2) &&
                      heightAt(i + static_cast<size_t>(w), &n3)))
                    continue;
                if (std::fabs(n0 - hh) > gradTol || std::fabs(n1 - hh) > gradTol ||
                    std::fabs(n2 - hh) > gradTol || std::fabs(n3 - hh) > gradTol)
                    continue; // steep: wall or edge pixel
                const double H = static_cast<double>(cz) - static_cast<double>(hh);
                const double wgt = H * H * static_cast<double>(d.det);
                const double x = static_cast<double>(cx + z * d.x), y = static_cast<double>(cy + z * d.y);
                a.w += wgt;
                a.wx += wgt * x;
                a.wy += wgt * y;
                a.wxx += wgt * x * x;
                a.wxy += wgt * x * y;
                a.wyy += wgt * y * y;
            }
        }
        const double cell = m.cfg.cellMm;
        int nextId = 0;
        for (int l = 1; l < nl; ++l) {
            const Acc& a = acc[static_cast<size_t>(l)];
            const double areaMm2 = a.n * cell * cell;
            if (areaMm2 < m.cfg.minBlobAreaMm2)
                continue;
            DepthBlob b;
            b.id = nextId++;
            b.cellCount = a.n;
            b.areaMm2 = areaMm2;
            const bool hasInt = a.nInt > 0;
            b.meanHeightMm = hasInt ? a.sh / a.nInt : a.maxAll;
            b.maxHeightMm = hasInt ? a.maxInt : a.maxAll;
            if (hasInt) {
                const double var = a.sh2 / a.nInt - b.meanHeightMm * b.meanHeightMm;
                b.heightStdMm = std::sqrt(std::max(0.0, var));
            }
            b.centroid = {m.x0 + (a.sx / a.n + 0.5) * cell, m.y0 + (a.sy / a.n + 0.5) * cell};
            b.touchesBorder = a.border;
            // Rectangle around the thresholded cells (corner points), hull.
            const cv::RotatedRect rr = cv::minAreaRect(a.corners);
            b.rectCenter = {m.x0 + rr.center.x * cell, m.y0 + rr.center.y * cell};
            b.rectLongMm = std::max(rr.size.width, rr.size.height) * cell;
            b.rectShortMm = std::min(rr.size.width, rr.size.height) * cell;
            b.rectangularity = b.rectLongMm * b.rectShortMm > 0 ? areaMm2 / (b.rectLongMm * b.rectShortMm) : 0.0;
            std::vector<cv::Point2f> hull;
            cv::convexHull(a.corners, hull, false, true);
            b.hull.reserve(hull.size());
            for (const cv::Point2f& p : hull)
                b.hull.push_back({m.x0 + p.x * cell, m.y0 + p.y * cell});
            // Counter-clockwise in the (y up) table frame: make the orientation explicit via the
            // signed area instead of relying on OpenCV's y-down convention.
            double signedArea = 0.0;
            for (size_t k = 0; k < b.hull.size(); ++k) {
                const Vec2& p0 = b.hull[k];
                const Vec2& p1 = b.hull[(k + 1) % b.hull.size()];
                signedArea += p0.x * p1.y - p1.x * p0.y;
            }
            if (signedArea < 0.0)
                std::reverse(b.hull.begin(), b.hull.end());
            float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
            for (const cv::Point2f& p : a.corners) {
                minx = std::min(minx, p.x);
                miny = std::min(miny, p.y);
                maxx = std::max(maxx, p.x);
                maxy = std::max(maxy, p.y);
            }
            b.bboxMin = {m.x0 + minx * cell, m.y0 + miny * cell};
            b.bboxMax = {m.x0 + maxx * cell, m.y0 + maxy * cell};
            // Pose from the interior samples; falls back to the rectangle for blobs without interior.
            double deg = 0.0;
            b.topCoverage = areaMm2 > 0 ? a.w / areaMm2 : 0.0;
            const bool enough = a.w > 0 && b.topCoverage >= m.cfg.minTopCoverage;
            if (enough) {
                const double mx = a.wx / a.w, my = a.wy / a.w;
                const double sxx = a.wxx / a.w - mx * mx, syy = a.wyy / a.w - my * my,
                             sxy = a.wxy / a.w - mx * my;
                const double tr = sxx + syy, det = sxx * syy - sxy * sxy;
                const double disc = std::sqrt(std::max(0.0, tr * tr / 4.0 - det));
                const double l1 = tr / 2.0 + disc, l2 = std::max(0.0, tr / 2.0 - disc);
                deg = 0.5 * std::atan2(2.0 * sxy, sxx - syy) * 180.0 / 3.14159265358979323846;
                b.poseCenter = {mx, my};
                b.poseFromSamples = true;
                // Uniform rectangle: variance = L^2 / 12 (the samples stop about one pixel short of the
                // edge, so the sizes read a few mm small).
                b.poseLongMm = std::sqrt(12.0 * l1);
                b.poseShortMm = std::sqrt(12.0 * l2);
            } else {
                b.poseCenter = b.rectCenter;
                b.poseLongMm = b.rectLongMm;
                b.poseShortMm = b.rectShortMm;
                // Long side of the minimum-area rectangle.
                cv::Point2f pts[4];
                rr.points(pts);
                const cv::Point2f e0 = pts[1] - pts[0], e1 = pts[2] - pts[1];
                const cv::Point2f e = std::hypot(e0.x, e0.y) >= std::hypot(e1.x, e1.y) ? e0 : e1;
                deg = std::atan2(e.y, e.x) * 180.0 / 3.14159265358979323846;
            }
            deg = std::fmod(deg, 180.0);
            if (deg < 0)
                deg += 180.0;
            b.thetaDeg = deg;
            res->blobs.push_back(std::move(b));
        }
    }
    const double t3 = NowMs();
    res->projectMs = t1 - t0;
    res->filterMs = t2 - t1;
    res->blobMs = t3 - t2;
    res->totalMs = t3 - t0;
    return true;
}

} // namespace pmt
