/**
 * @file CardChannel.cpp
 * @brief Card (glyph) channel, see CardChannel.h.
 */
#include "PMTrack/Perception/CardChannel.h"

#include <algorithm>
#include <cmath>
#include <map>

#include <opencv2/core.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>

#include "PMTrack/Pipeline/Frame.h"

namespace pmt {

namespace {
constexpr double kPi = 3.14159265358979323846;

// "aruco-4x4-50" -> cv::aruco predefined dictionary id (DICT_4X4_50 = 0, ..., ordering by size then count).
bool ParseDictionary(const std::string& name, int* out) {
    // Strict "aruco-<n>x<n>-<count>" parse (digits only).
    auto num = [](const std::string& t, int* v) {
        if (t.empty() || t.size() > 5)
            return false;
        int r = 0;
        for (char ch : t) {
            if (ch < '0' || ch > '9')
                return false;
            r = r * 10 + (ch - '0');
        }
        *v = r;
        return true;
    };
    if (name.compare(0, 6, "aruco-") != 0)
        return false;
    const size_t x = name.find('x', 6), dash = name.find('-', 6);
    if (x == std::string::npos || dash == std::string::npos || dash < x)
        return false;
    int n = 0, m = 0, count = 0;
    if (!num(name.substr(6, x - 6), &n) || !num(name.substr(x + 1, dash - x - 1), &m) || !num(name.substr(dash + 1), &count) ||
        n != m || n < 4 || n > 7)
        return false;
    int k = -1;
    switch (count) {
    case 50: k = 0; break;
    case 100: k = 1; break;
    case 250: k = 2; break;
    case 1000: k = 3; break;
    default: return false;
    }
    *out = (n - 4) * 4 + k;
    return true;
}


double Bilinear(const uint8_t* im, int w, int h, double x, double y) {
    if (!(x >= 0.0 && y >= 0.0 && x <= w - 1.001 && y <= h - 1.001))
        return -1.0;
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
    const double fx = x - x0, fy = y - y0;
    const uint8_t* p = im + static_cast<size_t>(y0) * static_cast<size_t>(w) + static_cast<size_t>(x0);
    return (1 - fy) * ((1 - fx) * p[0] + fx * p[1]) + fy * ((1 - fx) * p[w] + fx * p[w + 1]);
}

struct Line {
    double px = 0, py = 0; ///< Point on the line.
    double dx = 1, dy = 0; ///< Unit direction.
};

// Total-least-squares line through points with one robust re-weighting pass (outliers > 3 MAD, min 0.4 mm).
bool FitLine(const std::vector<Vec2>& pts, Line* out) {
    if (pts.size() < 4)
        return false;
    auto fit = [](const std::vector<Vec2>& v, Line* l) {
        double mx = 0, my = 0;
        for (const Vec2& p : v) {
            mx += p.x;
            my += p.y;
        }
        mx /= static_cast<double>(v.size());
        my /= static_cast<double>(v.size());
        double sxx = 0, syy = 0, sxy = 0;
        for (const Vec2& p : v) {
            sxx += (p.x - mx) * (p.x - mx);
            syy += (p.y - my) * (p.y - my);
            sxy += (p.x - mx) * (p.y - my);
        }
        const double phi = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
        *l = {mx, my, std::cos(phi), std::sin(phi)};
    };
    Line l;
    fit(pts, &l);
    std::vector<double> res;
    for (const Vec2& p : pts)
        res.push_back(std::fabs((p.x - l.px) * l.dy - (p.y - l.py) * l.dx));
    std::vector<double> sorted = res;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2), sorted.end());
    const double thr = std::max(0.4, 3.0 * 1.4826 * sorted[sorted.size() / 2]);
    std::vector<Vec2> in;
    for (size_t i = 0; i < pts.size(); ++i)
        if (res[i] <= thr)
            in.push_back(pts[i]);
    if (in.size() < 4)
        return false;
    fit(in, &l);
    *out = l;
    return true;
}

bool Intersect(const Line& a, const Line& b, Vec2* out) {
    const double det = a.dx * (-b.dy) - a.dy * (-b.dx); // solve a.p + t a.d = b.p + s b.d
    if (std::fabs(det) < 1e-6)
        return false;
    const double rx = b.px - a.px, ry = b.py - a.py;
    const double t = (rx * (-b.dy) - ry * (-b.dx)) / det;
    *out = {a.px + t * a.dx, a.py + t * a.dy};
    return true;
}

struct Det {
    std::array<std::vector<Vec2>, 4> edge; ///< Sub-pixel edge points per side (pixels), filled by CollectEdges.
    bool hasEdges = false;
    int id = -1;
    std::array<Vec2, 4> px{};
};

struct Seen {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int64_t lastFrame = 0;
};
} // namespace

struct CardChannel::Impl {
    TableFrame frame;
    const Catalog* catalog = nullptr;
    cv::aruco::ArucoDetector detector;
    cv::aruco::DetectorParameters params;
    int64_t counter = 0;
    std::map<int, Seen> seen;
    // scratch (reused)
    std::vector<std::vector<cv::Point2f>> corners, rejected;
    std::vector<int> ids;
    std::vector<Det> dets;
    int cells = 6; ///< Glyph cells per side including the border (dictionary bits + 2).

    // Sub-pixel edge points of the glyph's four sides (border -> quiet zone transition, half-level crossing).
    void CollectEdges(const uint8_t* im, int w, int h, Det* d) const {
        d->hasEdges = false;
        double side = 0.0;
        for (size_t k = 0; k < 4; ++k) {
            const Vec2 &a = d->px[k], &b = d->px[(k + 1) % 4];
            side += std::hypot(b.x - a.x, b.y - a.y) / 4.0;
        }
        const double module = side / cells;
        const double halfW = std::clamp(0.45 * module, 1.0, 3.0);
        const double step = 0.25;
        const int nSteps = static_cast<int>(std::ceil(2.0 * halfW / step));
        for (size_t k = 0; k < 4; ++k) {
            d->edge[k].clear();
            const Vec2 &a = d->px[k], &b = d->px[(k + 1) % 4];
            const double len = std::hypot(b.x - a.x, b.y - a.y);
            if (len < 8.0)
                return;
            const double tx = (b.x - a.x) / len, ty = (b.y - a.y) / len;
            const double nx = ty, ny = -tx; // outward normal (corners run clockwise in image coordinates)
            const int count = std::clamp(static_cast<int>(len / 3.0), 5, 10);
            for (int i = 0; i < count; ++i) {
                const double s = 0.15 + 0.70 * (i + 0.5) / count;
                const double cx = a.x + tx * len * s, cy = a.y + ty * len * s;
                double prof[64];
                bool ok = nSteps + 1 <= 64;
                for (int j = 0; ok && j <= nSteps; ++j) {
                    const double u = -halfW + j * step;
                    prof[j] = Bilinear(im, w, h, cx + nx * u, cy + ny * u);
                    ok = prof[j] >= 0.0;
                }
                if (!ok)
                    continue;
                const double lo = prof[0], hi = prof[nSteps];
                if (hi - lo < 25.0) // not an edge (inside dark, outside bright)
                    continue;
                const double mid = 0.5 * (lo + hi);
                for (int j = 0; j < nSteps; ++j)
                    if (prof[j] < mid && prof[j + 1] >= mid) {
                        const double f = (mid - prof[j]) / (prof[j + 1] - prof[j]);
                        const double u = -halfW + (j + f) * step;
                        d->edge[k].push_back({cx + nx * u, cy + ny * u});
                        break;
                    }
            }
            if (d->edge[k].size() < 4)
                return;
        }
        d->hasEdges = true;
    }

    // Corners from the four edge lines fitted ON the plane z; false if a fit or intersection fails.
    bool FitQuad(const Det& d, double z, std::array<Vec2, 4>* mm) const {
        std::array<Line, 4> lines;
        for (size_t k = 0; k < 4; ++k) {
            std::vector<Vec2> pts;
            pts.reserve(d.edge[k].size());
            for (const Vec2& p : d.edge[k]) {
                Vec2 t;
                if (frame.PixelToTable(p, z, &t))
                    pts.push_back(t);
            }
            if (!FitLine(pts, &lines[k]))
                return false;
        }
        for (size_t k = 0; k < 4; ++k)
            if (!Intersect(lines[(k + 3) % 4], lines[k], &(*mm)[k])) // corner k = side k-1 x side k
                return false;
        return true;
    }

    // Detect in the sub-image @p img whose origin is (ox, oy) in the full image.
    void DetectIn(const cv::Mat& img, int ox, int oy, const CardConfig& cfg) {
        const double mx = static_cast<double>(std::max(img.cols, img.rows));
        params.minMarkerPerimeterRate = cfg.minPerimeterPx / mx;
        params.maxMarkerPerimeterRate = std::max(cfg.maxPerimeterPx / mx, params.minMarkerPerimeterRate * 2.0);
        detector.setDetectorParameters(params);
        corners.clear();
        ids.clear();
        detector.detectMarkers(img, corners, ids, rejected);
        for (size_t i = 0; i < ids.size(); ++i) {
            Det d;
            d.id = ids[i];
            for (size_t k = 0; k < 4; ++k)
                d.px[k] = {static_cast<double>(corners[i][k].x) + ox, static_cast<double>(corners[i][k].y) + oy};
            dets.push_back(d);
        }
    }

    // Corners onto the plane z; false if a ray misses.
    bool Solve(const std::array<Vec2, 4>& px, double z, std::array<Vec2, 4>* mm) const {
        for (size_t k = 0; k < 4; ++k)
            if (!frame.PixelToTable(px[k], z, &(*mm)[k]))
                return false;
        return true;
    }
};

CardChannel::CardChannel() = default;
CardChannel::~CardChannel() = default;

Result CardChannel::Create(const TableFrame& frame, const Catalog* catalog, CardConfig cfg,
                           std::unique_ptr<CardChannel>* out) {
    if (catalog == nullptr)
        return Result::Fail("card channel: a catalogue is required (glyph id -> type mapping)");
    if (cfg.fullFrameEvery < 1 || cfg.sizeTolerance <= 0.0 || cfg.sizeTolerance >= 1.0)
        return Result::Fail("card channel: invalid configuration (fullFrameEvery >= 1, 0 < sizeTolerance < 1)");
    // Dictionary: from the config or from the card types of the catalogue (all must agree).
    std::string dict = cfg.dictionary;
    size_t cardTypes = 0;
    for (const ObjectType& t : catalog->types()) {
        if (t.glyphIds.empty())
            continue;
        ++cardTypes;
        if (dict.empty())
            dict = t.glyphDictionary;
        else if (cfg.dictionary.empty() && t.glyphDictionary != dict)
            return Result::Fail("card channel: catalogue types use different glyph dictionaries ('" + dict + "' and '" +
                                t.glyphDictionary + "')");
    }
    if (cardTypes == 0)
        return Result::Fail("card channel: the catalogue has no glyph-bearing types");
    int cvDict = 0;
    if (!ParseDictionary(dict, &cvDict))
        return Result::Fail("card channel: unsupported glyph dictionary '" + dict + "' (expected aruco-NxN-COUNT)");
    cfg.dictionary = dict;

    auto ch = std::unique_ptr<CardChannel>(new CardChannel());
    ch->cfg_ = std::move(cfg);
    ch->impl_ = std::make_unique<Impl>();
    Impl& im = *ch->impl_;
    im.frame = frame;
    im.catalog = catalog;
    im.params = cv::aruco::DetectorParameters();
    im.params.adaptiveThreshConstant = ch->cfg_.threshConstant;
    im.params.adaptiveThreshWinSizeMin = ch->cfg_.threshWinMin;
    im.params.adaptiveThreshWinSizeMax = ch->cfg_.threshWinMax;
    im.params.adaptiveThreshWinSizeStep = ch->cfg_.threshWinStep;
    im.params.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX; // as tools/s1_analyze.py
    im.params.cornerRefinementWinSize = ch->cfg_.refineWinPx;
    im.params.relativeCornerRefinmentWinSize = ch->cfg_.refineRelWin;
    im.params.cornerRefinementMaxIterations = 40;
    im.params.cornerRefinementMinAccuracy = 0.02;
    const cv::aruco::Dictionary cvd = cv::aruco::getPredefinedDictionary(cvDict);
    im.cells = cvd.markerSize + 2;
    im.detector = cv::aruco::ArucoDetector(cvd, im.params);
    *out = std::move(ch);
    return Result::Ok();
}

void CardChannel::Reset() {
    impl_->counter = 0;
    impl_->seen.clear();
}

double CardChannel::SupportHeight(const DepthChannel& depth, double x, double y, double minHeightMm) {
    const std::vector<float>& hm = depth.heightMap();
    const int cols = depth.cols(), rows = depth.rows();
    if (hm.empty() || cols <= 0 || rows <= 0)
        return 0.0;
    const Vec2 o = depth.origin();
    const double cell = depth.cellMm();
    float v[9];
    int n = 0;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const int ix = static_cast<int>(std::floor((x + dx * 22.0 - o.x) / cell));
            const int iy = static_cast<int>(std::floor((y + dy * 22.0 - o.y) / cell));
            if (ix < 0 || iy < 0 || ix >= cols || iy >= rows)
                continue;
            const float h = hm[static_cast<size_t>(iy) * static_cast<size_t>(cols) + static_cast<size_t>(ix)];
            if (std::isfinite(h))
                v[n++] = h;
        }
    if (n < 5)
        return 0.0;
    std::nth_element(v, v + n / 2, v + n);
    const double med = v[n / 2];
    return med >= minHeightMm ? med : 0.0;
}

bool CardChannel::Process(const uint8_t* ir, int w, int h, const DepthChannel* depth, CardFrame* out) {
    out->cards.clear();
    out->cornerMarkers.clear();
    out->markersSeen = out->rejectedSize = out->rejectedUnknown = out->rejectedShape = out->rejectedDuplicate = 0;
    out->fullFrame = false;
    out->roiCount = 0;
    out->ms = 0.0;
    Impl& im = *impl_;
    if (w != im.frame.width() || h != im.frame.height())
        return false;
    const int64_t t0 = SteadyNowUs();
    cv::Mat img(h, w, CV_8UC1, const_cast<uint8_t*>(ir));
    const int64_t frameNo = im.counter++;
    im.dets.clear();
    out->fullFrame = (frameNo % cfg_.fullFrameEvery) == 0;
    if (out->fullFrame) {
        im.DetectIn(img, 0, 0, cfg_);
    } else {
        for (const auto& kv : im.seen) {
            const Seen& s = kv.second;
            const double m = cfg_.roiMarginPx + cfg_.roiMarginRel * std::max(s.x1 - s.x0, s.y1 - s.y0);
            const int x0 = std::max(0, static_cast<int>(std::floor(s.x0 - m))), y0 = std::max(0, static_cast<int>(std::floor(s.y0 - m)));
            const int x1 = std::min(w, static_cast<int>(std::ceil(s.x1 + m))), y1 = std::min(h, static_cast<int>(std::ceil(s.y1 + m)));
            if (x1 - x0 < 16 || y1 - y0 < 16)
                continue;
            ++out->roiCount;
            im.DetectIn(img(cv::Rect(x0, y0, x1 - x0, y1 - y0)), x0, y0, cfg_);
        }
    }
    out->markersSeen = static_cast<int>(im.dets.size());

    // ROI memory: every raw detection keeps its region alive.
    for (const Det& d : im.dets) {
        Seen s;
        s.x0 = s.y0 = 1e30;
        s.x1 = s.y1 = -1e30;
        for (const Vec2& p : d.px) {
            s.x0 = std::min(s.x0, p.x);
            s.y0 = std::min(s.y0, p.y);
            s.x1 = std::max(s.x1, p.x);
            s.y1 = std::max(s.y1, p.y);
        }
        s.lastFrame = frameNo;
        im.seen[d.id] = s;
    }
    for (auto it = im.seen.begin(); it != im.seen.end();)
        it = (frameNo - it->second.lastFrame > cfg_.roiMemoryFrames) ? im.seen.erase(it) : std::next(it);

    // Pose, size check and catalogue mapping.
    std::vector<int> done;
    for (Det& d : im.dets) {
        if (std::find(done.begin(), done.end(), d.id) != done.end()) {
            ++out->rejectedDuplicate;
            continue;
        }
        done.push_back(d.id);
        const bool corner = d.id >= cfg_.cornerMarkerIdMin && d.id <= cfg_.cornerMarkerIdMax;
        const GlyphEntry* g = corner ? nullptr : im.catalog->FindGlyph(d.id);
        const ObjectType* type = g != nullptr ? im.catalog->FindType(g->typeId) : nullptr;
        if (!corner && (g == nullptr || type == nullptr)) {
            ++out->rejectedUnknown;
            continue;
        }
        const double z0 = corner ? 0.0 : type->heightMm;
        if (cfg_.edgeRefine)
            im.CollectEdges(ir, w, h, &d);
        auto solve = [&](double z, std::array<Vec2, 4>* q) {
            return (d.hasEdges && im.FitQuad(d, z, q)) || im.Solve(d.px, z, q);
        };
        std::array<Vec2, 4> mm;
        if (!solve(z0, &mm)) {
            ++out->rejectedShape;
            continue;
        }
        auto centre = [&](const std::array<Vec2, 4>& q) {
            return Vec2{(q[0].x + q[1].x + q[2].x + q[3].x) / 4.0, (q[0].y + q[1].y + q[2].y + q[3].y) / 4.0};
        };
        Vec2 c = centre(mm);
        if (!corner && depth != nullptr) {
            // A card on a book: take the plane from the height map and solve again.
            const double sup = SupportHeight(*depth, c.x, c.y, cfg_.supportMinHeightMm);
            if (sup > 0.0) {
                std::array<Vec2, 4> mm2;
                if (solve(sup + type->heightMm, &mm2)) {
                    mm = mm2;
                    c = centre(mm);
                }
            }
        }
        double side[4], sum = 0.0, lo = 1e30, hi = 0.0;
        for (int k = 0; k < 4; ++k) {
            const Vec2 &a = mm[static_cast<size_t>(k)], &b = mm[static_cast<size_t>((k + 1) % 4)];
            side[k] = std::hypot(b.x - a.x, b.y - a.y);
            sum += side[k];
            lo = std::min(lo, side[k]);
            hi = std::max(hi, side[k]);
        }
        const double size = sum / 4.0;
        // Orientation: least-squares rotation of the nominal square (TL, TR, BR, BL) onto the measured
        // corners (uses all four sides, so a per-corner detector error averages out).
        static const double kNx[4] = {-1.0, 1.0, 1.0, -1.0}, kNy[4] = {1.0, 1.0, -1.0, -1.0};
        double sCross = 0.0, sDot = 0.0;
        for (size_t k = 0; k < 4; ++k) {
            const double mx = mm[k].x - c.x, my = mm[k].y - c.y;
            sCross += kNx[k] * my - kNy[k] * mx;
            sDot += kNx[k] * mx + kNy[k] * my;
        }
        double theta = std::atan2(sCross, sDot) * 180.0 / kPi;
        if (theta < 0.0)
            theta += 360.0;
        if (theta >= 360.0)
            theta -= 360.0;
        if (lo <= 0.0 || hi / lo > cfg_.maxSideRatio) {
            ++out->rejectedShape;
            continue;
        }
        if (corner) {
            MarkerPose m;
            m.id = d.id;
            m.px = d.px;
            m.mm = mm;
            m.center = c;
            m.thetaDeg = theta;
            m.sizeMm = size;
            out->cornerMarkers.push_back(m);
            continue;
        }
        const double expect = type->glyphSizeMm > 0.0 ? type->glyphSizeMm : cfg_.defaultGlyphMm;
        const double err = std::fabs(size / expect - 1.0);
        if (err > cfg_.sizeTolerance) {
            ++out->rejectedSize;
            continue;
        }
        ObjectCandidate oc;
        oc.cls = static_cast<pmt_class_t>(type->cls);
        oc.typeId = g->typeId;
        oc.instanceId = g->instance;
        oc.team = g->team;
        oc.x = c.x;
        oc.y = c.y;
        oc.thetaDeg = theta;
        oc.heightMm = type->heightMm;
        oc.longMm = hi;
        oc.shortMm = lo;
        oc.confidence = std::clamp(1.0 - 0.5 * err / cfg_.sizeTolerance, 0.5, 1.0);
        out->cards.push_back(std::move(oc));
    }
    std::sort(out->cards.begin(), out->cards.end(), [](const ObjectCandidate& a, const ObjectCandidate& b) {
        return a.typeId != b.typeId ? a.typeId < b.typeId : a.instanceId < b.instanceId;
    });
    out->ms = static_cast<double>(SteadyNowUs() - t0) / 1000.0;
    return true;
}

} // namespace pmt
