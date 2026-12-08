#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace weapon_names {
// Names and type IDs from gta6master (MIT, licenses/gta6master.txt).
// https://github.com/oakboat/gta6master/blob/17ef07577652f9ba0acb4486da7502cde6e9fc51/src/weapon_catalog.inc
struct Entry { uint32_t type; const char* name; };
inline constexpr Entry catalog[] = {
    {0x01B42DD9u, "Kozlov Hind"},
    {0x0208AC5Fu, "Driver"},
    {0x027DF103u, "Sledgehammer"},
    {0x13A8DC79u, "Fortune & Son Laird 350"},
    {0x1CDD313Eu, "Hillinger Heathen"},
    {0x1D1EABBBu, "Putter"},
    {0x1F1A340Cu, "Fillet Knife"},
    {0x1FEF3CBDu, "Hauners H-AT"},
    {0x218CBD7Du, "Girardi Verro"},
    {0x241C85A2u, "Wortham W-10"},
    {0x25DCBACCu, "Pool Cue"},
    {0x25EAE03Cu, "Sticky Bomb"},
    {0x298D4E30u, "Duke 556"},
    {0x29E48687u, "Baseball Bat"},
    {0x29EB8AE0u, "Fairview Kalinga .50"},
    {0x2B14D923u, "Iron"},
    {0x2E40179Cu, "Girardi AZ1200"},
    {0x2EDAFB4Bu, "Pipe"},
    {0x2F824957u, "Fairview FF-SR"},
    {0x300AEA9Fu, "Football"},
    {0x304358EDu, "Baton"},
    {0x362C337Eu, "Girardi ES9"},
    {0x3A7F4DE1u, "Shrewsbury Drifter"},
    {0x3B209582u, "Deever Tech DSG"},
    {0x3DB03763u, "Shrewsbury SM-69"},
    {0x3DEF9F33u, "Switchblade"},
    {0x40C2BFB8u, "Wortham WCR1"},
    {0x42A2194Au, "Schlamm DW-9"},
    {0x44B3E022u, "Spade"},
    {0x48281305u, "Wheee Disc"},
    {0x4969611Cu, "Combat Knife"},
    {0x517AB3F0u, "Molotov"},
    {0x5694B416u, "Wortham W-22"},
    {0x5875B5DCu, "Klose K17"},
    {0x58A6DAA2u, "Klose K17 MCD"},
    {0x5DD5E66Du, "Kozlov KZ-59"},
    {0x5EA6E528u, "BZI Vatra"},
    {0x62315124u, "Kozlov KVGA-12"},
    {0x63701876u, "Duke 1922"},
    {0x63900E61u, "Duke Mustang .357"},
    {0x6531E559u, "Wrench"},
    {0x665A20B5u, "Basketball"},
    {0x6B992EEEu, "Hunting Knife"},
    {0x6D3C24F6u, "Wedge"},
    {0x6EE185ACu, "Mason & Keen Longshot"},
    {0x7115D13Au, "Deever Tech GLR40"},
    {0x72E7B75Cu, "Mallet"},
    {0x73C0E6BDu, "Fortune & Son Gorse 425"},
    {0x74FBF8D2u, "Mini Putter"},
    {0x77080F3Eu, "Wortham W-14"},
    {0x78F78BADu, "AdB PD-90"},
    {0x796A1F2Au, "Hawk & Little Morgan"},
    {0x7B806ACEu, "Tennis Racket"},
    {0x817F229Bu, "Zhang Wu Type 9"},
    {0x82ACE2D4u, "Flash Grenade"},
    {0x8A47693Cu, "Goodwin Comshot 12"},
    {0x8A545EC9u, "Vegetable Knife"},
    {0x8D6185FCu, "Bushcraft Knife"},
    {0x92B24A47u, "Club Hammer"},
    {0x98E79C22u, "Chef's Knife"},
    {0x9A605B86u, "Hillinger Boomer"},
    {0x9B1C613Cu, "Binoculars"},
    {0x9B877501u, "Vom Feuer VF5"},
    {0x9BFBEA47u, "Mini Football"},
    {0x9C7767FEu, "Arras Bullhead"},
    {0x9FCAD864u, "Schlamm DRX"},
    {0xA0F6D6A7u, "Scorpio Nipper .38"},
    {0xA17B7528u, "Survival Knife"},
    {0xA2FB1CAEu, "Gas Can"},
    {0xA4C51AAEu, "Girardi Super400"},
    {0xA6023444u, "Camera"},
    {0xA856495Au, "Aluminum Bat"},
    {0xA96D4140u, "Scorpio Akulus"},
    {0xACBF3E81u, "Hillinger M306"},
    {0xB0942FB7u, "Hawk & Little .38"},
    {0xB371B958u, "Vom Feuer VF-G1"},
    {0xB46F4EFEu, "Girardi ES18"},
    {0xB77A8708u, "Easter Egg"},
    {0xBB98E9A9u, "EDC Knife"},
    {0xC24E18BFu, "Frag Grenade"},
    {0xC35C9BF1u, "Volleyball"},
    {0xC4E9D4EDu, "Shrewsbury SMS-01"},
    {0xC64CC482u, "Torque Wrench"},
    {0xCCCA787Du, "Fishing Rod"},
    {0xCECD88ABu, "Arras Flasher"},
    {0xCF339C0Du, "Hillinger M306 TMR"},
    {0xD17E2826u, "Metal Detector"},
    {0xD1882243u, "AdB M350"},
    {0xD20C3144u, "AdB FRA"},
    {0xD39BACD9u, "Crowbar"},
    {0xD5B28DE0u, "Cleaver"},
    {0xDC972F17u, "Pipe Wrench"},
    {0xDD26FA33u, "Mason & Keen Shortstraw"},
    {0xE685E32Fu, "Hawk & Little Mediator"},
    {0xE9578D10u, "Brass Knuckles"},
    {0xEBA4BBDEu, "Flashlight"},
    {0xEC26DA4Au, "Diving Knife"},
    {0xED6E6008u, "Machete"},
    {0xEDDA1BF8u, "Vom Feuer VF5C"},
    {0xF238661Cu, "Fortune & Son Moreland 850"},
    {0xF2FB85F4u, "Goodwin LMG 6"},
    {0xF591E1D5u, "Coil Shocker"},
    {0xF59F9D17u, "Claw Hammer"},
    {0xF6A49C8Cu, "Shrewsbury Hobo"},
    {0xF6F083A9u, "Fairview FF-50"},
    {0xFB1F3128u, "Shovel"},
};

inline const char* find(uint32_t type) {
    // Xbox 1.0.2.1 catalog type/preset pairs observed at runtime.
    switch (type) {
    case 0x2ADA4BA0u: return "Pipe Wrench (B)";
    case 0x3BB4EDF6u: return "Hammer (Hammer Lady)"; // WEAPONPRESET_MELEE_HAMMERLADY_01
    case 0x535741A4u: return "Wrench (B)";
    case 0x573FE73Au: return "Claw Hammer (03A)";
    case 0x57DF654Fu: return "Shovel (02A)"; // WEAPONPRESET_MELEE_SHOVEL_02A
    case 0x5DDF8E20u: return "Homing Launcher";
    // Type names from the MIT community index in NotHGM/gta6-hash-database:
    // weaponspec_thrown_item_default and weaponspec_tool_binoculars_hightech.
    case 0x7834603Fu: return "Throwable item (default)";
    case 0xA120AF7Bu: return "High-tech binoculars";
    case 0xCD41EFD4u: return "Spade (02A)"; // WEAPONPRESET_MELEE_SPADE_02A
    }
    const auto* entry=std::lower_bound(std::begin(catalog),std::end(catalog),type,
        [](const Entry& candidate,uint32_t key){return candidate.type<key;});
    return entry!=std::end(catalog) && entry->type==type ? entry->name : nullptr;
}

inline bool usable(std::string_view label) {
    const auto first=label.find_first_not_of(" \t\r\n");
    if (first==std::string_view::npos) return false;
    label=label.substr(first,label.find_last_not_of(" \t\r\n")-first+1);
    const auto starts=[label](std::string_view prefix) {
        return label.size()>=prefix.size() &&
            std::equal(prefix.begin(),prefix.end(),label.begin(),[](char a, char b){
                return a==(b>='A' && b<='Z' ? b+('a'-'A') : b);
            });
    };
    if(starts("unknown") || starts("adı bilinmeyen silah") || starts("weaponspec_") || starts("weaponkit_"))
        return false;
    for(const auto prefix : {std::string_view("silah "),std::string_view("weapon ")}) {
        if(!starts(prefix)) continue;
        auto id=label.substr(prefix.size());
        if(id.starts_with("0x") || id.starts_with("0X")) id.remove_prefix(2);
        if(id.size()==8 && id.find_first_not_of("0123456789abcdefABCDEF")==std::string_view::npos) return false;
    }
    return true;
}
}
