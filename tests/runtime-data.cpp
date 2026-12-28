#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/ui/dialog-presentation.hpp"
#include "lc1/game/ui/translations.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/particle-system.hpp"
#include "lc1/game/world/tree-presentation.hpp"
#include "lc1/text/glyph-atlas.hpp"
#include "lc1/text/text-layout.hpp"
#include "support/check.hpp"
#include "support/dialog-choice.hpp"
#include "support/fixtures.hpp"
#include "support/valley.hpp"
#include <format>
#include <set>

namespace tests {
void dialog_glyphs()
{
    using namespace lc1;
    DialogCatalog const catalog{"runtime/server/dialogs/catalog.yaml"};
    DialogPresentation const english{catalog, locale_path(Language::English)};
    DialogPresentation const chinese{catalog, locale_path(Language::SimplifiedChinese)};
    for (auto const &map : {Continent::make_prototype(), valley_fixture()})
        for (auto const &label : map.labels()) {
            auto const &en = english.names().sign(label.text_id);
            auto const &zh = chinese.names().sign(label.text_id);
            check(!en.empty() && !zh.empty() && en != zh,
                  "landmark signs have English and Chinese text");
        }
    auto const codepoints =
        text::ascii_codepoints() + hud_codepoints() + english.codepoints() + chinese.codepoints();
    DialogLine line{};
    line.dialog_id = "blacksmith";
    line.node_id = "offer";
    line.details.emplace_back(
        DialogCraft{{{game::wood.keyid, 1, 3}}, {{game::iron_helmet.keyid, 1}}, false});
    auto const en = english.speech(line);
    auto const zh = chinese.speech(line);
    check(en != zh && en.contains("1/3") && zh.contains("1/3") && zh.contains("2"),
          "same quote shows held, required and missing counts in both languages");
    check(english.response(line, "forge") != chinese.response(line, "forge"),
          "both clients resolve the same choice independently");
    line.bounty = DialogBounty{217, 5, 15, -34, 48};
    for (auto const *messages : {&english, &chinese}) {
        auto const offer = messages->speech(line);
        for (auto const *number : {"217", "-34", "48", "15"})
            check(offer.contains(number), "bounty quotes include the camp, location and reward");
    }
    check(english.response(line, "bounty_accept") != chinese.response(line, "bounty_accept"),
          "merchants offer a localized choice to accept");
    line.bounty->status = DialogBounty::Status::Payable;
    check(english.response(line, "bounty_collect") != chinese.response(line, "bounty_collect"),
          "a payable bounty has a localized collection reply");
    for (auto const *messages : {&english, &chinese}) {
        line.bounty->status = DialogBounty::Status::Payable;
        auto const payment = messages->speech(line);
        line.bounty->status = DialogBounty::Status::Paid;
        auto const receipt = messages->speech(line);
        check(payment != receipt && payment.contains("217") && payment.contains("15") &&
                  receipt.contains("217") && receipt.contains("15"),
              "the payment prompt and receipt both identify the camp and amount");
    }
    line.bounty.reset();
    line.details.clear();
    line.shortage = true;
    auto const shortage = chinese.speech(line);
    check(!shortage.empty() && shortage != english.speech(line),
          "the shortage has its own localized opening");
    line.shortage = false;
    for (auto const &id : {"delivery_ask", "delivery_back", "delivery_bye", "bounty_ask",
                           "bounty_accept", "bounty_collect", "bounty_back"}) {
        line.choice_id = id;
        check(chinese.speech(line) == chinese.response(line, id) &&
                  english.speech(line) == english.response(line, id) &&
                  english.speech(line) != chinese.speech(line),
              "the chosen market reply is spoken in the listener's language without a quote");
    }
    line.choice_id.clear();
    line.details.emplace_back(DialogDelivery{17, 49});
    for (auto const *messages : {&english, &chinese}) {
        auto const quote = messages->speech(line);
        auto opening = line;
        opening.details.clear();
        check(quote.contains("17") && quote.contains("49") &&
                  !quote.contains(messages->speech(opening)),
              "the merchant replies with the terms without repeating the scripted opening");
    }
    line.details.clear();
    line.details.emplace_back(DialogWages{11, 22});
    line.details.emplace_back(
        DialogRecruitment{{ServiceType::Mercenary, 33, 44, 55},
                          6,
                          7,
                          false,
                          DialogRecruitment::Weapon{game::sword.keyid, 8.5F}});
    line.details.emplace_back(DialogSalvage{game::iron_helmet.keyid, 2, 5, 13, 26, false, true});
    for (auto const *messages : {&english, &chinese}) {
        auto const quote = messages->speech(line);
        for (auto const *number : {"11", "22", "33", "44", "55", "8.5", "26"})
            check(quote.contains(number), "localized terms retain gameplay values");
        check(messages->talk("{name}").contains("{name}"), "interaction prompt preserves the name");
    }
    lc1::text::GlyphAtlas const atlas{"runtime/client/assets/fonts/SourceHanSansCN-Regular.otf",
                                      {.codepoints = codepoints}};
    for (auto const cp : codepoints)
        if (cp > U' ')
            check(atlas.glyph(cp) != nullptr, "all localized HUD and dialog glyphs are available");
    std::vector<lc1::Vertex> vertices;
    for (auto const &value : {zh, chinese.response(line, "forge"), chinese.end_conversation()}) {
        vertices.clear();
        lc1::text::append_text(vertices, atlas, value, {.line_height = 32});
        check(!vertices.empty(), "localised dialogue is drawable");
    }
}

void presentation()
{
    auto const continent = lc1::Continent::make_present();
    (void)lc1::SimulationSettings::load("runtime/server");
    (void)lc1::EnvironmentDefinition::load("runtime/client/presentation/maps.yaml", continent);
    (void)lc1::ParticleEffects::load("runtime/client/presentation/effects.yaml");
}

void vegetation_models()
{
    using namespace lc1;
    auto const catalog = TreeModels::load("runtime/client/presentation/trees.yaml");
    auto load = [](std::string const &path) {
        return scene::ModelDefinition::load_from_file(
            std::filesystem::path{"runtime/client/assets"} / path);
    };
    auto check_batch = [&](std::string const &path) {
        auto const source = load(path);
        check(source.mesh_count() == 1 && source.skins().empty() && !source.indices(0).empty(),
              "batched vegetation supplies one rigid mesh");
    };
    for (auto const &[kind, variant] : catalog.species) {
        auto const source = load(variant.model);
        auto const &model = source.definition();
        auto const clip = model.find_animation(catalog.animation);
        check(clip && model.find_node(catalog.pivot) &&
                  model.animations()[*clip].duration() == Tree::fall_duration,
              "trees use the simulation's fall pivot and duration");
        scene::ModelState pose{model};
        auto select = [&](std::string const &name) {
            pose.select_mesh_variant(name);
            std::set<std::size_t> meshes;
            for (auto const &part : pose.mesh_placements())
                meshes.insert(part.mesh);
            check(!meshes.empty(), "each tree variant has visible geometry");
            return meshes;
        };
        auto shared = select(catalog.standing.front());
        for (auto const &name : catalog.standing) {
            auto const meshes = select(name);
            std::erase_if(shared, [&](auto id) { return !meshes.contains(id); });
        }
        pose.play_animation(*clip, false, Tree::fall_duration);
        auto const falling = select(catalog.falling);
        std::erase_if(shared, [&](auto id) { return !falling.contains(id); });
        check(!shared.empty(), "the crown is shared from standing through felling");
        auto check_pruned = [&](auto const &name) {
            auto const meshes = select(name);
            for (auto id : shared)
                check(!meshes.contains(id), "pruning removes the crown from the stump and logs");
        };
        check_pruned(catalog.stump);
        for (auto const &name : catalog.sections)
            check_pruned(name);
        for (auto const &path : variant.forest_lods)
            check(load(path).mesh_count() > 0, "every tree detail level has geometry");
        check_batch(variant.forest_batch);
    }
    for (auto const &[kind, path] : catalog.understory)
        check(load(path).mesh_count() > 0, "every understory species has geometry");
}

namespace {
void check_route(lc1::WorldCollision const &terrain, lc1::Character const &actor,
                 lc1::Journey const &route)
{
    auto previous = route.stops.back();
    for (auto const &stop : route.stops) {
        auto const feet = terrain.move({previous.x, previous.y, previous.z},
                                       {stop.x - previous.x, stop.z - previous.z},
                                       actor.half_width(), actor.height());
        check(glm::distance(feet, glm::vec3{stop.x, stop.y, stop.z}) <= route.arrival_radius,
              std::format("blocked route for {} from ({}, {}) to ({}, {})", actor.id().value,
                          previous.x, previous.z, stop.x, stop.z));
        previous = stop;
    }
}
} // namespace

void regional_travel()
{
    using namespace lc1;
    Save const save{"runtime/server/saves/01"};
    GameWorld const world{save, "runtime/server/dialogs/catalog.yaml", "runtime/server"};
    auto const &map = world.continent();
    auto const city = std::ranges::find(map.locations(), LocationType::City, &Location::type);
    check(city != map.locations().end(), "the mainland road network needs a city");
    std::set<LocationId> reached{city->id};
    std::vector<LocationId> pending{city->id};
    while (!pending.empty()) {
        auto const here = pending.back();
        pending.pop_back();
        for (auto id : map.roads_from(here)) {
            auto const &road = *map.road(id);
            auto const next = road.from == here ? road.to : road.from;
            if (reached.insert(next).second)
                pending.push_back(next);
        }
    }
    for (auto const &place : map.locations())
        if (place.type == LocationType::Town || place.type == LocationType::Village)
            check(reached.contains(place.id), std::format("no road to {}", place.name));

    WorldCollision const terrain{map, save.trees(), save.ore_nodes()};
    for (auto const &[id, npc] : save.characters()) {
        auto const &route = npc.journey.value();
        if (!route || route->stops.empty())
            continue;
        check_route(terrain, world.character({id}), *route);
    }
}

void wall_walk_joints()
{
    using namespace lc1;
    // A stair, a wall end and either face of a tower may share a boundary.
    // The level paving must end exactly there, including on rotated instances.
    auto const height = BuildSite{1, 1, BuildKind::StoneWall, 0, 0, 0, 0, {0, 1, 1}}.bounds().max.y;
    for (auto [kind, name] : {std::pair{BuildKind::StoneWall, "curtain_wall"},
                              std::pair{BuildKind::ArrowTower, "wall_tower"},
                              std::pair{BuildKind::WallStairs, "wall_stairs"}}) {
        auto const bounds = BuildSite{1, 1, kind, 0, 0, 0, 0, {0, 1, 1}}.bounds();
        ModelAssetConfig asset;
        asset.path = std::format("models/buildings/village/{}.glb", name);
        auto const model = load_model_asset(asset, "runtime/client/assets", {});
        float paved = 0;
        for (std::size_t mesh = 0; mesh < model.mesh_count(); ++mesh) {
            auto const vertices = model.vertices(mesh);
            auto const indices = model.indices(mesh);
            for (std::size_t i = 0; i < indices.size(); i += 3) {
                auto const a = vertices[indices[i]].position, b = vertices[indices[i + 1]].position,
                           c = vertices[indices[i + 2]].position;
                if (a.y != height || b.y != height || c.y != height)
                    continue;
                auto const area = glm::cross(b - a, c - a).y * .5F;
                if (area <= 0)
                    continue;
                for (auto v : {a, b, c})
                    check(v.x >= bounds.min.x && v.x <= bounds.max.x && v.z >= bounds.min.z &&
                              v.z <= bounds.max.z,
                          std::format("{} paving overlaps the adjacent wall walk", name));
                paved += area;
            }
        }
        auto const size = bounds.max - bounds.min;
        check(paved > 0 &&
                  (kind == BuildKind::WallStairs || std::abs(paved - size.x * size.z) < 1e-4F),
              std::format("{} has a continuous deck at wall height", name));
    }
}

void town_garrison()
{
    using namespace lc1;
    Save const save{"runtime/server/saves/01"};
    auto const settings = SimulationSettings::load("runtime/server");
    GameWorld world{save, "runtime/server/dialogs/catalog.yaml", "runtime/server", {}, settings};
    world.update(1.F / settings.world.tick_rate, {});
    auto const scene = world.snapshot();
    auto const &build = scene.session.construction.value();
    auto const collision =
        WorldCollision{world.continent(), save.trees(), save.ore_nodes(), &world.terrain()};
    bool has_gate = false, has_tower = false;
    for (auto const &site : build.sites) {
        if (!site.town.value())
            continue;
        if (site.kind == BuildKind::Gate)
            has_gate |= site.complete() && site.open.value() && !site.guards.value().empty();
        if (site.kind == BuildKind::ArrowTower) {
            auto const bounds = site.bounds();
            check(std::ranges::any_of(site.guards.value(),
                                      [&](unsigned id) {
                                          auto const &guard = world.character({id});
                                          auto const p = guard.position();
                                          return guard.can_act() && guard.loadout().ranged() &&
                                                 guard.ammunition() && p.x >= bounds.min.x &&
                                                 p.x <= bounds.max.x && p.z >= bounds.min.z &&
                                                 p.z <= bounds.max.z && p.y > site.y &&
                                                 guard.on_ground();
                                      }),
                  std::format("town tower at ({},{}) has a live archer on its firing platform",
                              site.x, site.z));
            has_tower = true;
        }
        for (auto id : site.guards.value()) {
            auto const &guard = world.character({id});
            auto const body = guard.collision_body();
            check(collision.can_stand(guard.position(), body.half_width, body.height),
                  std::format("guard {} starts in a usable position", id));
        }
    }
    check(has_gate && has_tower, "the city has a staffed entrance and firing platforms");
    check(std::ranges::any_of(build.defenses.value(),
                              [](auto const &state) {
                                  return state.town && state.phase == DefensePhase::Quiet &&
                                         state.grain && state.arrows && state.stone;
                              }),
          "the initial garrison is supplied and the city opens in peacetime");
}

void caravan_dispatch()
{
    using namespace lc1;
    Save const save{"runtime/server/saves/01"};
    auto const settings = SimulationSettings::load("runtime/server");
    GameWorld world{save, "runtime/server/dialogs/catalog.yaml", "runtime/server", {}, settings};
    world.update(1.F / settings.world.tick_rate, {});
    WorldCollision const terrain{world.continent(), save.trees(), save.ore_nodes()};
    auto const dispatched = world.snapshot();
    bool hauling = false;
    for (auto const &npc : dispatched.characters) {
        auto const &route = npc.journey.value();
        if (!route || !route->caravan.value())
            continue;
        auto const &caravan = *route->caravan.value();
        auto const home = route->stops.front().market;
        auto const *origin = world.campaign()->market(home);
        check(origin && origin->economy.value() &&
                  std::ranges::contains(caravan.bids, home, &CaravanBid::buyer),
              "regional caravans have a producing home market and a return order");
        auto const &cargo = caravan.cargo.value();
        if (!cargo)
            continue;
        auto const &actor = world.character({npc.keyid});
        check(actor.bag().quantity_of(cargo->item) / cargo->quantity >= cargo->lots,
              "the entire shipment is carried by the merchant");
        check(std::ranges::any_of(caravan.bids,
                                  [&](auto const &bid) {
                                      return bid.buyer != home && bid.item == cargo->item &&
                                             bid.quantity == cargo->quantity &&
                                             std::ranges::contains(route->stops, bid.buyer,
                                                                   &RouteStop::market);
                                  }),
              "the caravan visits a buyer for its goods");
        check_route(terrain, actor, *route);
        hauling = true;
    }
    check(hauling, "regional merchants can find trade at the start of the campaign");
}

void farm_lead()
{
    using namespace lc1;
    Save const save{"runtime/server/saves/01"};
    auto const &village = *save.southfield();
    check(save.campaign()->market(village.merchant), "the grain merchant handles deeds");
    auto const continent = Continent::make_prototype();
    Character visitor{
        continent, {.position = continent.spawn()}, {.keyid = 101, .name = "Visitor"}};
    Character farmer{
        continent, {.position = continent.spawn()}, {.keyid = village.farmer, .name = "Farmer"}};
    DialogSystem chats{"runtime/server/dialogs/catalog.yaml"};
    check(chats.start(visitor, farmer), "the farmer can be asked about land");
    auto &dialog = *chats.find(visitor);
    dialog.respond(visitor, response_index(dialog, "land"));
    auto const seconds = chats.catalog().settings().line_seconds;
    dialog.update(seconds, false, seconds);
    check(dialog.speaker() == &farmer && dialog.bulletin() == Bulletin::Land,
          "the farmer's reply shares a lead about the merchant's deed");
}

void blacksmith_services()
{
    using namespace lc1::game;
    auto const continent = lc1::Continent::make_prototype();
    lc1::Character customer{
        continent, {.position = continent.spawn()}, {.keyid = 101, .name = "Customer"}};
    lc1::Character smith{
        continent, {.position = continent.spawn()}, {.keyid = 4, .name = "Blacksmith"}};
    lc1::DialogCatalog const catalog{"runtime/server/dialogs/catalog.yaml"};
    auto const script = catalog.select(customer, smith, lc1::DialogTrigger::Interaction);
    check(script == "blacksmith", "authored smith rule takes precedence over generic interactions");
    lc1::Dialog dialog{catalog.script(script)};
    auto const select = [&](std::string_view choice) {
        dialog.respond(customer, response_index(dialog, choice));
        auto const seconds = catalog.settings().line_seconds;
        dialog.update(seconds, false, seconds);
    };
    auto &bag = customer.bag();
    check(bag.add(pig_iron, 2) && bag.add(moneta, 6) && bag.add(wood, 1),
          "prepare materials for processing and forging");
    check(dialog.start(customer, smith), "open the smith's services");
    select("process");
    select("process_confirm");
    check(bag.quantity_of(iron.keyid) == 1 && bag.quantity_of(pig_iron.keyid) == 0,
          "the processing option uses the iron recipe");
    dialog.clear();
    check(dialog.start(customer, smith), "return to the smith with processed iron");
    select("ask");
    select("forge");
    check(bag.quantity_of(iron_helmet.keyid) == 1 && bag.total_weight() == iron_helmet.weight,
          "the forging option uses the helmet recipe");
    dialog.clear();
    check(dialog.start(customer, smith), "return to the smith with a helmet");
    select("salvage");
    select("review");
    select("confirm");
    check(bag.quantity_of(iron_helmet.keyid) == 0 &&
              bag.quantity_of(moneta.keyid) == iron_helmet.salvage_moneta,
          "the salvage option pays for the selected helmet");
}
} // namespace tests
