/**
 * @file main.cpp
 * @brief PMTrackService.exe entry point: CLI, signals, exit codes (see ServiceConfig.h).
 */
#include <csignal>
#include <cstdio>

#include "Service.h"

namespace {
pmt::service::Service* g_service = nullptr;
void OnSignal(int) {
    if (g_service != nullptr)
        g_service->RequestStop(); // a single atomic store: async-signal-safe
}
} // namespace

int main(int argc, char** argv) {
    using namespace pmt::service;
    ServiceOptions opt;
    std::string err;
    switch (ParseArgs(argc, argv, &opt, &err)) {
    case ParseOutcome::Help:
        std::fputs(UsageText().c_str(), stdout);
        return kExitOk;
    case ParseOutcome::Version:
        std::puts("PMTrackService (OSC protocol v1)");
        return kExitOk;
    case ParseOutcome::Error:
        std::fprintf(stderr, "PMTrackService: %s\n\n%s", err.c_str(), UsageText().c_str());
        return kExitUsage;
    case ParseOutcome::Run:
        break;
    }
    Service service(opt);
    g_service = &service;
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
#ifdef SIGBREAK
    std::signal(SIGBREAK, OnSignal); // Ctrl+Break / console close on Windows
#endif
    const int code = service.Run();
    g_service = nullptr;
    return code;
}
