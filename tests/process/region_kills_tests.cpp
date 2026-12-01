// PERSIST_REGION_KILLS: the counts file's text and which counts a load puts back (runtime/modules/region_kills.h).
#include "../../runtime/modules/region_kills.h"
#include "../../runtime/modules/game_frame.h"
#include <cstdio>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

using Row = sacred::RegionKills::Row;

Row row(uint32_t index, uint32_t region, uint32_t total, uint32_t remaining, uint32_t announced) {
    Row r;
    r.row = index;
    r.region = region;
    r.total = total;
    r.remaining = remaining;
    r.announced = announced;
    return r;
}

bool same(const std::vector<Row>& a, const std::vector<Row>& b) {
    if (a.size() != b.size()) {
        return false;
    }

    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].row != b[i].row || a[i].region != b[i].region || a[i].total != b[i].total ||
            a[i].remaining != b[i].remaining || a[i].announced != b[i].announced) {
            return false;
        }
    }

    return true;
}
}

int main() {
    using sacred::RegionKills;
    const std::vector<Row> saved = {row(1, 1, 7500, 6123, 0), row(2, 2, 7500, 980, 1), row(7, 7, 3500, 3500, 0)};

    { // the text and back
        const std::string text = RegionKills::format(3, 123456, saved);
        check(text == "REGION_KILLS 1 3 123456 3\n1 1 7500 6123 0\n2 2 7500 980 1\n7 7 3500 3500 0\n", "format");
        uint32_t hero_class = 0, experience = 0;
        std::vector<Row> rows;
        check(RegionKills::parse(text, hero_class, experience, rows), "parse");
        check(hero_class == 3 && experience == 123456 && same(rows, saved), "parse gives back what was formatted");
    }

    { // what is not a counts file
        uint32_t hero_class = 0, experience = 0;
        std::vector<Row> rows = saved;
        check(!RegionKills::parse("", hero_class, experience, rows), "empty");
        check(!RegionKills::parse("TOWN_PORTAL 1 3 4 5 6 0\n", hero_class, experience, rows), "another file");
        check(!RegionKills::parse("REGION_KILLS 2 3 4 0\n", hero_class, experience, rows), "another version");
        check(!RegionKills::parse("REGION_KILLS 1 3 4 2\n1 1 7500 6123 0\n", hero_class, experience, rows),
              "fewer rows than announced");
        check(!RegionKills::parse("REGION_KILLS 1 3 4 1\n40 1 7500 6123 0\n", hero_class, experience, rows),
              "a row past the table");
        check(!RegionKills::parse("REGION_KILLS 1 3 4 1\n1 1 7500 6123 2\n", hero_class, experience, rows),
              "a flag that is not 0 or 1");
        check(same(rows, saved), "a refused file leaves the rows alone");
    }

    { // a load
        // The table as the game has it: the previous hero's counts, one region's total changed in Balance.
        const std::vector<Row> current = {row(1, 1, 7500, 10, 1), row(2, 2, 7500, 7000, 0), row(3, 3, 5500, 100, 1),
                                          row(7, 7, 1000, 1000, 0)};
        const std::vector<Row> loaded = RegionKills::restore(current, saved);
        const std::vector<Row> expected = {row(1, 1, 7500, 6123, 0), row(2, 2, 7500, 980, 1), row(3, 3, 5500, 5500, 0),
                                           row(7, 7, 1000, 1000, 0)};
        check(same(loaded, expected), "kept rows come back, the others start over");
        const std::vector<Row> fresh = RegionKills::restore(current, {});
        const std::vector<Row> full = {row(1, 1, 7500, 7500, 0), row(2, 2, 7500, 7500, 0), row(3, 3, 5500, 5500, 0),
                                       row(7, 7, 1000, 1000, 0)};
        check(same(fresh, full), "no file: every region starts over");
        const std::vector<Row> moved = RegionKills::restore({row(1, 4, 7500, 7500, 0)}, saved);
        check(same(moved, {row(1, 4, 7500, 7500, 0)}), "another region in the row starts over");
        const std::vector<Row> above = RegionKills::restore({row(1, 1, 7500, 0, 0)}, {row(1, 1, 7500, 9000, 0)});
        check(same(above, {row(1, 1, 7500, 7500, 0)}), "a count above the total is the total");
    }

    { // the save files the counts go with
        check(sacred::save_slot("/p/SAVE/GAME07.PAK") == "GAME07", "a save");
        check(sacred::save_slot("/p/save/game07.pak") == "GAME07", "a save, lower case");
        check(sacred::save_slot("/p/SAVE/HERO00.PAX").empty(), "not a save game");
        check(sacred::save_slot("/p/BIN/GAME07.PAK").empty(), "not in SAVE");
    }

    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }

    std::printf("region kills: ok\n");
    return 0;
}
