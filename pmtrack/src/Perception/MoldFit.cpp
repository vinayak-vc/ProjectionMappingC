/**
 * @file MoldFit.cpp
 * @brief Mold matcher: gate, NCC rotation sweep, 3-DOF ICP (M4-03). See MoldFit.h for the method.
 */
#include "PMTrack/Perception/MoldFit.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "PMTrack/Core/Log.h"

namespace pmt {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg2Rad = kPi / 180.0;
constexpr double kRad2Deg = 180.0 / kPi;
constexpr float kHistBinMm = 2.0f;
constexpr int kHistBins = 48;

struct ObsPoint {
    double x, y, z;
};

// Observed height values over the padded bounding box of one blob. Cells outside the blob's hull read 0
// (table), cells without data are NaN and skipped.
struct Patch {
    int cols = 0, rows = 0;
    double x0 = 0.0, y0 = 0.0; // table mm of the centre of cell (0, 0)
    double cell = 4.0;
    std::vector<float> v;
};

bool InsideHull(const std::vector<Vec2>& hull, double px, double py, double marginMm) {
    if (hull.size() < 3)
        return true;
    const size_t n = hull.size();
    for (size_t i = 0; i < n; ++i) {
        const Vec2& a = hull[i];
        const Vec2& b = hull[(i + 1) % n];
        const double ex = b.x - a.x, ey = b.y - a.y;
        const double len = std::sqrt(ex * ex + ey * ey);
        if (len < 1e-9)
            continue;
        const double cross = ex * (py - a.y) - ey * (px - a.x); // > 0: left of the edge (inside for CCW)
        if (cross / len < -marginMm)
            return false;
    }
    return true;
}

double SampleTemplate(const HeightTemplate& t, double mx, double my) {
    const double k = static_cast<double>(t.half());
    const double fx = mx / static_cast<double>(t.cellMm) + k;
    const double fy = my / static_cast<double>(t.cellMm) + k;
    const double flx = std::floor(fx), fly = std::floor(fy);
    const int ix = static_cast<int>(flx), iy = static_cast<int>(fly);
    const double wx = fx - flx, wy = fy - fly;
    const double a = static_cast<double>(t.At(ix, iy)), b = static_cast<double>(t.At(ix + 1, iy));
    const double c = static_cast<double>(t.At(ix, iy + 1)), d = static_cast<double>(t.At(ix + 1, iy + 1));
    return (a * (1 - wx) + b * wx) * (1 - wy) + (c * (1 - wx) + d * wx) * wy;
}

// Zero-mean NCC of the patch against the template placed with its origin at (tx, ty), rotated by theta.
double Ncc(const HeightTemplate& tpl, const Patch& p, double theta, double tx, double ty, double thr) {
    const double c = std::cos(theta), s = std::sin(theta);
    double n = 0, sO = 0, sT = 0, sOO = 0, sTT = 0, sOT = 0;
    for (int j = 0; j < p.rows; ++j) {
        const double py = p.y0 + static_cast<double>(j) * p.cell - ty;
        for (int i = 0; i < p.cols; ++i) {
            const float vf = p.v[static_cast<size_t>(j) * static_cast<size_t>(p.cols) + static_cast<size_t>(i)];
            if (std::isnan(vf))
                continue;
            const double px = p.x0 + static_cast<double>(i) * p.cell - tx;
            const double mx = c * px + s * py, my = -s * px + c * py;
            const double tv = SampleTemplate(tpl, mx, my);
            const double o = static_cast<double>(vf);
            if (o <= thr && tv <= thr)
                continue;
            n += 1;
            sO += o;
            sT += tv;
            sOO += o * o;
            sTT += tv * tv;
            sOT += o * tv;
        }
    }
    if (n < 20)
        return 0.0;
    const double mO = sO / n, mT = sT / n;
    const double varO = sOO / n - mO * mO, varT = sTT / n - mT * mT;
    if (varO < 1e-9 || varT < 1e-9)
        return 0.0;
    return (sOT / n - mO * mT) / std::sqrt(varO * varT);
}

struct IcpResult {
    double tx = 0, ty = 0, theta = 0, dz = 0, rms = 1e9, matched = 0.0;
    int iterations = 0;
    bool ok = false;
};

// Nearest template footprint cell (3D distance) for the observed point; false if none within the radius.
bool NearestTemplate(const HeightTemplate& tpl, double mx, double my, double z, int window, double radius,
                     double thr, double* tmx, double* tmy, double* th) {
    const double k = static_cast<double>(tpl.half());
    const int ci = static_cast<int>(std::lround(mx / static_cast<double>(tpl.cellMm) + k));
    const int cj = static_cast<int>(std::lround(my / static_cast<double>(tpl.cellMm) + k));
    double best = radius * radius;
    bool found = false;
    for (int jj = cj - window; jj <= cj + window; ++jj)
        for (int ii = ci - window; ii <= ci + window; ++ii) {
            const double h = static_cast<double>(tpl.At(ii, jj));
            if (h <= thr)
                continue;
            const double cx = (static_cast<double>(ii) - k) * static_cast<double>(tpl.cellMm);
            const double cy = (static_cast<double>(jj) - k) * static_cast<double>(tpl.cellMm);
            const double d2 = (cx - mx) * (cx - mx) + (cy - my) * (cy - my) + (z - h) * (z - h);
            if (d2 < best) {
                best = d2;
                *tmx = cx;
                *tmy = cy;
                *th = h;
                found = true;
            }
        }
    return found;
}

IcpResult Icp(const HeightTemplate& tpl, const std::vector<ObsPoint>& obs, double tx, double ty, double theta,
              const MoldConfig& cfg, bool fixedPose = false) {
    IcpResult r;
    r.tx = tx;
    r.ty = ty;
    r.theta = theta;
    const int window = std::min(4, static_cast<int>(std::ceil(cfg.icpPairRadiusMm / static_cast<double>(tpl.cellMm))));
    struct Pair {
        double mx, my, qx, qy, dz;
    };
    std::vector<Pair> pairs;
    pairs.reserve(obs.size());
    auto assign = [&](double ax, double ay, double ath, double adz) {
        pairs.clear();
        const double c = std::cos(ath), s = std::sin(ath);
        for (const ObsPoint& q : obs) {
            const double dx = q.x - ax, dy = q.y - ay;
            const double mx = c * dx + s * dy, my = -s * dx + c * dy;
            double tmx = 0, tmy = 0, th = 0;
            if (NearestTemplate(tpl, mx, my, q.z - adz, window, cfg.icpPairRadiusMm, cfg.footprintThresholdMm,
                                &tmx, &tmy, &th))
                pairs.push_back({tmx, tmy, q.x, q.y, q.z - th});
        }
    };
    for (int it = 0; it < cfg.icpMaxIterations; ++it) {
        assign(r.tx, r.ty, r.theta, r.dz);
        r.iterations = it + 1;
        if (pairs.size() < static_cast<size_t>(std::max(10, cfg.minPoints / 2)))
            return r; // not ok
        if (fixedPose) { // only the height offset is estimated; the residual is measured at the given pose
            double dzs = 0;
            for (const Pair& p : pairs)
                dzs += p.dz;
            r.dz = std::clamp(dzs / static_cast<double>(pairs.size()), -cfg.maxHeightBiasMm, cfg.maxHeightBiasMm);
            if (it >= 2)
                break;
            continue;
        }
        double mcx = 0, mcy = 0, qcx = 0, qcy = 0, dzs = 0;
        for (const Pair& p : pairs) {
            mcx += p.mx;
            mcy += p.my;
            qcx += p.qx;
            qcy += p.qy;
            dzs += p.dz;
        }
        const double n = static_cast<double>(pairs.size());
        mcx /= n;
        mcy /= n;
        qcx /= n;
        qcy /= n;
        double dot = 0, cross = 0;
        for (const Pair& p : pairs) {
            const double ax = p.mx - mcx, ay = p.my - mcy, bx = p.qx - qcx, by = p.qy - qcy;
            dot += ax * bx + ay * by;
            cross += ax * by - ay * bx;
        }
        const double nth = std::atan2(cross, dot);
        const double c = std::cos(nth), s = std::sin(nth);
        const double ntx = qcx - (c * mcx - s * mcy), nty = qcy - (s * mcx + c * mcy);
        const double ndz = std::clamp(dzs / n, -cfg.maxHeightBiasMm, cfg.maxHeightBiasMm);
        const double dth = std::fabs(std::remainder(nth - r.theta, 2.0 * kPi));
        const double dt = std::hypot(ntx - r.tx, nty - r.ty);
        r.tx = ntx;
        r.ty = nty;
        r.theta = nth;
        r.dz = ndz;
        if (dt < 0.01 && dth < 1e-4)
            break;
    }
    // Final residual at the converged pose.
    assign(r.tx, r.ty, r.theta, r.dz);
    if (pairs.empty())
        return r;
    double sq = 0;
    for (const Pair& p : pairs) {
        const double c = std::cos(r.theta), s = std::sin(r.theta);
        const double ex = c * p.mx - s * p.my + r.tx - p.qx, ey = s * p.mx + c * p.my + r.ty - p.qy;
        const double ez = p.dz - r.dz;
        sq += ex * ex + ey * ey + ez * ez;
    }
    r.rms = std::sqrt(sq / static_cast<double>(pairs.size()));
    r.matched = static_cast<double>(pairs.size()) / static_cast<double>(obs.size());
    r.ok = true;
    return r;
}

double FoldDeg(double deg, double period) {
    double d = std::fmod(deg, period);
    if (d < 0)
        d += period;
    if (d >= period)
        d = 0.0;
    return d;
}

} // namespace

// ---------------------------------------------------------------------------------------------
void MoldFitter::Prepare(Type* t, const MoldConfig& cfg) {
    double sx = 0, sy = 0;
    int n = 0;
    const int k = t->tpl.half();
    for (int j = 0; j < t->tpl.n; ++j)
        for (int i = 0; i < t->tpl.n; ++i)
            if (static_cast<double>(t->tpl.At(i, j)) > cfg.footprintThresholdMm) {
                sx += static_cast<double>(i - k) * static_cast<double>(t->tpl.cellMm);
                sy += static_cast<double>(j - k) * static_cast<double>(t->tpl.cellMm);
                ++n;
            }
    if (n > 0) {
        t->centroidX = sx / n;
        t->centroidY = sy / n;
    }
    t->hist = HeightHistogram(t->tpl, kHistBinMm, kHistBins);
}

std::unique_ptr<MoldFitter> MoldFitter::FromTemplates(std::vector<TypeInput> types, const MoldConfig& cfg) {
    std::unique_ptr<MoldFitter> f(new MoldFitter());
    f->cfg_ = cfg;
    for (TypeInput& in : types) {
        Type t;
        t.typeId = std::move(in.typeId);
        t.symmetry = (in.symmetry == 2 || in.symmetry == 4) ? in.symmetry : 1;
        t.tpl = std::move(in.tpl);
        Prepare(&t, cfg);
        f->types_.push_back(std::move(t));
    }
    return f;
}

Result MoldFitter::Create(const Catalog& catalog, const TemplateOptions& tplOpt, const MoldConfig& cfg,
                          std::unique_ptr<MoldFitter>* out, std::vector<std::string>* warnings) {
    std::vector<TypeInput> inputs;
    for (const ObjectType& t : catalog.types()) {
        if (t.cls != 2 || t.model.empty())
            continue;
        TypeInput in;
        in.typeId = t.typeId;
        in.symmetry = t.symmetry == "c2" ? 2 : (t.symmetry == "c4" ? 4 : 1);
        TemplateReport rep;
        Result r = LoadOrGenerateTemplate(t, tplOpt, &in.tpl, &rep);
        if (!r) {
            if (warnings)
                warnings->push_back("mold " + t.typeId + " skipped: " + r.message);
            continue;
        }
        if (warnings)
            for (const std::string& w : rep.warnings)
                warnings->push_back(t.typeId + ": " + w);
        inputs.push_back(std::move(in));
    }
    *out = FromTemplates(std::move(inputs), cfg);
    return Result::Ok();
}

bool MoldFitter::Match(const DepthBlob& blob, const HeightMapView& map, MoldMatch* out, std::string* why) const {
    auto decline = [&](const std::string& m) {
        if (why)
            *why = m;
        return false;
    };
    if (types_.empty())
        return decline("no mold templates");
    if (map.h == nullptr || map.cols <= 0 || map.rows <= 0 || !(map.cellMm > 0.0))
        return decline("no height map");

    // --- observed patch and footprint points ------------------------------------------------
    const double cell = map.cellMm;
    const int pad = 2;
    const int i0 = std::max(0, static_cast<int>(std::floor((blob.bboxMin.x - map.origin.x) / cell)) - pad);
    const int i1 = std::min(map.cols - 1, static_cast<int>(std::floor((blob.bboxMax.x - map.origin.x) / cell)) + pad);
    const int j0 = std::max(0, static_cast<int>(std::floor((blob.bboxMin.y - map.origin.y) / cell)) - pad);
    const int j1 = std::min(map.rows - 1, static_cast<int>(std::floor((blob.bboxMax.y - map.origin.y) / cell)) + pad);
    if (i1 < i0 || j1 < j0)
        return decline("blob outside the height map");
    Patch patch;
    patch.cols = i1 - i0 + 1;
    patch.rows = j1 - j0 + 1;
    patch.cell = cell;
    patch.x0 = map.Centre(i0, j0).x;
    patch.y0 = map.Centre(i0, j0).y;
    patch.v.assign(static_cast<size_t>(patch.cols) * static_cast<size_t>(patch.rows), 0.0f);
    std::vector<ObsPoint> obs;
    const double thr = cfg_.footprintThresholdMm;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            const float raw = map.h[static_cast<size_t>(j) * static_cast<size_t>(map.cols) + static_cast<size_t>(i)];
            float& dst = patch.v[static_cast<size_t>(j - j0) * static_cast<size_t>(patch.cols) + static_cast<size_t>(i - i0)];
            if (std::isnan(raw)) {
                dst = std::nanf("");
                continue;
            }
            const Vec2 c = map.Centre(i, j);
            if (!InsideHull(blob.hull, c.x, c.y, 0.5 * cell)) {
                dst = 0.0f; // another object or the table
                continue;
            }
            dst = std::max(0.0f, raw);
            if (static_cast<double>(dst) > thr)
                obs.push_back({c.x, c.y, static_cast<double>(dst)});
        }
    if (static_cast<int>(obs.size()) < cfg_.minPoints)
        return decline("too few footprint cells");
    double ocx = 0, ocy = 0, omax = 0;
    for (const ObsPoint& p : obs) {
        ocx += p.x;
        ocy += p.y;
        omax = std::max(omax, p.z);
    }
    ocx /= static_cast<double>(obs.size());
    ocy /= static_cast<double>(obs.size());
    const double obsArea = static_cast<double>(obs.size()) * cell * cell;
    std::vector<float> obsHist(static_cast<size_t>(kHistBins), 0.0f);
    for (const ObsPoint& p : obs)
        obsHist[static_cast<size_t>(std::min(kHistBins - 1, static_cast<int>(p.z / static_cast<double>(kHistBinMm))))] += 1.0f;
    for (float& v : obsHist)
        v /= static_cast<float>(obs.size());

    // --- per type ----------------------------------------------------------------------------
    MoldMatch best;
    best.score = -1.0;
    std::string lastWhy = "no mold type passed the gate";
    for (size_t ti = 0; ti < types_.size(); ++ti) {
        const Type& T = types_[ti];
        const double area = static_cast<double>(T.tpl.footprintAreaMm2);
        const double ratio = area > 0 ? obsArea / area : 0.0;
        if (ratio < cfg_.areaRatioMin || ratio > cfg_.areaRatioMax) {
            lastWhy = T.typeId + ": footprint area ratio " + std::to_string(ratio) + " outside gate";
            continue;
        }
        if (std::fabs(omax - static_cast<double>(T.tpl.maxHeightMm)) > cfg_.heightTolMm) {
            lastWhy = T.typeId + ": max height " + std::to_string(omax) + " outside gate";
            continue;
        }
        double cdf = 0, emd = 0;
        for (size_t b = 0; b < obsHist.size() && b < T.hist.size(); ++b) {
            cdf += static_cast<double>(obsHist[b]) - static_cast<double>(T.hist[b]);
            emd += std::fabs(cdf) * static_cast<double>(kHistBinMm);
        }
        if (emd > cfg_.histEmdMaxMm) {
            lastWhy = T.typeId + ": height distribution distance " + std::to_string(emd) + " mm outside gate";
            continue;
        }

        const double period = 360.0 / static_cast<double>(T.symmetry);
        const auto place = [&](double thetaRad, double* tx, double* ty) {
            const double c = std::cos(thetaRad), s = std::sin(thetaRad);
            *tx = ocx - (c * T.centroidX - s * T.centroidY);
            *ty = ocy - (s * T.centroidX + c * T.centroidY);
        };
        const auto nccAt = [&](double thetaDeg) {
            double tx = 0, ty = 0;
            place(thetaDeg * kDeg2Rad, &tx, &ty);
            return Ncc(T.tpl, patch, thetaDeg * kDeg2Rad, tx, ty, thr);
        };

        // Coarse sweep.
        const int steps = std::max(1, static_cast<int>(std::lround(period / cfg_.coarseStepDeg)));
        std::vector<double> coarse(static_cast<size_t>(steps));
        for (int k = 0; k < steps; ++k)
            coarse[static_cast<size_t>(k)] = nccAt(static_cast<double>(k) * cfg_.coarseStepDeg);
        std::vector<int> order(static_cast<size_t>(steps));
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return coarse[static_cast<size_t>(a)] > coarse[static_cast<size_t>(b)]; });
        std::vector<int> peaks;
        for (int idx : order) {
            bool distinct = true;
            for (int p : peaks) {
                const int d = std::abs(idx - p);
                if (std::min(d, steps - d) <= 3)
                    distinct = false;
            }
            if (distinct)
                peaks.push_back(idx);
            if (static_cast<int>(peaks.size()) >= cfg_.coarsePeaks)
                break;
        }

        for (int pk : peaks) {
            // Fine sweep around the coarse peak.
            const double centre = static_cast<double>(pk) * cfg_.coarseStepDeg;
            double bestDeg = centre, bestNcc = coarse[static_cast<size_t>(pk)];
            const int fineSteps = static_cast<int>(std::lround(cfg_.fineRangeDeg / cfg_.fineStepDeg));
            for (int f = -fineSteps; f <= fineSteps; ++f) {
                const double deg = centre + static_cast<double>(f) * cfg_.fineStepDeg;
                const double v = nccAt(deg);
                if (v > bestNcc) {
                    bestNcc = v;
                    bestDeg = deg;
                }
            }
            // The centroid anchor is only good to about a cell, which is a lot on steep walls: refine
            // (x, y, theta) on the NCC itself with a shrinking pattern search before the ICP.
            double tx = 0, ty = 0;
            place(bestDeg * kDeg2Rad, &tx, &ty);
            double th = bestDeg * kDeg2Rad;
            bestNcc = Ncc(T.tpl, patch, th, tx, ty, thr);
            const auto polish = [&](double* ptx, double* pty, double* pth, double cur, double stepT0, double stepA0Rad,
                                    double minStepT) {
                double stepT = stepT0, stepA = stepA0Rad;
                for (int round = 0; round < 80 && stepT > minStepT; ++round) {
                    const double cand[6][3] = {{*ptx + stepT, *pty, *pth}, {*ptx - stepT, *pty, *pth},
                                               {*ptx, *pty + stepT, *pth}, {*ptx, *pty - stepT, *pth},
                                               {*ptx, *pty, *pth + stepA}, {*ptx, *pty, *pth - stepA}};
                    int bi = -1;
                    double bv = cur + 1e-6;
                    for (int ci = 0; ci < 6; ++ci) {
                        const double v = Ncc(T.tpl, patch, cand[ci][2], cand[ci][0], cand[ci][1], thr);
                        if (v > bv) {
                            bv = v;
                            bi = ci;
                        }
                    }
                    if (bi >= 0) {
                        *ptx = cand[bi][0];
                        *pty = cand[bi][1];
                        *pth = cand[bi][2];
                        cur = bv;
                    } else {
                        stepT *= 0.5;
                        stepA *= 0.5;
                    }
                }
                return cur;
            };
            bestNcc = polish(&tx, &ty, &th, bestNcc, 3.0, 1.0 * kDeg2Rad, 0.2);
            if (bestNcc < cfg_.minNcc - 0.15) {
                lastWhy = T.typeId + ": best NCC " + std::to_string(bestNcc) + " too low";
                continue;
            }
            const IcpResult ic = Icp(T.tpl, obs, tx, ty, th, cfg_);
            if (!ic.ok) {
                lastWhy = T.typeId + ": ICP found too few pairs";
                continue;
            }
            // ICP snaps to the template's cell centres and is biased at the sub-cell level; the NCC works on
            // interpolated heights. Polish the final pose on the NCC (finer steps), then re-measure the
            // residual and the height offset at that pose.
            double ftx = ic.tx, fty = ic.ty, fth = ic.theta;
            const double nccF = polish(&ftx, &fty, &fth, Ncc(T.tpl, patch, fth, ftx, fty, thr), 1.0, 0.5 * kDeg2Rad, 0.05);
            const IcpResult ev = Icp(T.tpl, obs, ftx, fty, fth, cfg_, true);
            if (!ev.ok || nccF < cfg_.minNcc || ev.rms > cfg_.maxIcpRmsMm || ev.matched < cfg_.minMatchedFraction) {
                lastWhy = T.typeId + ": NCC " + std::to_string(nccF) + ", RMS " + std::to_string(ev.ok ? ev.rms : -1.0) +
                          " mm, matched " + std::to_string(ev.matched) + " rejected";
                continue;
            }
            const double score = nccF * (1.0 - 0.5 * ev.rms / cfg_.maxIcpRmsMm);
            if (score > best.score) {
                best.typeIndex = static_cast<int>(ti);
                best.typeId = T.typeId;
                best.x = ftx;
                best.y = fty;
                best.thetaDeg = FoldDeg(fth * kRad2Deg, period);
                best.ncc = nccF;
                best.nccCoarse = bestNcc;
                best.icpRmsMm = ev.rms;
                best.matchedFraction = ev.matched;
                best.heightBiasMm = ev.dz;
                best.icpIterations = ic.iterations;
                best.score = score;
            }
        }
    }
    if (best.typeIndex < 0)
        return decline(lastWhy);
    *out = best;
    return true;
}

bool MoldFitter::FitWithMap(const DepthBlob& blob, const HeightMapView& map, ObjectCandidate* out) const {
    MoldMatch m;
    if (!Match(blob, map, &m))
        return false;
    ObjectCandidate c;
    c.cls = PMT_CLASS_MOLD;
    c.typeId = m.typeId;
    c.instanceId = -1;
    c.team = -1;
    c.x = m.x;
    c.y = m.y;
    c.thetaDeg = m.thetaDeg;
    c.heightMm = static_cast<double>(types_[static_cast<size_t>(m.typeIndex)].tpl.maxHeightMm);
    c.longMm = blob.rectLongMm;
    c.shortMm = blob.rectShortMm;
    c.confidence = std::clamp(0.5 * m.ncc + 0.5 * (1.0 - m.icpRmsMm / cfg_.maxIcpRmsMm), 0.0, 1.0);
    c.blobId = blob.id;
    *out = std::move(c);
    return true;
}

} // namespace pmt
