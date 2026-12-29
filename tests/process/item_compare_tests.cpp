// ITEM_COMPARE: what differs between two tooltips and how it is written (runtime/modules/item_compare.h). The texts
// have the form of the game's: colours \c and \w, icons \g, a line for each property.
#include "../../runtime/modules/item_compare.h"
#include <cstdio>
#include <string>

using sacred::ItemCompare;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

const ItemCompare::Labels labels{{u"Price", u"Level", u"Minimum Level"}, {u"Each Hit Drains Own Life Energy"}};

std::u16string compare(const std::u16string& worn, const std::u16string& item, const char* language = "US") {
    return ItemCompare::text(worn, ItemCompare::changes(worn, item, labels), language);
}

const std::u16string better = u"\\cff30ff30", worse = u"\\cffff5050";
}

int main() {
    const std::u16string staff = u"\\gffffffff     19f\\cffefefef Mage's staff (0/2) \nTwo-handed\nPrice: 1674\n"
                                 u"\\gcaffffff000000cd\\gffffffff000000cf\\cff30ff30Damage: 59-74\nLevel: 8\n"
                                 u"Defense: 22\n\\cffffffa0Physical: 18-23\n\\cffffffffMinimum Level: 5\n";
    const std::u16string lion =
        u"\\gffffffff     19f\\cffa0a0ff Lion's staff \nTwo-handed\nPrice: 1808\n"
        u"\\gffffffff000000cd\\cff30ff30Damage: 55-68\nLevel: 9\nAttack: 21\n"
        u"\\cffffffa0Physical: 28-35\n\\cffffffffMinimum Level: 7\n+42%  Dexterity to Defense\n";
    const std::u16string title = u"\\cffffffffInstead of: Mage's staff (0/2)\n";
    check(compare(staff, lion) == title + worse + u"Damage: -5\n" + better + u"Attack: +21\n" + better +
                                      u"Physical: +11\n" + better + u"+42% Dexterity to Defense\n" + worse +
                                      u"Defense: -22\n",
          "each property once, the price, the levels and the names left out");
    check(compare(staff, staff).empty(), "nothing is added for the same values");
    check(compare(staff, lion, "RU").find(u"Вместо: ") != std::u16string::npos, "the title in Russian");

    // The protection by damage type: a number for each icon, whose shade does not matter.
    const std::u16string belt = u"Belt\n\\cff30ff30Defense: 3\n\\wff007700Protection: "
                                u"\\g8affffff000000d3\\wffa0a0ff3\\gffffffff000000d4\\wffa0ffa01 [4]\n";
    const std::u16string sash = u"Sash\n\\cff30ff30Defense: 4\n\\wff007700Protection: "
                                u"\\gffffffff000000d3\\wffa0a0ff3\\gffffffff000000d1\\wffffffa02 [5]\n";
    check(compare(belt, sash) == u"\\cffffffffInstead of: Belt\n" + better + u"Defense: +1\n" + better +
                                     u"Protection: \\gffffffff000000d1+2\n" + worse +
                                     u"Protection: \\gffffffff000000d4-1\n",
          "protection by damage type");

    const auto one = [&](const std::u16string& worn, const std::u16string& item) {
        const std::u16string all = compare(u"a\n" + worn, u"b\n" + item);
        return all.empty() ? all : all.substr(all.find(u'\n') + 1);
    };
    check(one(u"Each Hit Drains Own Life Energy: +10%", u"") == better + u"Each Hit Drains Own Life Energy: -10%\n",
          "losing a drawback is better");
    check(one(u"Movement: - 10.00%", u"Movement: - 2.50%") == better + u"Movement: +7.5%\n", "a smaller penalty");
    check(one(u"Strength: +5", u"Strength: +5%") == better + u"Strength: +5%\n" + worse + u"Strength: -5\n",
          "points and percents are different properties");
    check(one(u"Fire: 1\nFire: 2", u"Fire: 3").empty(), "a property on two lines counts as their sum");
    check(one(u"Damage: 5-6", u"Damage: 5-7") == better + u"Damage: +0.5\n", "a range is its middle");
    check(compare(u"", u"").empty() && compare(u"a\n\\c12", u"b\n\\g123").empty(), "empty and cut texts");
    if (!failures) {
        std::printf("item compare: ok\n");
    }

    return failures != 0;
}
