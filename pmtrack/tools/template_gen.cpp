/**
 * @file template_gen.cpp
 * @brief pmtrack_template_gen <catalogue-dir> [--cell <mm>] [--ground] [--force] [--check]
 *
 * Generates (or refreshes) the height-map template `template_<cell>mm.bin` of every mold type that has
 * a model in the catalogue (M4-02). Molds without a model (drafts) are skipped with a note.
 *   --cell <mm>  template cell size, 1..20 (default 4)
 *   --ground     shift models whose base is not on z = 0 instead of rejecting them
 *   --force      regenerate even if the cached template is current
 *   --check      write nothing; fail if any template is missing or stale (CI)
 * Exit codes: 0 ok, 1 a type failed or (with --check) is stale, 2 usage error, 3 catalogue invalid.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Catalog/MoldTemplate.h"

int main(int argc, char** argv) {
    std::string dir;
    pmt::TemplateOptions opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--cell" && i + 1 < argc) {
            char* end = nullptr;
            const double v = std::strtod(argv[++i], &end);
            if (end == argv[i] || *end != '\0' || !(v >= 1.0 && v <= 20.0)) {
                std::fprintf(stderr, "--cell expects a number within 1..20\n");
                return 2;
            }
            opt.cellMm = static_cast<float>(v);
        } else if (a == "--ground") {
            opt.ground = true;
        } else if (a == "--force") {
            opt.force = true;
        } else if (a == "--check") {
            opt.checkOnly = true;
        } else if (!a.empty() && a[0] != '-' && dir.empty()) {
            dir = a;
        } else {
            std::fprintf(stderr, "usage: pmtrack_template_gen <catalogue-dir> [--cell <mm>] [--ground] [--force] [--check]\n");
            return 2;
        }
    }
    if (dir.empty() || (opt.force && opt.checkOnly)) {
        std::fprintf(stderr, "usage: pmtrack_template_gen <catalogue-dir> [--cell <mm>] [--ground] [--force] [--check]\n");
        return 2;
    }
    pmt::Catalog cat;
    const pmt::Result lr = pmt::Catalog::LoadDir(dir, &cat);
    if (!lr) {
        std::fprintf(stderr, "%s\n", lr.message.c_str());
        return 3;
    }
    int failed = 0, done = 0, skipped = 0;
    for (const pmt::ObjectType& t : cat.types()) {
        if (t.cls != 2)
            continue;
        if (t.model.empty()) {
            std::printf("skip  %s (no model yet)\n", t.typeId.c_str());
            ++skipped;
            continue;
        }
        pmt::HeightTemplate tpl;
        pmt::TemplateReport rep;
        const pmt::Result r = pmt::LoadOrGenerateTemplate(t, opt, &tpl, &rep);
        if (!r) {
            std::fprintf(stderr, "FAIL  %s\n", r.message.c_str());
            ++failed;
            continue;
        }
        std::printf("%s %s: %dx%d cells of %g mm, max %.1f mm, footprint %.0f mm2 (%s)\n", rep.regenerated ? "wrote" : "ok   ",
                    t.typeId.c_str(), tpl.n, tpl.n, static_cast<double>(tpl.cellMm), static_cast<double>(tpl.maxHeightMm),
                    static_cast<double>(tpl.footprintAreaMm2), rep.path.c_str());
        for (const std::string& w : rep.warnings)
            std::printf("warn  %s: %s\n", t.typeId.c_str(), w.c_str());
        ++done;
    }
    std::printf("%d template(s) ok, %d skipped, %d failed\n", done, skipped, failed);
    return failed == 0 ? 0 : 1;
}
