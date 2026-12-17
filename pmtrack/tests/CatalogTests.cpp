// Object catalogue loader (card M2-08 / BT-31).
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Catalog/Catalog.h"

namespace {
const std::string kData = PMTRACK_TEST_DATA_DIR;
} // namespace

TEST(PMTrackCatalog, LoadsV1Catalogue) {
    pmt::Catalog cat;
    const pmt::Result r = pmt::Catalog::LoadDir(kData + "/catalog_v1", &cat);
    ASSERT_TRUE(r.ok) << r.message;
    EXPECT_EQ(cat.types().size(), 7u);
    EXPECT_EQ(cat.glyphCount(), 19u);
    ASSERT_NE(cat.FindType("card.fuel"), nullptr);
    EXPECT_EQ(cat.FindType("book.generic")->cls, 1);
    EXPECT_EQ(cat.FindType("mold.island01")->cls, 2);
    EXPECT_EQ(cat.FindType("nope.nope"), nullptr);
}

TEST(PMTrackCatalog, GlyphMapResolvesTypeTeamInstance) {
    pmt::Catalog cat;
    ASSERT_TRUE(pmt::Catalog::LoadDir(kData + "/catalog_v1", &cat).ok);
    const pmt::GlyphEntry* g = cat.FindGlyph(27);
    ASSERT_NE(g, nullptr);
    EXPECT_EQ(g->typeId, "card.fuel");
    EXPECT_EQ(g->instance, 2);
    EXPECT_EQ(g->team, -1);
    const pmt::GlyphEntry* heal1 = cat.FindGlyph(36);
    ASSERT_NE(heal1, nullptr);
    EXPECT_EQ(heal1->typeId, "card.heal");
    EXPECT_EQ(heal1->team, 1);
    EXPECT_EQ(cat.FindGlyph(999), nullptr);
}

TEST(PMTrackCatalog, MissingFieldNamesFileAndField) {
    pmt::Catalog cat;
    const pmt::Result r = pmt::Catalog::LoadDir(kData + "/catalog_bad_missing_field", &cat);
    ASSERT_FALSE(r.ok);
    EXPECT_NE(r.message.find("card.ammo/object.json"), std::string::npos) << r.message;
    EXPECT_NE(r.message.find("symmetry"), std::string::npos) << r.message;
    EXPECT_NE(r.message.find("required"), std::string::npos) << r.message;
}

TEST(PMTrackCatalog, DuplicateGlyphIdAcrossTypesRejected) {
    pmt::Catalog cat;
    const pmt::Result r = pmt::Catalog::LoadDir(kData + "/catalog_bad_duplicate_glyph", &cat);
    ASSERT_FALSE(r.ok);
    EXPECT_NE(r.message.find("glyph.ids.25"), std::string::npos) << r.message;
    EXPECT_NE(r.message.find("duplicate glyph id"), std::string::npos) << r.message;
}

TEST(PMTrackCatalog, BadSchemaStringRejected) {
    pmt::Catalog cat;
    const pmt::Result r = pmt::Catalog::LoadDir(kData + "/catalog_bad_schema", &cat);
    ASSERT_FALSE(r.ok);
    EXPECT_NE(r.message.find("schema"), std::string::npos) << r.message;
    EXPECT_NE(r.message.find("pmartgen.object/1"), std::string::npos) << r.message;
}

TEST(PMTrackCatalog, FieldLevelChecks) {
    pmt::ObjectType t;
    const std::string good =
        R"({"schema":"pmartgen.object/1","typeId":"card.x","class":"card","displayName":"X","sizeMm":[10,10],"heightMm":1,"outline":[[0,0],[1,0],[1,1]],"symmetry":"none"})";
    ASSERT_TRUE(pmt::Catalog::ParseType(good, "t.json", &t).ok);

    auto expectField = [&](const std::string& from, const std::string& to,
                           const std::string& field) {
        std::string s = good;
        const size_t p = s.find(from);
        ASSERT_NE(p, std::string::npos);
        s.replace(p, from.size(), to);
        const pmt::Result r = pmt::Catalog::ParseType(s, "t.json", &t);
        EXPECT_FALSE(r.ok) << to;
        EXPECT_NE(r.message.find("t.json: " + field), std::string::npos) << r.message;
    };
    expectField("\"card.x\"", "\"Card.X\"", "typeId");
    expectField("\"card.x\"", "\"cardx\"", "typeId");
    expectField("\"card\"", "\"tile\"", "class");
    expectField("[10,10]", "[10,0]", "sizeMm[1]");
    expectField("\"heightMm\":1", "\"heightMm\":-1", "heightMm");
    expectField("[[0,0],[1,0],[1,1]]", "[[0,0],[1,0]]", "outline");
    expectField("\"none\"", "\"c3\"", "symmetry");

    const pmt::Result glyph = pmt::Catalog::ParseType(
        R"({"schema":"pmartgen.object/1","typeId":"card.x","class":"card","displayName":"X","sizeMm":[10,10],"heightMm":1,"outline":[[0,0],[1,0],[1,1]],"symmetry":"none","glyph":{"dictionary":"d","ids":{"7":{"team":9}}}})",
        "g.json", &t);
    ASSERT_FALSE(glyph.ok);
    EXPECT_NE(glyph.message.find("glyph.ids.7.team"), std::string::npos) << glyph.message;

    const pmt::Result notJson = pmt::Catalog::ParseType("{", "n.json", &t);
    EXPECT_FALSE(notJson.ok);
    EXPECT_NE(notJson.message.find("invalid JSON"), std::string::npos);
}

TEST(PMTrackCatalog, MissingOrEmptyDirectory) {
    pmt::Catalog cat;
    EXPECT_FALSE(pmt::Catalog::LoadDir(kData + "/no_such_dir", &cat).ok);
    const auto empty = std::filesystem::temp_directory_path() / "pmtrack_empty_catalog";
    std::filesystem::create_directories(empty);
    const pmt::Result r = pmt::Catalog::LoadDir(empty.string(), &cat);
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.message.find("no <type>/object.json"), std::string::npos);
    std::filesystem::remove_all(empty);
}

TEST(PMTrackCatalogWiring, CreateLoadsCatalogueAndRejectsBad) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s",
                  (kData + "/catalog_v1").c_str());
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr) << pmt_get_last_error();
    pmt_tracker_destroy(t);

    std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s",
                  (kData + "/catalog_bad_duplicate_glyph").c_str());
    EXPECT_EQ(pmt_tracker_create(&cfg), nullptr);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "duplicate glyph id"), nullptr);
}
