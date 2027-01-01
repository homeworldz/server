#undef NDEBUG
#include "homeworldz/bot_appearance.h"

#include <cassert>
#include <string>

using namespace homeworldz::region;

int main() {
    const std::string skin = "11111111-2222-4333-8444-555555555555";
    const std::string shirt = "22222222-2222-4333-8444-555555555555";
    const std::string hair = "33333333-2222-4333-8444-555555555555";
    const std::string none = "00000000-0000-0000-0000-000000000000";
    const auto worn = [](const std::string& asset) {
        return "<map><key>item</key><uuid>99999999-2222-4333-8444-555555555555</uuid>"
               "<key>asset</key><uuid>" + asset + "</uuid></map>";
    };
    const auto card = [](const std::string& text) {
        return "Linden text version 2\n{\nLLEmbeddedItems version 1\n{\ncount 0\n}\nText length " +
               std::to_string(text.size()) + "\n" + text + "}\n";
    };
    const auto look = card(
        "<llsd><map><key>serial</key><integer>1</integer><key>height</key><real>1.9</real>"
        "<key>wearables</key><array><array>" + worn(skin) + "</array><array />"
        "<array>" + worn(shirt) + worn(none) + "</array></array>"
        "<key>visualparams</key><binary>AAEC</binary>"
        "<key>attachments</key><array>"
        "<map><key>point</key><integer>130</integer><key>item</key><uuid>" + none +
        "</uuid><key>asset</key><uuid>" + hair + "</uuid></map>"
        "<map><key>point</key><integer>5</integer><key>asset</key><uuid>" + none + "</uuid></map>"
        "</array></map></llsd>");
    const auto read = parse_appearance_card(look);
    assert(read);
    assert(read->wearables == std::vector<std::string>({skin, shirt}));
    assert(read->attachments.size() == 1);
    assert(read->attachments[0].point == 2 && read->attachments[0].asset_id == hair);

    assert(!parse_appearance_card(card("Only some text.")));
    assert(!parse_appearance_card(card("<llsd><map></map></llsd>")));
    assert(!parse_appearance_card(look.substr(0, look.size() / 2)));

    assert(bot_name_allowed("Ada", "Two Words"));
    assert(bot_name_allowed("Ada", ""));
    assert(!bot_name_allowed("", "Ada"));
    assert(!bot_name_allowed("A da", "B"));
    assert(!bot_name_allowed("Ada", "B\nTitle STRING RW SV x"));
    assert(!bot_name_allowed(std::string(64, 'a'), "B"));
    return 0;
}
