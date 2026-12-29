#pragma once
// Opt-in item comparison (Settings.cfg ITEM_COMPARE : 1, or SACRED_ITEM_COMPARE=1, which wins; =trace logs the texts):
// an item's tooltip ends with what wearing it instead of the worn one would change, better in green and worse in red.
// It shows wherever the game shows an item's full tooltip: in the backpack, a chest, at a trader and for loot.
//
// Every item class builds its tooltip in the same virtual method (cItemBase vtable +0x44). The runtime puts itself in
// place of that method in each class's table, lets the game's method run, and has it write the worn item's tooltip
// too; the difference is taken from the two texts, line by line, so the names and the numbers are the ones the game
// shows, in its language. What an item would replace is the game's own rule (which slot takes which type). For rings,
// amulets and two weapons, where several worn items qualify, it is the one the item improves on most.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sacred {
class Control;

class ItemCompare {
public:
    struct Change {
        std::u16string before, after; // the line around its number: "Damage: ", "% ..." without the percent sign
        double from = 0, to = 0;      // a range counts as its middle
        bool percent = false;
        bool harmful = false; // more of it is worse
        bool better() const { return harmful ? to < from : to > from; }
    };
    // Labels of lines, in the game's language.
    struct Labels {
        std::vector<std::u16string> ignored; // neither better nor worse: the price, the levels
        std::vector<std::u16string> harmful;
    };

    // The lines that differ between two tooltips (the worn item's and the hovered one's), in the hovered one's order,
    // then those only the worn one has.
    static std::vector<Change> changes(const std::u16string& worn, const std::u16string& item, const Labels& labels);
    // The text added below the tooltip: what the item would replace, then a line for each change; empty without one.
    static std::u16string text(const std::u16string& worn, const std::vector<Change>& changes,
                               const std::string& language);

    // language: LANGUAGE of Settings.cfg.
    ItemCompare(std::function<void(const std::string&)> log, bool trace, std::string language);
    // Before guest code runs.
    void bind(Control& control);

private:
    uint32_t tooltip(Control& control, uint32_t method, const std::vector<uint64_t>& args);
    void add(Control& control, uint32_t method, const std::vector<uint64_t>& args);
    std::u16string worn_text(Control& control, uint32_t item, uint32_t flags);

    std::u16string label(Control& control, uint32_t id);

    std::function<void(const std::string&)> log_;
    bool trace_, broken_ = false;
    std::string language_;
    Labels labels_;
    uint32_t scratch_ = 0; // guest scratch: the worn item's text (the game's string object)
};
}
