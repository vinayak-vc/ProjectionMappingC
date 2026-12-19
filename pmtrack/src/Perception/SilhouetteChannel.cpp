/**
 * @file SilhouetteChannel.cpp
 */
#include "PMTrack/Perception/SilhouetteChannel.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include <opencv2/imgproc.hpp>

namespace pmt {

namespace {
double NowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Even-odd rule; the polygon is small (play area), so this runs once per grid cell at Create() only.
bool InsidePolygon(const std::vector<Vec2>& poly, double x, double y) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x)
            in = !in;
    }
    return in;
}
constexpr int kTraceScale = 4; // contour traced on the mask upsampled 4x: boundary within 1/8 cell of the cell edge
} // namespace

std::vector<Vec2> TraceGridOutline(const uint8_t* mask, int cols, int rows, double cellMm, Vec2 origin, int closeCells,
                                   int maxPoints, double tolMm) {
    std::vector<Vec2> out;
    if (mask == nullptr || cols <= 0 || rows <= 0 || !(cellMm > 0.0) || maxPoints < 3)
        return out;
    // Pad so the closing (and the contour) never touch the border.
    const int pad = std::max(0, closeCells) + 2;
    cv::Mat m(rows + 2 * pad, cols + 2 * pad, CV_8U, cv::Scalar(0));
    cv::Mat(rows, cols, CV_8U, const_cast<uint8_t*>(mask)).copyTo(m(cv::Rect(pad, pad, cols, rows)));
    if (closeCells > 0)
        cv::morphologyEx(m, m, cv::MORPH_CLOSE,
                         cv::getStructuringElement(cv::MORPH_ELLIPSE, {2 * closeCells + 1, 2 * closeCells + 1}));
    cv::Mat up;
    cv::resize(m, up, {m.cols * kTraceScale, m.rows * kTraceScale}, 0, 0, cv::INTER_NEAREST);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(up, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_NONE);
    size_t best = contours.size();
    double bestArea = 0.0;
    for (size_t i = 0; i < contours.size(); ++i) {
        const double a = std::fabs(cv::contourArea(contours[i]));
        if (a > bestArea) {
            bestArea = a;
            best = i;
        }
    }
    if (best == contours.size() || contours[best].size() < 3)
        return out;
    // Pixel centre (u, v) of the upsampled mask -> table mm. Boundary pixels lie half an upsampled pixel inside the
    // region edge; that 1/8-cell bias (0.5 mm at 4 mm cells) is below the cell quantisation and is left alone.
    const double s = cellMm / kTraceScale;
    std::vector<cv::Point2f> pts;
    pts.reserve(contours[best].size());
    for (const cv::Point& p : contours[best])
        pts.emplace_back(static_cast<float>(origin.x + (p.x + 0.5) * s - pad * cellMm),
                         static_cast<float>(origin.y + (p.y + 0.5) * s - pad * cellMm));
    std::vector<cv::Point2f> simple;
    double eps = std::max(0.25 * s, tolMm);
    for (int iter = 0; iter < 20; ++iter) {
        cv::approxPolyDP(pts, simple, eps, true);
        if (static_cast<int>(simple.size()) <= maxPoints)
            break;
        eps *= 1.5;
    }
    if (simple.size() < 3 || static_cast<int>(simple.size()) > maxPoints)
        return out;
    out.reserve(simple.size());
    double area2 = 0.0;
    for (size_t i = 0; i < simple.size(); ++i) {
        const cv::Point2f& a = simple[i];
        const cv::Point2f& b = simple[(i + 1) % simple.size()];
        area2 += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
        out.push_back({a.x, a.y});
    }
    if (area2 < 0.0) // table frame: +X right, +Y up; counter-clockwise = positive area
        std::reverse(out.begin(), out.end());
    return out;
}

std::vector<Vec2> ToLocalFrame(const std::vector<Vec2>& table, double x, double y, double thetaDeg) {
    const double r = thetaDeg * 3.14159265358979323846 / 180.0, c = std::cos(r), s = std::sin(r);
    std::vector<Vec2> out;
    out.reserve(table.size());
    for (const Vec2& p : table) {
        const double dx = p.x - x, dy = p.y - y;
        out.push_back({c * dx + s * dy, -s * dx + c * dy});
    }
    return out;
}

struct SilhouetteChannel::Impl {
    SilhouetteConfig cfg;
    int w = 0, h = 0;
    double x0 = 0, y0 = 0;
    int cols = 0, rows = 0;
    std::vector<int32_t> lut; // pixel -> grid cell inside the play area, -1 = none
    std::vector<uint16_t> total, dark;
    cv::Mat med, small, bg, bgFull, grid, groups, labels, stats, centroids, sub;
    double ms = 0.0;
};

SilhouetteChannel::SilhouetteChannel() : impl_(std::make_unique<Impl>()) {}
SilhouetteChannel::~SilhouetteChannel() = default;

double SilhouetteChannel::lastMs() const noexcept {
    return impl_->ms;
}

Result SilhouetteChannel::Create(const TableFrame& frame, const std::vector<Vec2>& playArea, const SilhouetteConfig& cfg,
                                 std::unique_ptr<SilhouetteChannel>* out) {
    if (playArea.size() < 3)
        return Result::Fail("silhouette channel: play area needs at least 3 points");
    if (!(cfg.cellMm > 0.5 && cfg.cellMm < 50.0) || !(cfg.darkRatio > 0.0 && cfg.darkRatio < 1.0) ||
        !(cfg.cellDarkShare > 0.0 && cfg.cellDarkShare <= 1.0) || cfg.minBrightness < 0 || cfg.minBrightness > 255)
        return Result::Fail("silhouette channel: config out of range");
    auto ch = std::unique_ptr<SilhouetteChannel>(new SilhouetteChannel());
    Impl& m = *ch->impl_;
    m.cfg = cfg;
    m.w = frame.width();
    m.h = frame.height();
    if (m.w < 16 || m.h < 16)
        return Result::Fail("silhouette channel: camera size is not set");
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
        return Result::Fail("silhouette channel: grid size out of range (play area / cellMm)");
    std::vector<uint8_t> inside(static_cast<size_t>(m.cols) * static_cast<size_t>(m.rows));
    for (int iy = 0; iy < m.rows; ++iy)
        for (int ix = 0; ix < m.cols; ++ix)
            inside[static_cast<size_t>(iy) * static_cast<size_t>(m.cols) + static_cast<size_t>(ix)] =
                InsidePolygon(playArea, m.x0 + (ix + 0.5) * cfg.cellMm, m.y0 + (iy + 0.5) * cfg.cellMm) ? 1 : 0;
    m.lut.assign(static_cast<size_t>(m.w) * static_cast<size_t>(m.h), -1);
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            Vec2 t;
            if (!frame.PixelToTable({static_cast<double>(x), static_cast<double>(y)}, 0.0, &t))
                continue;
            const double fx = (t.x - m.x0) / cfg.cellMm, fy = (t.y - m.y0) / cfg.cellMm;
            if (!(fx >= 0.0 && fy >= 0.0 && fx < m.cols && fy < m.rows))
                continue;
            const size_t c = static_cast<size_t>(fy) * static_cast<size_t>(m.cols) + static_cast<size_t>(fx);
            if (inside[c])
                m.lut[static_cast<size_t>(y) * static_cast<size_t>(m.w) + static_cast<size_t>(x)] = static_cast<int32_t>(c);
        }
    }
    m.total.assign(inside.size(), 0);
    m.dark.assign(inside.size(), 0);
    *out = std::move(ch);
    return Result::Ok();
}

bool SilhouetteChannel::Process(const uint8_t* ir, int w, int h, std::vector<ObjectCandidate>* out) {
    Impl& m = *impl_;
    out->clear();
    if (w != m.w || h != m.h || ir == nullptr)
        return false;
    const double t0 = NowMs();
    const cv::Mat img(h, w, CV_8U, const_cast<uint8_t*>(ir));
    cv::medianBlur(img, m.med, 5); // the IR dot pattern is a few pixels wide
    // Local brightness: the bright surround fills dark objects (max filter about 200 mm wide at 1 m), then smooth.
    cv::resize(m.med, m.small, {w / 8, h / 8}, 0, 0, cv::INTER_AREA);
    cv::dilate(m.small, m.bg, cv::getStructuringElement(cv::MORPH_RECT, {15, 15}));
    cv::blur(m.bg, m.bg, {9, 9});
    cv::resize(m.bg, m.bgFull, {w, h}, 0, 0, cv::INTER_LINEAR);

    std::fill(m.total.begin(), m.total.end(), static_cast<uint16_t>(0));
    std::fill(m.dark.begin(), m.dark.end(), static_cast<uint16_t>(0));
    const float ratio = static_cast<float>(m.cfg.darkRatio);
    const int minB = m.cfg.minBrightness;
    const uint8_t* pm = m.med.data;
    const uint8_t* pb = m.bgFull.data;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < n; ++i) {
        const int32_t c = m.lut[i];
        if (c < 0 || pb[i] <= minB)
            continue;
        ++m.total[static_cast<size_t>(c)];
        if (static_cast<float>(pm[i]) < ratio * static_cast<float>(pb[i]))
            ++m.dark[static_cast<size_t>(c)];
    }
    m.grid.create(m.rows, m.cols, CV_8U);
    for (size_t c = 0; c < m.total.size(); ++c)
        m.grid.data[c] = (m.total[c] > 0 && m.dark[c] > m.cfg.cellDarkShare * m.total[c]) ? 255 : 0;
    const cv::Mat k3 = cv::getStructuringElement(cv::MORPH_RECT, {3, 3});
    cv::morphologyEx(m.grid, m.grid, cv::MORPH_OPEN, k3);
    cv::morphologyEx(m.grid, m.grid, cv::MORPH_CLOSE, k3, {-1, -1}, 2);
    // Group pieces: components of the mask dilated by half the gap; each object keeps only its own dark cells.
    const int gapCells = std::max(0, static_cast<int>(std::lround(m.cfg.groupGapMm / m.cfg.cellMm / 2.0)));
    if (gapCells > 0)
        cv::dilate(m.grid, m.groups, cv::getStructuringElement(cv::MORPH_RECT, {2 * gapCells + 1, 2 * gapCells + 1}));
    else
        m.grid.copyTo(m.groups);
    const int nl = cv::connectedComponentsWithStats(m.groups, m.labels, m.stats, m.centroids, 8, CV_32S);
    const double cellArea = m.cfg.cellMm * m.cfg.cellMm;
    std::vector<std::vector<cv::Point2f>> pts(static_cast<size_t>(std::max(0, nl)));
    for (int y = 0; y < m.rows; ++y) {
        const int32_t* row = m.labels.ptr<int32_t>(y);
        const uint8_t* dark = m.grid.ptr<uint8_t>(y);
        for (int x = 0; x < m.cols; ++x)
            if (row[x] > 0 && dark[x] != 0)
                pts[static_cast<size_t>(row[x])].emplace_back(static_cast<float>((x + 0.5) * m.cfg.cellMm),
                                                              static_cast<float>((y + 0.5) * m.cfg.cellMm));
    }
    for (int i = 1; i < nl; ++i) {
        if (pts[static_cast<size_t>(i)].size() < 3)
            continue;
        const double area = static_cast<double>(pts[static_cast<size_t>(i)].size()) * cellArea;
        if (area < m.cfg.minAreaMm2 || area > m.cfg.maxAreaMm2)
            continue;
        const cv::RotatedRect rr = cv::minAreaRect(pts[static_cast<size_t>(i)]);
        cv::Point2f v[4];
        rr.points(v);
        // Long edge direction -> theta in [0, 180) (table frame: +X right, +Y up; grid rows run along +Y).
        const cv::Point2f e1 = v[1] - v[0], e2 = v[2] - v[1];
        const cv::Point2f e = std::hypot(e1.x, e1.y) >= std::hypot(e2.x, e2.y) ? e1 : e2;
        double th = std::atan2(static_cast<double>(e.y), static_cast<double>(e.x)) * 180.0 / 3.14159265358979323846;
        th = std::fmod(th + 360.0, 180.0);
        ObjectCandidate c;
        c.cls = PMT_CLASS_BOOK; // depth-free rigid object, theta mod 180
        c.typeId = m.cfg.typeId;
        c.x = m.x0 + rr.center.x;
        c.y = m.y0 + rr.center.y;
        c.thetaDeg = th;
        c.heightMm = 0.0;
        c.longMm = std::max(rr.size.width, rr.size.height) + m.cfg.cellMm;
        c.shortMm = std::min(rr.size.width, rr.size.height) + m.cfg.cellMm;
        c.confidence = 0.6;
        c.blobId = i;
        if (m.cfg.outlineMaxPoints >= 3) {
            // This group's own dark cells inside its bounding box (the box of the dilated group covers them).
            const int bx = m.stats.at<int32_t>(i, cv::CC_STAT_LEFT), by = m.stats.at<int32_t>(i, cv::CC_STAT_TOP);
            const int bw = m.stats.at<int32_t>(i, cv::CC_STAT_WIDTH), bh = m.stats.at<int32_t>(i, cv::CC_STAT_HEIGHT);
            m.sub.create(bh, bw, CV_8U);
            for (int y = 0; y < bh; ++y) {
                const int32_t* lab = m.labels.ptr<int32_t>(by + y) + bx;
                const uint8_t* dk = m.grid.ptr<uint8_t>(by + y) + bx;
                uint8_t* dst = m.sub.ptr<uint8_t>(y);
                for (int x = 0; x < bw; ++x)
                    dst[x] = (lab[x] == i && dk[x] != 0) ? 255 : 0;
            }
            const std::vector<Vec2> poly =
                TraceGridOutline(m.sub.data, bw, bh, m.cfg.cellMm, {m.x0 + bx * m.cfg.cellMm, m.y0 + by * m.cfg.cellMm},
                                 gapCells /* closing radius: bridges gaps up to groupGapMm */, m.cfg.outlineMaxPoints, m.cfg.outlineToleranceMm);
            if (!poly.empty())
                c.outline = ToLocalFrame(poly, c.x, c.y, c.thetaDeg);
        }
        out->push_back(std::move(c));
    }
    m.ms = NowMs() - t0;
    return true;
}

} // namespace pmt
