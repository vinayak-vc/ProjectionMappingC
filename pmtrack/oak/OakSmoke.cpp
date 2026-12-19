// Hardware smoke test for the live OAK source (not a CTest). Close OAK Viewer / PMTrack first.
//   pmtrack_oak_smoke [seconds=10] [oak spec, e.g. oak:fps=30,exp=8000]
// Prints fps, depth coverage and device drops once a second; unplug/replug the camera to watch the
// watchdog and reconnect.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "PMTrack/Device/OakFrameSource.h"

int main(int argc, char** argv) {
    const int seconds = argc > 1 ? std::atoi(argv[1]) : 10;
    pmt::OakOptions opt;
    pmt::Result pr = pmt::OakOptions::Parse(argc > 2 ? argv[2] : "", &opt);
    if (!pr) {
        std::fprintf(stderr, "bad spec: %s\n", pr.message.c_str());
        return 2;
    }
    pmt::OakFrameSource src(opt);
    src.SetLinkListener([](bool lost) { std::printf(lost ? "LINK LOST\n" : "LINK RESTORED\n"); });
    pmt::Result r = src.Open();
    if (!r) {
        std::fprintf(stderr, "open failed: %s\n", r.message.c_str());
        return 1;
    }
    std::printf("%s\n", src.Describe().c_str());
    pmt::Frame f;
    f.Allocate(src.Width(), src.Height());
    const auto start = std::chrono::steady_clock::now();
    auto lastPrint = start;
    long frames = 0, valid = 0, total = 0;
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(seconds)) {
        if (!src.Read(f))
            break;
        ++frames;
        for (uint16_t d : f.depthMm) {
            ++total;
            if (d != 0)
                ++valid;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - lastPrint >= std::chrono::seconds(1)) {
            std::printf("fps %ld  depth valid %.1f%%  ir %s  drops %lld  reconnects %lld\n", frames,
                        total > 0 ? 100.0 * static_cast<double>(valid) / static_cast<double>(total) : 0.0,
                        f.hasIr ? "yes" : "no", static_cast<long long>(src.deviceDrops()),
                        static_cast<long long>(src.reconnects()));
            frames = valid = total = 0;
            lastPrint = now;
        }
    }
    src.Close();
    return 0;
}
