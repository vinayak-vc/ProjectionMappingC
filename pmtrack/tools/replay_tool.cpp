/**
 * @file replay_tool.cpp
 * @brief pmtrack_replay <session> [options]: replays a recorded session through the full tracker and
 *        reports what the perception produced (manual / smoke tool, not part of the SDK).
 *
 * Options:
 *   --rig <rig.json>      rig profile to use. Without it the table plane is fitted to the session's own
 *                         depth (RANSAC) and a profile is generated from the session's CAM_B calibration,
 *                         written to <out>/rig_fitted.json (a desk scene is not a table: the result
 *                         shows what the depth path sees, not calibrated positions).
 *   --catalog <dir>       object catalogue (book size/height ranges).
 *   --max <n>             stop after n frames (default: whole session).
 *   --every <n>           with --out: dump every n-th frame (default 100)
 *   --out <dir>           write debug images (PNG: depth, height map, IR) of every 100th frame plus the
 *                         generated rig (default: none).
 *   --budget-ms <x>       fail (exit 3) if the median depth-channel time exceeds x (default 8).
 *   --record <dir>        also re-record the replayed frames (exercises the recorder).
 *
 * Exit codes: 0 ok, 1 usage/IO error, 2 no frames processed, 3 over budget.
 */
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <random>
#include <thread>

#include "PMTrack/Pipeline/ReplayFrameSource.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "PMTrack/Record/Session.h"

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

struct Args {
    std::string session, rig, catalog, out, record;
    long maxFrames = -1, every = 100;
    double budgetMs = 8.0;
};

bool Parse(int argc, char** argv, Args* a) {
    if (argc < 2)
        return false;
    a->session = argv[1];
    for (int i = 2; i < argc; ++i) {
        const std::string k = argv[i];
        auto next = [&](std::string* v) { return i + 1 < argc && (*v = argv[++i], true); };
        std::string v;
        if (k == "--rig" && next(&a->rig)) {
        } else if (k == "--catalog" && next(&a->catalog)) {
        } else if (k == "--out" && next(&a->out)) {
        } else if (k == "--record" && next(&a->record)) {
        } else if (k == "--max" && next(&v)) {
            a->maxFrames = std::atol(v.c_str());
        } else if (k == "--every" && next(&v)) {
            a->every = std::max(1L, std::atol(v.c_str()));
        } else if (k == "--budget-ms" && next(&v)) {
            a->budgetMs = std::atof(v.c_str());
        } else {
            return false;
        }
    }
    return true;
}

// Fit the dominant plane of the session's depth (median of a few frames, RANSAC) and write a rig
// profile whose table frame sits on it (origin under the camera, +Z up, +X along the camera's x axis).
bool FitRig(pmt::SessionReader& r, const std::string& path, std::string* why) {
    pmt::SessionCamera cam;
    if (!r.Camera("CAM_B", &cam)) {
        *why = "session has no CAM_B calibration";
        return false;
    }
    const int ds = r.FindFormat(pmt::PixelFormat::DepthU16Mm);
    if (ds < 0 || r.records(ds).size() < 5) {
        *why = "session has no depth stream (or fewer than 5 frames)";
        return false;
    }
    const pmt::SessionStream& st = r.streams()[static_cast<size_t>(ds)];
    const size_t n = r.records(ds).size();
    std::vector<std::vector<uint8_t>> raw(5);
    for (size_t k = 0; k < 5; ++k) {
        pmt::Result res = r.ReadFrame(ds, n * (k + 1) / 7, &raw[k], nullptr);
        if (!res) {
            *why = res.message;
            return false;
        }
    }
    struct P {
        double x, y, z;
    };
    std::vector<P> pts;
    const int step = 12;
    for (int y = 0; y < st.height; y += step) {
        for (int x = 0; x < st.width; x += step) {
            std::vector<uint16_t> v;
            for (auto& f : raw) {
                const uint16_t d = reinterpret_cast<const uint16_t*>(f.data())[static_cast<size_t>(y) * st.width + x];
                if (d >= 150 && d <= 6000)
                    v.push_back(d);
            }
            if (v.size() < 3)
                continue;
            std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size() / 2), v.end());
            const double z = v[v.size() / 2];
            pmt::Vec2 u;
            if (!cam.lens.Undistort({double(x), double(y)}, &u))
                continue;
            pts.push_back({u.x * z, u.y * z, z});
        }
    }
    if (pts.size() < 200) {
        *why = "not enough valid depth to fit a plane";
        return false;
    }
    std::mt19937 rng(1234);
    double bestN[3] = {0, 0, 1}, bestC = 0;
    size_t bestCount = 0;
    for (int it = 0; it < 400; ++it) {
        const P &a = pts[rng() % pts.size()], &b = pts[rng() % pts.size()], &c = pts[rng() % pts.size()];
        double nx = (b.y - a.y) * (c.z - a.z) - (b.z - a.z) * (c.y - a.y);
        double ny = (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z);
        double nz = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len < 1e-6)
            continue;
        nx /= len;
        ny /= len;
        nz /= len;
        const double cc = -(nx * a.x + ny * a.y + nz * a.z);
        size_t cnt = 0;
        for (const P& p : pts)
            cnt += std::fabs(nx * p.x + ny * p.y + nz * p.z + cc) < 8.0;
        if (cnt > bestCount) {
            bestCount = cnt;
            bestN[0] = nx;
            bestN[1] = ny;
            bestN[2] = nz;
            bestC = cc;
        }
    }
    // Refine on the inliers (PCA).
    std::vector<P> in;
    for (const P& p : pts)
        if (std::fabs(bestN[0] * p.x + bestN[1] * p.y + bestN[2] * p.z + bestC) < 8.0)
            in.push_back(p);
    cv::Mat m(static_cast<int>(in.size()), 3, CV_64F);
    for (size_t i = 0; i < in.size(); ++i) {
        m.at<double>(static_cast<int>(i), 0) = in[i].x;
        m.at<double>(static_cast<int>(i), 1) = in[i].y;
        m.at<double>(static_cast<int>(i), 2) = in[i].z;
    }
    cv::PCA pca(m, cv::noArray(), cv::PCA::DATA_AS_ROW);
    double nv[3] = {pca.eigenvectors.at<double>(2, 0), pca.eigenvectors.at<double>(2, 1), pca.eigenvectors.at<double>(2, 2)};
    double c0 = -(nv[0] * pca.mean.at<double>(0, 0) + nv[1] * pca.mean.at<double>(0, 1) + nv[2] * pca.mean.at<double>(0, 2));
    if (c0 < 0) { // orient the normal toward the camera (camera origin has positive height)
        for (double& v : nv)
            v = -v;
        c0 = -c0;
    }
    double rms = 0;
    for (const P& p : in) {
        const double d = nv[0] * p.x + nv[1] * p.y + nv[2] * p.z + c0;
        rms += d * d;
    }
    rms = std::sqrt(rms / static_cast<double>(in.size()));
    // Table frame: ez = normal, ex = camera x projected on the plane, ey = ez x ex, origin = foot of the camera.
    double ex[3] = {1 - nv[0] * nv[0], -nv[0] * nv[1], -nv[0] * nv[2]};
    const double el = std::sqrt(ex[0] * ex[0] + ex[1] * ex[1] + ex[2] * ex[2]);
    for (double& v : ex)
        v /= el;
    const double ey[3] = {nv[1] * ex[2] - nv[2] * ex[1], nv[2] * ex[0] - nv[0] * ex[2], nv[0] * ex[1] - nv[1] * ex[0]};
    const double O[3] = {-c0 * nv[0], -c0 * nv[1], -c0 * nv[2]};
    // Extent of the inliers in table coordinates (5..95 percentile, shrunk 10%).
    std::vector<double> tx, ty;
    for (const P& p : in) {
        const double q[3] = {p.x - O[0], p.y - O[1], p.z - O[2]};
        tx.push_back(q[0] * ex[0] + q[1] * ex[1] + q[2] * ex[2]);
        ty.push_back(q[0] * ey[0] + q[1] * ey[1] + q[2] * ey[2]);
    }
    auto pct = [](std::vector<double> v, double f) {
        std::sort(v.begin(), v.end());
        return v[static_cast<size_t>(f * static_cast<double>(v.size() - 1))];
    };
    // Limit to the size of a pool table so the grid (and the timing) matches the real use case.
    const double x0 = std::clamp(pct(tx, 0.05) * 0.9, -1107.0, 0.0), x1 = std::clamp(pct(tx, 0.95) * 0.9, 0.0, 1107.0),
                 y0 = std::clamp(pct(ty, 0.05) * 0.9, -549.0, 0.0), y1 = std::clamp(pct(ty, 0.95) * 0.9, 0.0, 549.0);
    if (in.size() * 5 < pts.size())
        std::printf("WARNING: no dominant plane (only %.0f%% inliers); the scene is not a table, heights are arbitrary\n",
                    100.0 * static_cast<double>(in.size()) / static_cast<double>(pts.size()));
    std::printf("plane fit: %zu/%zu inliers, rms %.2f mm, camera height %.0f mm, tilt %.1f deg, area x[%.0f,%.0f] y[%.0f,%.0f]\n",
                in.size(), pts.size(), rms, c0, std::acos(std::clamp(nv[2], -1.0, 1.0)) * 180.0 / 3.14159265358979, x0, x1, y0, y1);
    char buf[4096];
    std::string dist;
    // The tilted-sensor terms (tauX, tauY: indices 12, 13) are not modelled by pmt::Lens: dropped (the
    // factory values are ~0.005, a sub-pixel effect).
    for (int i = 0; i < 14; ++i)
        dist += (i ? "," : "") + std::to_string(i >= 12 ? 0.0 : cam.lens.coeff(i));
    std::snprintf(buf, sizeof buf,
                  R"({"schema":"pmartgen.rig/1","rigId":"fitted-from-session","createdUtc":"2026-01-01T00:00:00Z","synthetic":true,
"notes":"generated by pmtrack_replay from the session's own depth plane","table":{"playSurfaceMm":[%.0f,%.0f]},
"cameras":{"CAM_B":{"sensor":"OV9282","size":[%d,%d],"K":[[%.6f,0,%.6f],[0,%.6f,%.6f],[0,0,1]],
"model":"opencv-rational-14","dist":[%s],
"T_cam_table":[[%.9f,%.9f,%.9f,%.6f],[%.9f,%.9f,%.9f,%.6f],[%.9f,%.9f,%.9f,%.6f],[0,0,0,1]]}},
"projectors":[{"id":"P1","model":"none","size":[1920,1080],"K":[[901,0,960],[0,901,1123.2],[0,0,1]],"dist":[0,0],
"T_proj_table":[[1,0,0,0],[0,-1,0,0],[0,0,-1,1350],[0,0,0,1]]}],"playArea":[[%.1f,%.1f],[%.1f,%.1f],[%.1f,%.1f],[%.1f,%.1f]]})",
                  x1 - x0, y1 - y0, cam.width, cam.height, cam.lens.fx(), cam.lens.cx(), cam.lens.fy(), cam.lens.cy(),
                  dist.c_str(), ex[0], ey[0], nv[0], O[0], ex[1], ey[1], nv[1], O[1], ex[2], ey[2], nv[2], O[2],
                  x0, y0, x1, y0, x1, y1, x0, y1);
    std::ofstream o(path);
    o << buf;
    return static_cast<bool>(o);
}

void WritePng(const fs::path& p, const std::vector<uint8_t>& px, int w, int h) {
    if (w <= 0 || h <= 0 || px.size() < static_cast<size_t>(w) * static_cast<size_t>(h))
        return;
    cv::imwrite(p.string(), cv::Mat(h, w, CV_8U, const_cast<uint8_t*>(px.data())));
}

} // namespace

int main(int argc, char** argv) {
    Args a;
    if (!Parse(argc, argv, &a)) {
        std::fprintf(stderr,
                     "usage: pmtrack_replay <session> [--rig rig.json] [--catalog dir] [--max n] [--out dir] [--every n] [--budget-ms x] [--record dir]\n");
        return 1;
    }
    if (!a.out.empty())
        fs::create_directories(a.out);
    pmt::SessionReader probe;
    pmt::Result r = probe.Open(a.session);
    if (!r) {
        std::fprintf(stderr, "%s\n", r.message.c_str());
        return 1;
    }
    std::printf("session %s: status %s, %zu streams, dropped rows %d\n", a.session.c_str(), probe.status().c_str(),
                probe.streams().size(), probe.droppedRows());
    for (size_t i = 0; i < probe.streams().size(); ++i)
        std::printf("  %-10s %dx%d %s %zu frames\n", probe.streams()[i].name.c_str(), probe.streams()[i].width,
                    probe.streams()[i].height, pmt::PixelFormatName(probe.streams()[i].format),
                    probe.records(static_cast<int>(i)).size());
    if (a.rig.empty()) {
        a.rig = (a.out.empty() ? fs::temp_directory_path() : fs::path(a.out)).string() + "/rig_fitted.json";
        std::string why;
        if (!FitRig(probe, a.rig, &why)) {
            std::fprintf(stderr, "cannot fit a rig: %s\n", why.c_str());
            return 1;
        }
    }

    pmt_config_t cfg{}; // all strings empty, OSC disabled
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s?fast", a.session.c_str());
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", a.rig.c_str());
    if (!a.catalog.empty())
        std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s", a.catalog.c_str());
    pmt::TrackerCore core(cfg);
    pmt_status_t st = PMT_OK;
    r = core.Init(&st);
    if (!r) {
        std::fprintf(stderr, "init: %s\n", r.message.c_str());
        return 1;
    }
    std::vector<double> depthMs, projMs, filtMs, blobMs;
    std::vector<int> blobCounts, zoneCounts, objectCounts;
    long frames = 0, framesWithObjects = 0, maxObjects = 0;
    long dumped = 0;
    core.SetSnapshotObserver([&](int64_t, int64_t, const pmt_object_t*, int32_t n) {
        ++frames;
        const auto s = core.LastPerception();
        if (s.valid) {
            depthMs.push_back(s.depthMs);
            projMs.push_back(s.projectMs);
            filtMs.push_back(s.filterMs);
            blobMs.push_back(s.blobMs);
            blobCounts.push_back(s.blobCount);
            zoneCounts.push_back(static_cast<int>(s.zones.size()));
        }
        objectCounts.push_back(n);
        framesWithObjects += n > 0;
        maxObjects = std::max<long>(maxObjects, n);
        if (!a.out.empty() && frames % a.every == 1 % a.every) {
            for (int which : {PMT_IMAGE_DEPTH, PMT_IMAGE_HEIGHT, PMT_IMAGE_IR}) {
                int w = 0, h = 0;
                std::string msg;
                if (core.CopyDebugImage(which, nullptr, 0, &w, &h, &msg) == PMT_OK && w > 0) {
                    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h));
                    if (core.CopyDebugImage(which, buf.data(), buf.size(), &w, &h, &msg) == PMT_OK) {
                        const char* nm = which == PMT_IMAGE_DEPTH ? "depth" : which == PMT_IMAGE_HEIGHT ? "height" : "ir";
                        char name[64];
                        std::snprintf(name, sizeof name, "%s_%05ld.png", nm, frames);
                        WritePng(fs::path(a.out) / name, buf, w, h);
                    }
                }
            }
            ++dumped;
        }
    });
    r = core.Start(&st);
    if (!r) {
        std::fprintf(stderr, "start: %s\n", r.message.c_str());
        return 1;
    }
    if (!a.record.empty()) {
        r = core.StartRecording(a.record, &st);
        if (!r)
            std::fprintf(stderr, "record: %s\n", r.message.c_str());
    }
    const auto t0 = std::chrono::steady_clock::now();
    while (core.Stats().deviceState != 2) {
        if (a.maxFrames > 0 && frames >= a.maxFrames)
            break;
        std::this_thread::sleep_for(20ms);
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const pmt::StatsReport rep = core.Stats();
    core.Stop();
    (void)core.StopRecording(&st);

    std::printf("frames processed: %ld in %.1f s (%.1f fps), dropped %d\n", frames, secs, static_cast<double>(frames) / secs,
                rep.droppedFrames);
    std::printf("perception time per frame: p50 %.2f ms, p95 %.2f ms\n", rep.perceptionP50Ms, rep.perceptionP95Ms);
    if (frames == 0)
        return 2;
    if (depthMs.empty()) {
        std::printf("depth path did not run (frame size does not match the rig camera?)\n");
        return 2;
    }
    std::sort(depthMs.begin(), depthMs.end());
    const double med = depthMs[depthMs.size() / 2], p95 = depthMs[depthMs.size() * 95 / 100];
    auto avg = [](const std::vector<int>& v) { return std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size()); };
    std::printf("depth channel: median %.2f ms, p95 %.2f ms, max %.2f ms\n", med, p95, depthMs.back());
    auto mean = [](const std::vector<double>& v) { return std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size()); };
    std::printf("  mean split: project %.2f ms, filter %.2f ms, blobs %.2f ms\n", mean(projMs), mean(filtMs), mean(blobMs));
    std::printf("blobs per frame: mean %.1f; occlusion zones per frame: mean %.2f; frames with objects: %ld/%ld (max %ld at once)\n",
                avg(blobCounts), avg(zoneCounts), framesWithObjects, frames, maxObjects);
    if (!a.out.empty())
        std::printf("wrote %ld debug image sets to %s\n", dumped, a.out.c_str());
    if (med > a.budgetMs) {
        std::printf("OVER BUDGET: median depth channel %.2f ms > %.2f ms\n", med, a.budgetMs);
        return 3;
    }
    return 0;
}
