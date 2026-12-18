/**
 * @file catalog_check.cpp
 * @brief pmtrack_catalog_check <dir>: validates an object catalogue (CI-friendly).
 *
 * Exit codes: 0 valid, 1 invalid (errors on stderr, one per line), 2 usage error.
 */
#include <cstdio>

#include "PMTrack/Catalog/Catalog.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: pmtrack_catalog_check <catalogue-dir>\n");
        return 2;
    }
    pmt::Catalog cat;
    const pmt::Result r = pmt::Catalog::LoadDir(argv[1], &cat);
    if (!r) {
        std::fprintf(stderr, "%s\n", r.message.c_str());
        std::fprintf(stderr, "catalogue INVALID: %s\n", argv[1]);
        return 1;
    }
    std::printf("catalogue OK: %zu types, %zu glyph ids (%s)\n", cat.types().size(),
                cat.glyphCount(), argv[1]);
    return 0;
}
