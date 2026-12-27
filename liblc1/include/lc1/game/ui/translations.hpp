#pragma once
#include "lc1/game/player/action-feedback.hpp"
#include "lc1/game/world/construction.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace lc1 {
enum class LocationType : std::uint8_t;
enum class Language { English, SimplifiedChinese };

inline std::filesystem::path locale_path(Language language)
{
    return std::filesystem::path{"runtime/client/locales"} /
           (language == Language::English ? "en-US" : "zh-CN");
}

struct MenuText {
    std::string choose_character;
    std::string find_character;
    std::string occupied;
    std::string joining;
    std::string title;
    std::string start;
    std::string settings;
    std::string quit;
    std::string close;
};

struct SettingsText {
    std::string title;
    std::string language;
    std::string volume;
    std::string scale;
    std::string reset;
    std::string show_attack_direction;
    std::string show_guard_direction;
    std::string back;
};

struct GraphicsText {
    std::string title;
    std::string custom;
    std::string preset;
    std::string scale;
    std::string off;
    std::string active;
    std::string sample_shading;
    std::string vsync;
    std::string limit;
    std::string unlimited;
    std::string shadows;
    std::string cap;
    std::string filter;
    std::string rays;
    std::string budget;
    std::string water;
    std::string interfaces;
    std::string samples;
    std::string absorption;
    std::string scattering;
    std::string ripples;
    std::string foam;
    std::string caustics;
    std::string mist;
    std::string banks;
    std::string clouds;
    std::string view_steps;
    std::string light_steps;
    std::string bloom;
    std::string apply;
    std::string revert;
    std::map<std::string, std::string> presets;
};

struct CharacterText {
    std::string title;
    std::string control;
    std::string party;
    std::string party_id;
    std::string none;
    std::string me;
    std::string captive;
    std::string contract;
    std::string empty;
    std::string details;
    std::string age;
    std::string faction;
    std::string membership;
    std::string background;
    std::string no_background;
    std::string attributes;
    std::string health;
    std::string dead;
    std::string armor;
    std::string stats;
    std::string order;
    std::string follow;
    std::string wait;
    std::string idle;
    std::string unavailable;
    std::map<std::string, std::string, std::less<>> factions;

    std::string const &faction_name(std::string const &name) const
    {
        auto it = factions.find(name);
        return it == factions.end() ? name : it->second;
    }
};

struct InventoryText {
    std::string title;
    std::string capacity;
    std::string all;
    std::string equipment;
    std::string items;
    std::string search;
    std::string details;
    std::string discard;
    std::string empty;
    std::string transfer;
    std::string no_transfer;
    std::string discard_title;
    std::string cancel;
    std::string quantity;
    std::string count;
    std::string each;
    std::string stack;
    std::string character;
    std::string item;
    std::string reset;
    std::string rotate;
    std::string gear;
    std::string slots;
    std::string head;
    std::string body;
    std::string feet;
    std::string hand;
    std::string current;
    std::string extinguished;
    std::string burning;
    std::string light_on;
    std::string light_off;
    std::string attack;
    std::string range;
    std::string selected;
    std::string wood;
    std::string pig_iron;
    std::string moneta;
    std::string slot;
    std::string dig;
    std::string toggle;
    std::string torch;
    std::string equip;
    std::string unequip;
    std::string no_room;
    std::string fletch, supply, skill, stamina;
    std::string full;
    std::string save;
    std::string apply;
    std::string no_presets;
};

struct HudText {
    std::string runtime;
    std::string window;
    std::string party;
    std::string defense, own_camp, nearby_camp, defense_stock, warned;
    std::array<std::string, 4> defense_phase;
    std::string owed;
    std::string leaving;
    std::string flight;
    std::string market;
    std::string counter;
    std::string bed;
    std::string closed;
    std::string sleeping;
    std::array<std::string, 3> occupancy;
    std::array<std::string, 8> service_result;
    std::string pickup;
    std::string full;
    std::string prune;
    std::string pruning;
    std::string mine;
    std::string collect;
    std::string recovery;
    std::string wilderness;
    std::array<std::string, 6> lighting;
    std::map<std::string, std::string> places;

    std::string_view place(std::string_view continent, std::string_view kind,
                           auto const &entry) const
    {
        if (!places.empty()) {
            auto const it =
                places.find(std::format("{}.{}.{}", continent, kind, std::to_underlying(entry.id)));
            if (it != places.end())
                return it->second;
        }
        return entry.name;
    }
};

struct MapPlaceText {
    std::string label, description;
};

struct MapText {
    std::string world, region, player, road, pin, remove_pin, locate, explore, navigate;
    std::map<LocationType, MapPlaceText> places;
};

struct DebugText {
    std::string title;
    std::string time;
    std::string flight;
    std::string terrain;
    std::string weather;
    std::string snow;
    std::string rain;
    std::string clear;
    std::string collapsed;
    std::string grass;
    std::string fog;
    std::string start;
    std::string end;
    std::string clouds;
    std::string enabled;
    std::string coverage;
    std::string density;
    std::string brightness;
    std::string bottom;
    std::string top;
    std::string shape;
    std::string detail;
    std::string extinction;
    std::string anisotropy;
    std::string wind;
    std::string off;
    std::string sun;
    std::string view;
    std::string steps;
    std::string mode;
    std::string target;
    std::string missing;
    std::string relations;
    std::string crimes;
    std::string detained;
    std::string wanted;
    std::string pay;
    std::string dueling;
    std::string yield;
    std::string war;
    std::string alliance;
    std::string truce;
    std::string peace;
    std::string declare;
    std::string improve;
    std::string insult;
    std::string stop;
    std::string raid;
    std::string enemy;
    std::string nearby;
    std::string duel;
    std::string forgive;
    std::string grudge;
    std::string trade;
};

struct MusicText {
    std::string heading;
    std::string now;
    std::string none;
    std::string choose;
    std::string stop;
    std::string error;
    std::string title;
    std::string up;
    std::string home;
    std::string refresh;
    std::string empty;
    std::string directory;
};

struct FormationText {
    std::string title, all, assign, disband, selected, commander, release, leader_only, drag,
        aim_attack, click_attack, select_group, empty, stats, route, columns, interval, fire, cease,
        lob, focus, kneel, roster, close;
    std::array<std::string, 5> tabs;
    std::array<std::string, 16> layout;
    std::string ranks, layers, angle, thickness;
    std::array<std::string, 8> shapes;
    std::array<std::string, 9> orders;
    std::string face, strict, flexible;
};

struct CampaignText {
    std::string title, escape, horse_killed, horse_health, dismount, horse_position, mount;
    std::string markets, buy_horse, buy_farm, fields, expand, harvest, delivery, trade, capacity;
    std::string item, stock, carried, per_trade, buy, sell, buy_price, sell_price, ransom;
    std::string outposts, bounty_hint, camp, raiders, control, bounty, contract;
    std::string your_party, bandits, vacant, accepted, claim;
    std::string nearby, corpse, wounded, trust, victory, capture, treat, give, loot;
};

struct JournalText {
    std::string title, active, leads, completed, lapsed, empty, date;
    std::string bounty, delivery, farm;
    std::string bounty_lead, delivery_lead, farm_lead;
    std::string accepted, cleared, secured, raided, lost, paid;
    std::string shortage, delivered, restocked, purchased, expanded;
};

struct GuideText {
    std::string title, factions, search, hint, custody, released, hurt, empty_ammo, fine, paid,
        health, guard, crime, change, opinion, cut;
    std::array<std::string, static_cast<unsigned>(ActionResult::Count)> result;
    std::array<std::string, 10> topics, pages;
};

struct ConstructionText {
    std::array<std::string, build_kinds.size()> names;
    std::array<std::string, 4> placement;
    std::string tools;
    std::string plan;
    std::string work;
    std::string supplies;
    std::string durability;
    std::string repair;
    std::string foundation;
    std::string chest;
    std::string storage;
    std::string donate;
    std::string granary;
    std::string armory;
    std::string open_gate, close_gate, guarded_gate;
    std::string ring_bell, light_beacon, alarm;
    std::string guards, station, recall;
    std::string empty_chest;
    std::string clear_site;
    std::string approach;
    std::string occupied;
    std::string remove;
    std::string other;
    std::string missing;
};

struct Translations {
    MapText map;
    ConstructionText construction;
    GuideText guide;
    CampaignText campaign;
    JournalText journal;
    FormationText formation;
    MenuText menu;
    SettingsText settings;
    GraphicsText graphics;
    CharacterText character;
    InventoryText inventory;
    HudText hud;
    DebugText debug;
    MusicText music;
};

template <class... Args> std::string format_text(std::string_view pattern, Args const &...args)
{
    return std::vformat(pattern, std::make_format_args(args...));
}

std::u32string hud_codepoints();
} // namespace lc1
