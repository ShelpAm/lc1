#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"

#include "../../batch-workers.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/interactable.hpp"
#include <bit>
#include <chrono>
#include <spdlog/spdlog.h>
#include <thread>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <utility>

namespace lc1 {
namespace {
constexpr std::size_t perception_batch_size = 512;

CharacterObstacle obstacle(Character const &actor)
{
    auto body = actor.collision_body();
    return CharacterObstacle{actor.position(), body.half_width,
                             actor.dead() || actor.debug_flying() ? 0.F : body.height};
}

} // namespace

GameWorld::~GameWorld() = default;

GameWorld::GameWorld(Save const &save, std::filesystem::path const &dialog_catalog,
                     std::filesystem::path const &server_root,
                     std::span<ContinentBlock const> spawn_blocks, SimulationSettings settings)
    : motion_profiles_(server_root),
      continent_(Continent::load(save.continent(), server_root, spawn_blocks)), settings_(settings),
      dialogs_(dialog_catalog), ai_(*this)
{
    load(save);
}

void GameWorld::load(Save const &save)
{
    auto const started = std::chrono::steady_clock::now();
    spdlog::info("[world] loading continent={} save={}", save.continent().id,
                 save.directory().string());
    if (save.continent() != continent_.identity())
        throw Error("cannot load a different continent into an existing world");
    if (save.campaign()) {
        std::set<std::string_view> signs;
        for (auto const &market : save.campaign()->markets) {
            auto const &sign = market.sign.value();
            if (!sign.empty() &&
                (!continent_.shop_signs().contains(sign) || !signs.insert(sign).second))
                throw Error("unknown or duplicate shop sign '{}'", sign);
        }
    }
    campaign_ = save.campaign();
    southfield_ = save.southfield();
    local_hour_ = southfield_ ? southfield_->hour
                  : campaign_ ? campaign_->hour
                              : save.world_hours().value_or(settings_.world.initial_hour);
    if (supplied_hour_)
        supplied_hour_ = local_hour_;
    if (campaign_)
        campaign_->hour = local_hour_;
    if (southfield_)
        southfield_->hour = local_hour_;
    std::map<std::uint32_t, std::unique_ptr<AiCharacterController>> patrol_controllers;
    std::map<std::uint32_t, std::string> patrols;
    // Resolve live bindings so a control transfer also moves the high-frequency area.
    auto near_player = [this](glm::vec3 point) {
        return std::ranges::any_of(players_, [&](auto const &entry) {
            return glm::distance(entry.second.character->position(), point) <=
                   settings_.villager.near_distance;
        });
    };
    for (auto const &binding : save.ambient_patrols()) {
        auto const &record = save.characters().at(binding.character);
        patrol_controllers.emplace(
            binding.character, demo::make_ambient_controller(
                                   continent_, binding.route, ai_, {record.x, record.y, record.z},
                                   local_hour_, near_player, settings_.villager));
        patrols.emplace(binding.character, binding.route);
    }
    terrain_ = save.terrain();
    terrain_.restore_ruins(continent_, save.ruins());
    construction_ = save.construction();
    hammer_phases_.clear();
    if (!construction_.sites.empty())
        sync_structures();
    hydrology_.load(continent_, terrain_, save.water(), settings_.hydrology, settings_.weather,
                    settings_.world);
    ambient_patrols_ = std::move(patrols);
    // Release participant and roster borrows before destroying their owners.
    dialogs_.reset();
    controllers_.clear();
    players_.clear();
    example_ = nullptr;
    character_roster_.clear();
    active_.clear();
    traders_.clear();
    caravans_.clear();
    remote_steps_.clear();
    columns_.clear();
    march_events_.clear();
    buckets_.clear();
    schedule_.clear();
    schedule_time_ = 0;
    retired_character_ids_.clear();
    characters_.clear();
    mount_motion_.clear();
    motion_profiles_.clear();
    parties_.clear();
    weapons_.clear();
    equipments_.clear();
    factions_.clear();
    relations_ = save.relations();
    warnings_.clear();
    member_threats_.clear();
    conflicts_.clear();
    retaliations_.clear();

    trees_.assign(save.trees().begin(), save.trees().end());
    terrain_.sync_tree_roots(trees_);
    ore_nodes_.assign(save.ore_nodes().begin(), save.ore_nodes().end());
    arrows_.clear();
    dropped_items_.assign(save.dropped_items().begin(), save.dropped_items().end());
    for (auto const &item : dropped_items_)
        if (auto const &hit = item.impact.value())
            impact_serial_ = std::max(impact_serial_, hit->serial);
    build_world(save);
    auto definitions = std::make_shared<WorldDefinitions>();
    for (auto const &[id, equipment] : equipments_)
        definitions->equipments.emplace(id, *equipment);
    for (auto const &[id, weapon] : weapons_)
        definitions->weapons.emplace(id, weapon->definition());
    definitions->construction = settings_.construction;
    definitions->motion_profiles = motion_profiles_.profiles();
    definitions_ = std::move(definitions);
    std::vector<Character *> controlled;
    for (auto const &binding : save.players()) {
        auto *character = characters_.at(binding.character).get();
        auto &player =
            players_.emplace(PlayerId{binding.keyid}, WorldPlayer{character, {}}).first->second;
        player.saved_binding = true;
        controlled.push_back(character);
        player.controller = std::make_unique<PlayerCharacterController>(player.controls);
        character->set_controller(player.controller.get());
        spdlog::debug("[control] player={} character={} bound", binding.keyid, binding.character);
    }
    if (save.has_example()) {
        example_ = characters_.at(save.example()).get();
        if (example_->controller() == nullptr && save.characters().at(save.example()).patrol) {
            auto &controller = controllers_.emplace_back(
                demo::make_example_controller(continent_, ai_, controlled, example_->position()));
            example_->set_controller(controller.get());
            spdlog::debug("[ai] character={} controller=demo", example_->id().value);
        }
    }
    for (auto const &[id, character] : characters_) {
        if (!character->controller()) {
            auto const &journey = save.characters().at(id).journey.value();
            if (journey && !journey->stops.empty()) {
                std::vector<Waypoint> path;
                for (auto const &stop : journey->stops)
                    path.push_back({{stop.x, stop.y, stop.z},
                                    stop.wait_seconds,
                                    stop.sprint,
                                    stop.market,
                                    stop.sell_grain});
                auto patrol = std::make_unique<PatrolAiCharacterController>(
                    ai_, std::move(path), journey->arrival_radius);
                character->set_controller(patrol.get());
                controllers_.push_back(std::move(patrol));
            }
            else if (auto const binding = ambient_patrols_.find(id);
                     binding != ambient_patrols_.end() &&
                     (save.characters().at(id).patrol ||
                      character->party()->contract(character->id()))) {
                auto &controller = controllers_.emplace_back(std::move(patrol_controllers.at(id)));
                character->set_controller(controller.get());
                spdlog::debug("[ai] character={} controller=patrol route={}", id, binding->second);
            }
            else {
                auto &controller =
                    controllers_.emplace_back(std::make_unique<IdleAiCharacterController>(ai_));
                character->set_controller(controller.get());
                spdlog::debug("[ai] character={} controller=idle", id);
            }
            if (journey) {
                auto *patrol = dynamic_cast<PatrolAiCharacterController *>(character->controller());
                if (!patrol)
                    throw Error("character {} has no waypoint patrol", id);
                patrol->resume_at(journey->target, journey->wait_remaining);
                if (auto const &caravan = journey->caravan.value()) {
                    auto const &origin = journey->stops.front();
                    if (!continent_.location_at({origin.x, origin.z}))
                        throw Error("caravan {} has no settlement at its source", id);
                    caravans_.emplace(character->id(), *caravan);
                }
                if (std::ranges::any_of(patrol->path(),
                                        [](auto const &stop) { return stop.market != 0; }))
                    traders_.push_back(character->id());
            }
        }
        character->set_interactable(
            std::make_unique<InteractableCharacter>(character.get(), &dialogs_));
    }
    for (auto const &[id, state] : save.characters()) {
        if (state.companion_order != CompanionOrder::None) {
            auto *character = characters_.at(id).get();
            auto *party = character->party();
            party->command(this->character(*party->leader()), *character, state.companion_order);
        }
    }
    for (auto const &[id, record] : save.parties())
        parties_.at(id).formations_ = record.formations.value();
    // Local population preview. Only the small seed slot carries this marker.
    if (std::filesystem::is_regular_file(save.directory() / "population-demo") &&
        continent_.identity().id == "present" && !players_.empty() && parties_.contains(4)) {
        auto const origin = players_.begin()->second.character->position();
        std::vector<Character const *> residents;
        for (auto const *person : character_roster_)
            if (person->model_config().path.value().starts_with("builtin:resident/"))
                residents.push_back(person);
        if (residents.empty())
            throw Error("population preview requires resident models");
        std::mt19937 rng{417};
        auto const bounds = continent_.bounds();
        std::uniform_real_distribution<float> x(bounds.min.x, bounds.max.x),
            z(bounds.min.y, bounds.max.y), offset(-1, 1);
        WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
        std::uint32_t id = 500000;
        auto const initial = characters_.size();
        for (unsigned attempt = 0; characters_.size() < 100000 && attempt < 2000000; ++attempt) {
            auto const n = characters_.size() - initial;
            bool const nearby = n < 96;
            glm::vec2 const point =
                nearby ? glm::vec2{origin.x + offset(rng) * 23, origin.z + offset(rng) * 22 - 5}
                       : glm::vec2{x(rng), z(rng)};
            auto y = continent_.ground_height(point);
            if (!y || continent_.geography(point).y > .1F)
                continue;
            glm::vec3 const at{point.x, *y, point.y};
            if (!collision.can_stand(at, .3F, 1.8F))
                continue;
            if (nearby && (glm::distance(origin, at) < 4 ||
                           std::ranges::any_of(character_roster_, [&](auto const *p) {
                               return glm::distance(at, p->position()) < 1.6F;
                           })))
                continue;
            auto const &sample = *residents[rng() % residents.size()];
            while (characters_.contains(id))
                ++id;
            // A small sample travels between two real inventories. Keep
            // the seed population, party IDs and saved games independent.
            if (!nearby && n % 1000 == 0 && characters_.size() + 4 <= 100000) {
                auto stand = [&](float dx, float dz) -> std::optional<glm::vec3> {
                    auto const p = point + glm::vec2{dx, dz};
                    auto const h = continent_.ground_height(p);
                    if (!h || std::abs(*h - *y) > .25F ||
                        !collision.can_stand({p.x, *h, p.y}, .3F, 1.8F))
                        return {};
                    return glm::vec3{p.x, *h, p.y};
                };
                auto const end = stand(12, 0), escort = stand(0, -2), source = stand(12, 2),
                           sink = stand(0, 2);
                if (end && escort && source && sink) {
                    auto key = id;
                    while (parties_.contains(key))
                        ++key;
                    auto &party =
                        parties_.try_emplace(key, key, parties_.at(4).faction()).first->second;
                    auto spawn = [&](glm::vec3 position, std::string name) -> Character & {
                        while (characters_.contains(id))
                            ++id;
                        return spawn_npc(key,
                                         {.keyid = id++,
                                          .name = std::move(name),
                                          .gender = sample.gender(),
                                          .age = sample.age(),
                                          .level = 1,
                                          .model = sample.model_config(),
                                          .base_walk_speed = 1.5F},
                                         {.position = position});
                    };
                    auto &seller = spawn(*source, "Grain seller");
                    auto &buyer = spawn(*sink, "Grain buyer");
                    auto &guard = spawn(*escort, "Caravan guard");
                    auto &trader = spawn(at, "Grain trader");
                    party.restore_roster(&trader, {&guard, &seller, &buyer}, {});
                    seller.bag().add(game::grain, 20);
                    trader.bag().add(game::moneta, 10);
                    buyer.bag().add(game::moneta, 80);
                    std::vector<Waypoint> route{{at, 2, false, buyer.id().value, true},
                                                {*end, 2, false, seller.id().value, false}};
                    auto patrol =
                        std::make_unique<PatrolAiCharacterController>(ai_, std::move(route), .5F);
                    trader.set_controller(patrol.get());
                    controllers_.back() = std::move(patrol);
                    traders_.push_back(trader.id());
                    party.command(trader, guard, CompanionOrder::Follow);
                    continue;
                }
            }
            auto &npc = spawn_npc(4,
                                  {.keyid = id++,
                                   .name = std::format("Resident {}", n + 1),
                                   .gender = sample.gender(),
                                   .age = sample.age(),
                                   .level = 1,
                                   .model = sample.model_config(),
                                   .base_walk_speed = 1.45F + .25F * offset(rng)},
                                  {.position = at, .rotation = {0, 180.F * offset(rng), 0}});
            if (nearby || n % 10 == 0) {
                auto const end =
                    point + glm::vec2{offset(rng), offset(rng)} * (nearby ? 8.F : 14.F);
                auto const h = continent_.ground_height(end);
                if (!h || !collision.can_stand({end.x, *h, end.y}, .3F, 1.8F))
                    continue;
                std::vector<Waypoint> route{{.position = at, .wait_seconds = 1},
                                            {.position = {end.x, *h, end.y}, .wait_seconds = 2}};
                auto patrol =
                    std::make_unique<PatrolAiCharacterController>(ai_, std::move(route), .5F);
                npc.set_controller(patrol.get());
                controllers_.back() = std::move(patrol);
            }
        }
    }
    std::ranges::sort(traders_);
    if (campaign_) {
        update_journal();
        // Legacy contracts had no issuer. Assign a living merchant once, before play resumes.
        for (auto &quest : campaign_->journal.value()) {
            if (quest.kind != QuestKind::Bounty || quest.issuer || quest.closed())
                continue;
            auto const &camp = *parties_.at(quest.target).raid_zone();
            auto nearest = std::numeric_limits<float>::max();
            for (auto const &market : campaign_->markets) {
                auto const &vendor = character({market.vendor});
                if (vendor.dead() || !vendor.ai_controller() || quest.actor == market.vendor)
                    continue;
                auto const pos = vendor.position();
                auto const distance =
                    glm::distance(glm::vec2{camp.x, camp.z}, glm::vec2{pos.x, pos.z});
                if (distance < nearest) {
                    nearest = distance;
                    quest.issuer = market.vendor;
                }
            }
        }
    }
    spdlog::info("[world] ready continent={} characters={} players={} controllers={} elapsed_ms={}",
                 continent_.identity().id, characters_.size(), players_.size(), controllers_.size(),
                 std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started)
                     .count());
}

void GameWorld::build_world(Save const &save)
{
    // Save already proved every reference resolves, so the lookups below cannot miss: a
    // dangling keyid fails the load before this runs.
    for (auto const &entry : save.factions()) {
        auto const &record = entry.second;
        for (auto enemy : record.wars.value())
            relations_.diplomacy.push_back({record.keyid, enemy, 0, DiplomaticStatus::War});
        factions_.emplace(record.keyid, std::make_unique<Faction>(record.keyid, record.name));
    }
    for (auto const &entry : save.equipments()) {
        auto const &record = entry.second;
        equipments_.emplace(record.keyid,
                            std::make_unique<Equipment>(record.keyid, record.type,
                                                        EquipmentProperty{.armor = record.armor}));
    }
    for (auto const &entry : save.weapons()) {
        auto const &record = entry.second;
        std::unique_ptr<Weapon> weapon;
        WeaponProperty const property{.attack = record.attack,
                                      .range = record.range,
                                      .attack_duration = record.attack_duration.value()};
        // Decode the saved discriminator once; use() dispatches through the definition.
        switch (record.action.value()) {
        case WeaponAction::MeleeAttack:
            weapon = std::make_unique<MeleeWeapon>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::RangedAttack:
            weapon = std::make_unique<RangedWeapon>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::DigTerrain:
            weapon = std::make_unique<Shovel>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::MineOre:
            weapon = std::make_unique<Pickaxe>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::ChopTree:
            weapon = std::make_unique<Axe>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::Torch:
            weapon = std::make_unique<Torch>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::ToggleLight:
            weapon = std::make_unique<Flashlight>(record.keyid, property, record.model.value());
            break;
        }
        weapons_.emplace(record.keyid, std::move(weapon));
    }

    // Parties precede characters because a character record names the party it belongs to.
    for (auto const &entry : save.parties()) {
        auto const &record = entry.second;
        parties_.emplace(record.keyid, Party{record.keyid, record.faction});
    }

    for (auto const &entry : save.characters()) {
        auto const &record = entry.second;
        CharacterInit config{
            .keyid = record.keyid,
            .name = record.name,
            .gender = record.gender,
            .age = record.age,
            .party = &parties_.at(record.party),
            .level = record.level,
            .archery = record.archery.value(),
            .recruitment = record.recruitment.value(),
            .renown = record.renown.value(),
            .combat_behavior = record.combat_behavior.value(),
            .courage = record.courage.value(),
            .morale = record.morale.value(),
            .routing = record.routing.value(),
            .equipment = {},
            .main_hand = nullptr,
            .stowed_bow = record.stowed_bow.value(),
            .model = record.model.value(),
            .animation_motion = {},
        };
        config.base_walk_speed = record.base_walk_speed.value();
        config.run_speed_bonus = record.run_speed_bonus.value();
        config.settings = settings_.character;
        config.control_style = record.control_style.value();
        if (!record.movement_profile.value().empty())
            config.animation_motion = motion_profiles_.load(record.movement_profile.value());
        for (auto const &slot : record.equipment)
            config.equipment[slot.first] = equipments_.at(slot.second).get();
        if (record.main_hand)
            config.main_hand = weapons_.at(record.main_hand).get();
        scene::Transform const pose{.position = {record.x, record.y, record.z},
                                    .rotation = {0, record.body_yaw, 0}};
        config.health_lost = record.health_lost.value();
        config.attack_recovery = record.attack_recovery.value();
        config.thrust = record.thrust.value();
        config.hit_reaction = record.hit_reaction.value();
        auto character = std::make_unique<Character>(
            continent_, pose, std::move(config), record.body.value(),
            CharacterMotionSettings{settings_.physics.gravity, record.jump_height.value(),
                                    settings_.physics.max_step_seconds},
            record.crouch_amount.value(), record.proportions.value(), &terrain_);
        character->set_detained(relations_.detained(record.keyid));
        character->set_fall(record.fall.value());
        character->set_look_angles(record.look_yaw, record.look_pitch);
        character->set_flashlight_on(record.flashlight_on.value());
        character->bag() = game::Bag{record.bag_capacity};
        for (auto const &stack : record.bag)
            if (!character->bag().add(*game::find_resource(stack.keyid), stack.quantity))
                throw Error("cannot restore character {} bag", record.keyid);
        characters_.emplace(record.keyid, std::move(character));
    }

    link_party_members(save);
    if (campaign_) {
        for (auto &horse : campaign_->horses) {
            if (horse.dead())
                continue;
            auto &drive = add_mount_motion(horse);
            if (horse.rider) {
                auto &rider = character({horse.rider});
                rider.mounted_ = &drive;
                rider.transform_.position = drive.position;
                rider.set_body_yaw(horse.yaw);
            }
        }
        for (auto w : campaign_->wounded) {
            auto &patient = character({w.person});
            patient.set_wounded(true);
        }
    }
    refresh_character_roster();
}

void GameWorld::refresh_character_roster()
{
    character_roster_.clear();
    schedule_.resize(characters_.size());
    character_roster_.reserve(characters_.size());
    for (auto const &[_, character] : characters_)
        character_roster_.push_back(character.get());
    std::ranges::sort(character_roster_, {},
                      [](Character const *character) { return character->id().value; });
    roster_ids_ = std::make_shared<std::vector<std::uint32_t>>();
    roster_ids_->reserve(character_roster_.size());
    for (auto const *actor : character_roster_)
        roster_ids_->push_back(actor->id().value);
}

std::vector<std::uint32_t> &GameWorld::edit_roster_ids()
{
    columns_.clear();
    march_events_.clear();
    buckets_.clear();
    if (roster_ids_.use_count() != 1)
        roster_ids_ = std::make_shared<std::vector<std::uint32_t>>(*roster_ids_);
    return *roster_ids_;
}

Character &GameWorld::spawn_npc(std::uint32_t party_id, CharacterInit config, scene::Transform pose)
{
    auto &party = parties_.at(party_id);
    if (config.keyid == 0 || characters_.contains(config.keyid))
        throw Error("invalid or duplicate character keyid {}", config.keyid);
    if (retired_character_ids_.contains(config.keyid))
        throw Error("character keyid {} was already removed from this world", config.keyid);
    config.party = &party;
    config.settings = settings_.character;
    auto character = std::make_unique<Character>(
        continent_, pose, std::move(config), CharacterBody{},
        CharacterMotionSettings{.gravity = settings_.physics.gravity,
                                .max_step_seconds = settings_.physics.max_step_seconds},
        0, CharacterProportions{}, &terrain_);
    auto &npc = *character;
    auto controller = std::make_unique<IdleAiCharacterController>(ai_);
    npc.set_controller(controller.get());
    npc.set_interactable(std::make_unique<InteractableCharacter>(&npc, &dialogs_));
    characters_.emplace(npc.id().value, std::move(character));
    controllers_.push_back(std::move(controller));
    party.edit_members().push_back(npc.id());
    auto const index = std::ranges::lower_bound(character_roster_, npc.id().value, {},
                                                [](auto const *a) { return a->id().value; });
    auto const slot = index - character_roster_.begin();
    auto &ids = edit_roster_ids();
    ids.insert(ids.begin() + slot, npc.id().value);
    // A camp can reinforce after scheduling. Let AOI see the new pose this tick.
    schedule_.insert(schedule_.begin() + slot, Schedule{.local = true});
    character_roster_.insert(index, &npc);
    spdlog::debug("[character] spawned id={} name={} party={} controller=idle position=({},{},{})",
                  npc.id().value, npc.name(), party_id, pose.position.x, pose.position.y,
                  pose.position.z);
    return npc;
}

bool GameWorld::remove_npc(CharacterId id)
{
    auto const found = characters_.find(id.value);
    if (found == characters_.end())
        return false;
    auto &npc = *found->second;
    auto &party = *npc.party();
    if (party.leader() == id || std::ranges::any_of(players_, [&](auto const &entry) {
            return entry.second.character == &npc;
        }))
        return false;
    if (campaign_ && std::ranges::contains(campaign_->markets, id.value, &Holding::vendor))
        return false;
    for (auto const &[trader, _] : caravans_) {
        auto const *route =
            dynamic_cast<PatrolAiCharacterController const *>(character(trader).controller());
        if (route && route->path().front().market == id.value)
            return false;
    }
    if (auto &v = southfield_) {
        if (id.value == v->host || id.value == v->merchant || id.value == v->traveller ||
            id.value == v->farmer)
            return false;
        if (v->courier.value() == id.value)
            v->courier = 0;
        std::erase_if(v->quotes.value(), [&](auto const &q) { return q.person == id.value; });
        for (auto &r : v->robberies.value()) {
            if (r.finisher.value() == id.value)
                r.finisher = 0;
            std::erase_if(r.accounts.value(), [&](auto const &a) { return a.person == id.value; });
            for (auto &a : r.accounts.value())
                if (a.source == id.value)
                    a.source = 0;
        }
        std::erase_if(v->robberies.value(),
                      [&](auto const &r) { return r.trader == id.value || r.raider == id.value; });
        if (v->guest == id.value) {
            v->guest = 0;
            v->checkout = 0;
        }
    }
    if (campaign_) {
        auto &state = *campaign_;
        for (auto &horse : state.horses)
            if (horse.owner == id.value)
                horse.owner = horse.rider = 0;
        std::erase_if(state.journal.value(),
                      [&](auto const &quest) { return quest.actor == id.value; });
        std::erase_if(state.reports,
                      [&](auto &r) { return r.witness == id.value || r.subject == id.value; });
        std::erase_if(state.wounded, [&](auto &w) { return w.person == id.value; });
        for (auto &w : state.wounded)
            if (w.captor == id.value)
                w.captor = 0;
        for (auto &m : state.markets)
            if (m.owner == id.value)
                m.owner = m.harvest = m.fields = 0;
        for (auto &camp : state.camps)
            if (camp.contractor == id.value)
                camp.contractor = camp.reward = 0;
    }
    std::erase_if(arrows_, [&](auto const &a) { return a.shooter == id; });
    for (auto &site : construction_.sites)
        std::erase(site.helpers, id.value);
    retired_character_ids_.insert(id.value);
    std::erase_if(relations_.grudges,
                  [&](auto g) { return g.holder == id.value || g.target == id.value; });
    std::erase_if(relations_.duels,
                  [&](auto d) { return d.first == id.value || d.second == id.value; });
    std::erase_if(relations_.crimes, [&](auto c) { return c.offender == id.value; });
    std::erase_if(relations_.raids, [&](auto r) { return r.raider == id.value; });
    std::erase(relations_.guards, id.value);
    std::erase_if(member_threats_, [&](auto const &entry) {
        return entry.first.first == id.value || entry.first.second == id.value;
    });
    dialogs_.interrupt(npc);
    for (auto &[player_id, player] : players_)
        if (player.interaction_target == &npc)
            player.interaction_target = nullptr;
    for (auto const &controller : controllers_)
        if (auto *ai = dynamic_cast<DemoAiCharacterController *>(controller.get()))
            ai->forget_action_target(npc);
    std::erase_if(controllers_,
                  [&](auto const &controller) { return controller.get() == npc.controller(); });
    party.remove_from_formation(id);
    std::erase_if(party.contracts_, [id](auto const &c) { return c.member == id.value; });
    std::erase(party.edit_members(), id);
    std::erase(party.captives_, id);
    if (example_ == &npc)
        example_ = nullptr;
    ambient_patrols_.erase(id.value);
    std::erase(traders_, id);
    caravans_.erase(id);
    for (auto &[_, caravan] : caravans_)
        std::erase_if(caravan.bids, [id](auto const &bid) { return bid.buyer == id.value; });
    auto const index = std::ranges::find(character_roster_, &npc);
    auto const slot = index - character_roster_.begin();
    auto &ids = edit_roster_ids();
    ids.erase(ids.begin() + slot);
    schedule_.erase(schedule_.begin() + slot);
    character_roster_.erase(index);
    characters_.erase(found);
    spdlog::info("[character] removed id={} party={}", id.value, party.keyid());
    return true;
}

void GameWorld::link_party_members(Save const &save)
{
    for (auto const &entry : save.parties()) {
        auto const &record = entry.second;
        auto &party = parties_.at(record.keyid);
        std::vector<Character *> members;
        std::vector<Character *> captives;
        for (auto const member : record.members)
            members.push_back(characters_.at(member).get());
        for (auto const captive : record.captives)
            captives.push_back(characters_.at(captive).get());
        party.contracts_ = record.contracts.value();
        party.raid_zone_ = record.raid_zone.value();
        party.restore_roster(record.leader == 0 ? nullptr : characters_.at(record.leader).get(),
                             std::move(members), std::move(captives));
    }
}

Character *GameWorld::character_by_id(std::uint32_t keyid, std::string_view what) const
{
    auto const character = characters_.find(keyid);
    if (character == characters_.end())
        throw Error("{} refers to unknown character {}", what, keyid);
    return character->second.get();
}

Character *GameWorld::find_interaction_target(Character &actor,
                                              std::span<Character *const> nearby) const
{
    auto const min_alignment = settings_.interaction.min_alignment;

    Character *best = nullptr;
    float best_alignment = -1.0F;
    float best_distance_squared = 0.0F;

    for (auto *candidate : nearby) {
        if (candidate == &actor)
            continue;

        auto const *interaction = candidate->interactable();

        if (!interaction || !interaction->can_interact(actor))
            continue;

        auto const offset = candidate->position() - actor.position();

        // Use full distance to avoid preferring distant characters on other floors.
        float const distance_squared = glm::dot(offset, offset);

        // Facing is horizontal, independent of height difference.
        glm::vec3 const horizontal_offset{offset.x, 0.0F, offset.z};
        float const horizontal_distance_squared = glm::dot(horizontal_offset, horizontal_offset);

        if (horizontal_distance_squared < 1e-6F)
            continue;

        auto const direction = horizontal_offset / std::sqrt(horizontal_distance_squared);

        float const alignment = glm::dot(actor.body_heading(), direction);

        if (alignment < min_alignment)
            continue;

        bool const better =
            best == nullptr || alignment > best_alignment ||
            (alignment == best_alignment && distance_squared < best_distance_squared) ||
            (alignment == best_alignment && distance_squared == best_distance_squared &&
             candidate->id() < best->id());

        if (better) {
            best = candidate;
            best_alignment = alignment;
            best_distance_squared = distance_squared;
        }
    }

    return best;
}

ActionResult GameWorld::apply_equipment(Character &actor, EquipmentRequest const &request)
{
    auto const target = characters_.find(request.character.value);
    auto const *resource = game::find_resource(request.resource);
    if (target == characters_.end() || !resource || !actor.can_act())
        return ActionResult::Unavailable;
    auto &character = *target->second;
    bool const target_is_player = std::ranges::any_of(
        players_, [&](auto const &entry) { return entry.second.character == &character; });
    if (!actor.party()->can_manage_equipment(actor.id(), character.id(), target_is_player))
        return ActionResult::Unavailable;
    if (request.supply == EquipmentRequest::Supply::Fletch) {
        auto bag = character.bag();
        if (resource != &game::wood || !bag.remove(game::wood, 1))
            return ActionResult::Stock;
        if (!bag.add(game::arrow, 10))
            return ActionResult::Capacity;
        character.bag() = std::move(bag);
        return ActionResult::Done;
    }
    if (game::ammunition(resource->keyid)) {
        if (request.supply == EquipmentRequest::Supply::Transfer && &actor != &character) {
            auto count = std::min(10U, actor.bag().quantity_of(resource->keyid));
            if (!count)
                return ActionResult::Ammo;
            if (!character.bag().add(*resource, count))
                return ActionResult::Capacity;
            actor.bag().remove(*resource, count);
        }
        if (!character.bag().quantity_of(resource->keyid))
            return ActionResult::Ammo;
        character.prefer_ammo(resource->keyid);
        return ActionResult::Done;
    }
    bool changed = false;
    if (auto const definition = equipments_.find(resource->keyid);
        definition != equipments_.end()) {
        auto &equipment = *definition->second;
        if (request.equip)
            changed = character.equip(*resource, equipment);
        else if (auto const slot = character.loadout().slots().find(equipment.type());
                 slot != character.loadout().slots().end() &&
                 slot->second->keyid() == resource->keyid)
            changed = character.unequip(equipment.type());
    }
    else if (auto const definition = weapons_.find(resource->keyid); definition != weapons_.end()) {
        auto &weapon = *definition->second;
        if (request.equip)
            changed = character.equip(*resource, weapon);
        else if (character.loadout().main_hand_id() == resource->keyid)
            changed = character.unequip_weapon();
    }
    return changed ? ActionResult::Done : ActionResult::Unavailable;
}

std::vector<ChunkCoord> GameWorld::edit_terrain(TerrainEdit const &edit)
{
    auto candidate = terrain_;
    auto dirty = candidate.edit(continent_, edit);
    if (dirty.empty())
        return {};
    // A cut can also move material into an occupied space through collapse.
    {
        WorldCollision const after{continent_, {}, {}, &candidate};
        WorldCollision const before{continent_, {}, {}, &terrain_};
        auto blocked = [&](glm::vec3 p, CharacterBody body) {
            return !after.can_stand(p, body.half_width, body.height) &&
                   before.can_stand(p, body.half_width, body.height);
        };
        for (auto const *character : character_roster_)
            if (blocked(character->position(), character->collision_body()))
                return {};
        if (campaign_)
            for (auto &horse : campaign_->horses)
                if (!horse.dead() && !horse.rider && blocked(horse.position(), Horse::body))
                    return {};
    }
    hydrology_.reshape(continent_, candidate, terrain_);
    terrain_ = std::move(candidate);
    check_building_support();
    return dirty;
}

std::size_t GameWorld::bucket(int x, int z) const
{
    return (static_cast<unsigned>(x) * 73856093U ^ static_cast<unsigned>(z) * 19349663U) &
           (buckets_.size() - 1);
}

void GameWorld::index_characters(bool rebuild)
{
    auto const count = schedule_.size();
    if (rebuild) {
        buckets_.assign(std::bit_ceil(4 * count + 1), count);
        max_half_width_ = 0;
    }
    escorts_.clear();
    for (auto i : scheduled_) {
        auto &entry = schedule_[i];
        if (entry.guide != i)
            escorts_.push_back(i);
        max_half_width_ = std::max(max_half_width_, entry.half_width);
        auto const cell = glm::ivec2(glm::floor(entry.position / cell_size_));
        auto const b = bucket(cell.x, cell.y);
        if (!rebuild) {
            if (b == entry.bucket)
                continue;
            auto *link = &buckets_[entry.bucket];
            while (*link != i)
                link = &schedule_[*link].next;
            *link = entry.next;
        }
        entry.bucket = b;
        entry.next = buckets_[b];
        buckets_[b] = i;
    }
}

// Conservative broad phase, including distant actors skipped by movement.
// Restore roster order for equal-distance targets and coincident impacts.
std::vector<Character *> GameWorld::characters_in(GroundBounds area) const
{
    if (buckets_.empty())
        return character_roster_;
    auto const min = area.min - max_half_width_, max = area.max + max_half_width_;
    auto const low = glm::ivec2(glm::floor(min / cell_size_)),
               high = glm::ivec2(glm::floor(max / cell_size_));
    if ((double(high.x) - low.x + 1) * (double(high.y) - low.y + 1) > schedule_.size())
        return character_roster_;
    std::vector<std::size_t> candidates;
    for (int x = low.x; x <= high.x; ++x)
        for (int z = low.y; z <= high.y; ++z)
            for (auto j = buckets_[bucket(x, z)]; j < schedule_.size(); j = schedule_[j].next) {
                auto const p = schedule_[j].position;
                if (p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y &&
                    glm::ivec2(glm::floor(p / cell_size_)) == glm::ivec2{x, z})
                    candidates.push_back(j);
            }
    std::ranges::sort(candidates);
    std::vector<Character *> result;
    result.reserve(candidates.size());
    for (auto j : candidates)
        result.push_back(character_roster_[j]);
    return result;
}

WorldSnapshot GameWorld::initial_snapshot(float time_rate)
{
    schedule_characters(0, true);
    WorldSnapshot const empty;
    return capture_world(*this, time_rate, &empty);
}

void GameWorld::schedule_characters(float dt, bool initial)
{
    active_.clear();
    movement_steps_.clear();
    active_indices_.clear();
    remote_steps_.clear();
    auto const count = character_roster_.size();
    bool const terrain_changed = motion_terrain_ != terrain_;
    // A one-second route step is at most two metres. Keep contacts exact well
    // before either actor can enter melee, conversation or perception range.
    double const next = schedule_time_ + dt;
    auto const range = std::max(800.F, settings_.villager.near_distance);
    auto const chat = std::max(8.F, dialogs_.catalog().settings().start_distance + 4.F);
    cell_size_ = std::max(24.F, chat);
    if (count >= perception_batch_size && !workers_) {
        auto const cores = std::min(8U, std::thread::hardware_concurrency());
        if (cores > 1)
            workers_ = std::make_unique<BatchWorkers>(cores - 1);
    }
    // Compare actual collision geometry once, including tree landings, log
    // collection and ore respawns. The terrain snapshot shares immutable edits.
    std::vector<glm::vec3> boxes;
    for (auto const &tree : trees_)
        for (auto const &box : tree.collision_boxes()) {
            boxes.push_back(box.min);
            boxes.push_back(box.max);
        }
    for (auto const &ore : ore_nodes_) {
        boxes.push_back(ore.position());
        boxes.push_back(ore.size());
    }
    bool const geometry_changed = terrain_changed || boxes != motion_boxes_;
    ++schedule_generation_;
    bool const rebuild = buckets_.empty();
    if (rebuild || geometry_changed || dt <= 0 || dt > .1F) {
        scheduled_.resize(count);
        std::iota(scheduled_.begin(), scheduled_.end(), std::size_t{});
        for (auto *actor : character_roster_)
            actor->wake_queue_ = nullptr;
    }
    else {
        // Sleepers haven't moved. Query last tick's index at the new positions
        // before updating it, including teleports and control transfers.
        std::erase_if(scheduled_, [&](auto i) { return schedule_[i].dormant; });
        auto const prefix = scheduled_.size();
        auto wake = [&](std::size_t i) {
            if (!schedule_[i].dormant)
                return;
            schedule_[i].dormant = false;
            character_roster_[i]->wake_queue_ = nullptr;
            scheduled_.push_back(i);
        };
        for (auto i : wake_queue_)
            wake(i);
        auto nearby = [&](glm::vec2 p, float radius) {
            auto low = glm::ivec2(glm::floor((p - radius) / cell_size_));
            auto high = glm::ivec2(glm::floor((p + radius) / cell_size_));
            for (int x = low.x; x <= high.x; ++x)
                for (int z = low.y; z <= high.y; ++z)
                    for (auto j = buckets_[bucket(x, z)]; j < count; j = schedule_[j].next) {
                        if (!schedule_[j].dormant)
                            continue;
                        auto const d = schedule_[j].position - p;
                        if (glm::dot(d, d) <= radius * radius)
                            wake(j);
                    }
        };
        if (scheduled_.size() < count)
            for (auto const &[_, player] : players_) {
                auto const p = player.character->position();
                nearby({p.x, p.z}, range);
            }
        auto const awake = scheduled_.size();
        for (std::size_t k = 0; k < awake && scheduled_.size() < count; ++k) {
            auto i = scheduled_[k];
            auto const p = character_roster_[i]->position();
            if (k >= prefix || glm::vec2{p.x, p.z} != schedule_[i].position)
                nearby({p.x, p.z}, cell_size_);
        }
        auto mid = scheduled_.begin() + prefix;
        std::sort(mid, scheduled_.end());
        std::inplace_merge(scheduled_.begin(), mid, scheduled_.end());
    }
    wake_queue_.clear();
    distribute(workers_.get(), scheduled_.size(), 256, [&](std::size_t k) {
        auto i = scheduled_[k];
        auto &entry = schedule_[i];
        entry.dormant = false;
        entry.isolated = true;
        auto const &actor = *character_roster_[i];
        if (!entry.id)
            entry.id = actor.id().value;
        auto const p = actor.position();
        entry.position = {p.x, p.z};
        entry.party = actor.party();
        entry.half_width = actor.half_width();
        entry.guide = i;
        entry.marching = entry.outside = entry.due = false;
        auto const independent_walker = [](Character const &c) {
            return !c.engaged() && !c.in_formation() && c.controller() &&
                   c.controller()->allows_coarse_update();
        };
        bool const independent = independent_walker(actor);
        bool const retry = std::exchange(entry.separated, false);
        auto const *ai = independent || retry ? nullptr : actor.ai_controller();
        bool const has_orders =
            !entry.party->formations().empty() || !entry.party->selection_orders().empty();
        if (ai && !actor.engaged() && ai->companion_order() == CompanionOrder::Follow &&
            entry.party->leader() && !has_orders && actor.walk_speed() > 0) {
            auto const id = *entry.party->leader();
            auto const &leader = std::as_const(*this).character(id);
            if (independent_walker(leader) &&
                dynamic_cast<PatrolAiCharacterController const *>(leader.controller()) &&
                glm::distance(p, leader.position()) <= 6.F) {
                auto const guide = std::ranges::lower_bound(character_roster_, id, {},
                                                            [](auto const *c) { return c->id(); });
                entry.guide = static_cast<std::size_t>(guide - character_roster_.begin());
            }
        }
        entry.local =
            (!initial && dt <= 0) || dt > .1F ||
            (terrain_changed && (terrain_.overlaps(p - glm::vec3{2}, p + glm::vec3{3}) ||
                                 motion_terrain_.overlaps(p - glm::vec3{2}, p + glm::vec3{3}))) ||
            (entry.guide == i && !independent) || entry.party->raid_zone() || has_orders ||
            entry.half_width > 1.F || !actor.can_act() || actor.reacting_to_hit() ||
            !actor.on_ground() || actor.debug_flying() || actor.preparing_attack() ||
            actor.melee().active() || actor.walk_speed() > 2 || actor.running() ||
            actor.jump_pending() || actor.animation_motion() || dialogs_.find(actor) ||
            std::ranges::any_of(players_, [&](auto const &player) {
                auto const d = player.second.character->position() - p;
                return d.x * d.x + d.z * d.z <= range * range;
            });
        entry.immediate = entry.local;
        entry.asleep = !entry.local && entry.guide == i &&
                       actor.controller()->waiting_for_event() && !actor.moving() &&
                       actor.attack_recovery() == 0 && actor.stamina().current() == 1 &&
                       actor.morale().value() == 1 && actor.posture().prone() == 0 &&
                       (actor.posture().crouch() == 0 || actor.posture().crouch() == 1);
    });
    if (geometry_changed) {
        motion_terrain_ = terrain_;
        motion_boxes_ = std::move(boxes);
        ++geometry_revision_;
    }
    index_characters(rebuild);
    distribute(workers_.get(), scheduled_.size(), 256, [&](std::size_t k) {
        auto i = scheduled_[k];
        auto &entry = schedule_[i];
        entry.neighbour = false;
        if (!entry.local) {
            auto const cell = glm::ivec2(glm::floor(entry.position / cell_size_));
            for (int x = cell.x - 1; x <= cell.x + 1 && !entry.local; ++x)
                for (int z = cell.y - 1; z <= cell.y + 1 && !entry.local; ++z)
                    for (auto j = buckets_[bucket(x, z)]; j < count; j = schedule_[j].next) {
                        if (i == j)
                            continue;
                        auto const d = entry.position - schedule_[j].position;
                        auto const d2 = glm::dot(d, d);
                        // Two idle members outside conversation range do not
                        // keep one another awake. Either changing wakes both.
                        if (d2 <= cell_size_ * cell_size_ && !schedule_[j].asleep)
                            entry.isolated = false;
                        if (d2 <= chat * chat) {
                            entry.neighbour = true;
                            // A resting trader can stand beside a road. Keep a full
                            // step of clearance, including diagonal box corners.
                            auto const gap = entry.half_width + schedule_[j].half_width + .25F;
                            entry.outside |= schedule_[j].guide != entry.guide &&
                                             (!schedule_[j].asleep || d2 <= 2 * gap * gap);
                        }
                        if (d2 <= cell_size_ * cell_size_ &&
                            (entry.party != schedule_[j].party || schedule_[j].immediate)) {
                            entry.local = true;
                            break;
                        }
                    }
        }
    });
    if (!initial)
        schedule_marches(dt);
    for (auto i : scheduled_) {
        auto &entry = schedule_[i];
        auto *actor = character_roster_[i];
        if (entry.marching) {
            entry.pending = 0;
            continue;
        }
        // Spread routine decisions over simulation time, independent of tick rate.
        // Neighbours keep their collision bodies and dialogue eligibility even
        // between decisions. Only isolated walkers can use the parallel batch.
        if (entry.asleep && !entry.local && !entry.neighbour && (initial || !geometry_changed)) {
            // Calendar-driven residents must still check their wake time.
            if (entry.isolated &&
                dynamic_cast<IdleAiCharacterController const *>(actor->controller())) {
                entry.dormant = true;
                actor->sleep_slot_ = i;
                actor->wake_queue_ = &wake_queue_;
            }
            entry.pending = 0;
            continue;
        }
        if (initial)
            continue;
        auto const &guide = schedule_[entry.guide];
        if (entry.local || guide.local) {
            entry.guide = i;
            entry.local = true;
        }
        double const phase = (guide.id * 2654435769U) / 4294967296.;
        bool const due =
            entry.due || std::floor(schedule_time_ + phase) != std::floor(next + phase);
        float const elapsed = entry.pending + dt;
        entry.pending = entry.local || due ? 0.F : elapsed;
        if (entry.local || entry.neighbour) {
            active_.push_back(actor);
            active_indices_.push_back(i);
            movement_steps_.push_back(entry.local ? dt : due ? elapsed : 0.F);
        }
        else if (due)
            remote_steps_.push_back({actor, elapsed});
    }
    schedule_time_ = next;
}

void GameWorld::decide_characters(float dt, CharacterGrid &grid,
                                  std::span<CharacterObstacle> bodies)
{
    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    prepare_combat(dt, collision);
    update_formations(dt);
    ai_.player_moves_.clear();
    ai_.time_ = schedule_time_;
    // Reuse the same storage for both batches. Sleeping and marching units have no slot.
    intents_.resize(active_.size() + remote_steps_.size());
    // Independent walkers never borrow the serial combat or steering scratch.
    distribute(workers_.get(), remote_steps_.size(), 16, [&](std::size_t i) {
        auto &step = remote_steps_[i];
        intents_[active_.size() + i] = step.actor->decide(step.elapsed);
    });

    WorldCollision const steering{continent_, trees_, ore_nodes_, &terrain_, {}, &grid};
    ai_.collision_ = &collision;
    ai_.steering_ = &steering;
    // Publish player requests first, including a request stopped by contact. AI
    // reservations then accumulate in roster order against unchanged poses.
    for (std::size_t i = 0; i < active_.size(); ++i) {
        auto &actor = *active_[i];
        auto const elapsed = movement_steps_[i];
        if (actor.ai_controller() || (elapsed == 0 && dt > 0))
            continue;
        intents_[i] = actor.decide(elapsed);
        if (intents_[i].move != glm::vec2{} && !actor.reacting_to_hit() &&
            actor.party()->leader() == actor.id())
            ai_.player_moves_.emplace_back(actor.id(), intents_[i].move);
    }

    // Bound temporary storage even when the whole roster is fighting.
    bool const parallel = workers_ && contacts_.size() >= perception_batch_size;
    auto const width = parallel || contacts_.empty() ? perception_batch_size : 1U;
    if (!contacts_.empty() && observations_.size() < width)
        observations_.resize(width);
    for (std::size_t first = 0; first < active_.size(); first += width) {
        auto const n = std::min(width, active_.size() - first);
        if (!contacts_.empty()) {
            distribute(workers_.get(), n, 16, [&](std::size_t k) {
                auto const i = first + k;
                auto const &actor = *active_[i];
                auto &buffer = observations_[k];
                buffer.view = {};
                buffer.conflicts.clear();
                buffer.threats.clear();
                // A player can also keep a party conflict alive.
                if (actor.can_act() && (movement_steps_[i] > 0 || dt == 0) &&
                    (actor.ai_controller() || !conflicts_.empty() || !member_threats_.empty()))
                    gather(actor, buffer, collision);
            });
        }
        for (std::size_t k = 0; k < n; ++k) {
            if (!contacts_.empty()) {
                auto const &buffer = observations_[k];
                for (auto pair : buffer.conflicts)
                    conflicts_.at(pair).lost_contact = 0;
                for (auto pair : buffer.threats)
                    member_threats_.at(pair) = 0;
                ai_.observation_ = buffer.view;
            }
            auto const i = first + k;
            auto &actor = *active_[i];
            auto const elapsed = movement_steps_[i];
            if (!actor.ai_controller() || (elapsed == 0 && dt > 0))
                continue;
            auto const height = std::exchange(bodies[i].height, 0.F);
            intents_[i] = actor.decide(elapsed);
            bodies[i].height = height;
        }
    }
    ai_.observation_ = {};
    if (campaign_)
        decide_horses(dt, collision);
    ai_.collision_ = ai_.steering_ = nullptr;
    std::erase_if(conflicts_, [&](auto const &entry) {
        return entry.second.lost_contact >= combat_contact_seconds;
    });
}

void GameWorld::execute_characters(float delta_seconds, CharacterGrid &grid,
                                   std::span<CharacterObstacle> bodies)
{
    // All controller decisions are complete. Movement still publishes each
    // collision body in turn and escorts follow their guide's actual displacement.
    CharacterGrid const empty{{}, geometry_revision_};
    distribute(workers_.get(), remote_steps_.size(), 16, [&](std::size_t i) {
        auto const &step = remote_steps_[i];
        step.actor->execute(intents_[active_.size() + i], step.elapsed, continent_, trees_,
                            ore_nodes_, &empty, true);
    });
    for (auto &[leader, column] : columns_) {
        if (!schedule_[leader].marching)
            continue;
        for (std::size_t k = 0; k < column.members.size(); ++k) {
            auto &member = *character_roster_[column.members[k]];
            member.advance_march(continent_, column.velocity * delta_seconds, delta_seconds);
            column.positions[k] = member.position();
        }
    }
    if (campaign_)
        update_horses(delta_seconds, grid, bodies);
    for (bool following : {false, true}) {
        for (std::size_t i = 0; i < active_.size(); ++i) {
            auto &actor = *active_[i];
            if ((actor.companion_order() == CompanionOrder::Follow) != following)
                continue;
            auto *ai = actor.ai_controller();
            auto const elapsed = movement_steps_[i];
            if (elapsed == 0 && delta_seconds > 0)
                continue;
            // Exclude self and publish each resolved position before the next sweep.
            bodies[i].height = 0;
            bool const distant = std::ranges::none_of(players_, [&](auto const &entry) {
                auto const offset = entry.second.character->position() - actor.position();
                auto const distance = settings_.villager.near_distance;
                return offset.x * offset.x + offset.z * offset.z <= distance * distance;
            });
            auto const index = active_indices_[i];
            auto &entry = schedule_[index];
            std::optional<glm::vec2> march;
            auto &intent = intents_[i];
            if (entry.guide != index && elapsed > 0 && !intent.engaged && !intent.in_formation) {
                auto const &leader = *character_roster_[entry.guide];
                if (!leader.engaged()) {
                    auto const now = leader.position();
                    march = glm::vec2{now.x, now.z} - schedule_[entry.guide].position;
                }
            }
            if (intent.engaged)
                dialogs_.interrupt(actor);
            if (intent.equip_weapon &&
                !actor.equip(*game::find_resource(intent.equip_weapon),
                             *weapons_.at(intent.equip_weapon), WeaponChange::Combat))
                intent = {};
            auto const shots = actor.archery().shots();
            actor.execute(intent, elapsed, continent_, trees_, ore_nodes_, &grid, distant, march);
            if (ai && actor.archery().shots() != shots) {
                if (auto const *order = ai_.order(actor.id())) {
                    for (auto &group : actor.party()->orders())
                        if (&group == order->group)
                            group.volley =
                                std::max(0.F, settings_.character.attack_cooldown_seconds -
                                                  bow_profile(game::bow.keyid).draw_time);
                }
            }
            if (march) {
                auto const now = actor.position();
                entry.separated =
                    glm::distance(glm::vec2{now.x, now.z}, entry.position + *march) > .1F;
            }
            grid.publish(i, obstacle(actor));
        }
    }

    ai_.orders_.clear();
    for (auto &[key, party] : parties_) {
        std::erase_if(party.formations_, [](auto const &g) { return g.members.empty(); });
        std::erase_if(party.selection_orders_, [](auto const &g) { return g.members.empty(); });
    }
}

void GameWorld::advance_obstacles(float delta_seconds)
{
    for (auto &tree : trees_)
        if (tree.instance.cuts == tree.definition.cuts_required)
            tree.instance.fall_time =
                std::min(Tree::fall_duration, tree.instance.fall_time + delta_seconds);

    for (auto &node : ore_nodes_) {
        auto &state = node.instance;
        if (state.remaining || std::ranges::any_of(state.drops, [](bool v) { return v; }))
            continue;
        state.recovery += delta_seconds;
        if (state.recovery >= node.definition.respawn_seconds) {
            state.recovery = 0;
            state.produced = 0;
            ++state.round;
            // Stable per-round yield also survives save/load without another RNG stream.
            state.remaining = 1 + (node.keyid * 1664525U + state.round * 1013904223U) % 3;
        }
    }
    if (campaign_)
        for (auto &horse : campaign_->horses)
            if (horse.rider) {
                auto &rider = character({horse.rider});
                horse.place(rider.mounted_->position, rider.body_yaw());
                horse.speed = rider.horizontal_speed();
            }
}

std::span<Character *const> GameWorld::nearby_x(std::span<Character *const> by_x, float lower,
                                                float upper)
{
    auto const x = [](Character const *c) { return c->position().x; };
    auto const first = std::ranges::lower_bound(by_x, lower, {}, x);
    auto const last = std::ranges::upper_bound(first, by_x.end(), upper, {}, x);
    return {first, last};
}

std::vector<DroppedItem>::iterator GameWorld::select_pickup(WorldPlayer &player,
                                                            WorldCollision const &collision)
{
    auto &actor = *player.character;
    if (actor.dead() || actor.reacting_to_hit() || actor.debug_flying() || dialogs_.find(actor))
        return dropped_items_.end();
    float best_distance =
        player.interaction_target
            ? glm::length(player.interaction_target->position() - actor.position())
            : settings_.interaction.pickup_distance;
    for (auto const &tree : trees_) {
        if (!tree.fallen())
            continue;
        for (unsigned i = 0; i < 3; ++i) {
            if (tree.instance.collected.value()[i])
                continue;
            auto const point =
                tree.section_position(i) + glm::vec3{0, tree.definition.trunk_radius, 0};
            auto const offset = point - (actor.position() + glm::vec3{0, 0.7F, 0});
            auto const distance = glm::length(offset);
            auto const horizontal = glm::vec3{offset.x, 0, offset.z};
            if (distance > std::min(settings_.interaction.pickup_distance, best_distance) ||
                glm::length(horizontal) < 0.001F ||
                glm::dot(glm::normalize(horizontal), actor.body_heading()) <
                    settings_.interaction.min_alignment ||
                collision.segment_blocked(actor.position() + glm::vec3{0, 0.7F, 0}, point, 0,
                                          tree.keyid))
                continue;
            best_distance = distance;
            player.tree_target =
                TreeInteraction{tree.keyid,
                                tree.section_detached(i)       ? TreeInteractionAction::Collect
                                : tree.instance.pruned.value() ? TreeInteractionAction::Cut
                                                               : TreeInteractionAction::Prune,
                                i};
        }
    }
    auto pickup = dropped_items_.end();
    float best = settings_.interaction.pickup_distance;
    if (player.interaction_target)
        best =
            std::min(best, glm::length(player.interaction_target->position() - actor.position()));
    if (player.tree_target) {
        auto const &t = *std::ranges::find(trees_, player.tree_target->tree, &Tree::keyid);
        best = std::min(
            best, glm::length(t.section_position(player.tree_target->section) - actor.position()));
    }
    for (auto const &node : ore_nodes_)
        for (unsigned i = 0; i < 3; ++i) {
            if (!node.instance.drops[i])
                continue;
            auto point = node.drop_position(i);
            auto offset = point - actor.position();
            auto horizontal = glm::vec3{offset.x, 0, offset.z};
            auto distance = glm::length(offset);
            if (distance > best || glm::length(horizontal) < 0.001F ||
                glm::dot(glm::normalize(horizontal), actor.body_heading()) <
                    settings_.interaction.min_alignment ||
                collision.segment_blocked(actor.position() + glm::vec3{0, 0.7F, 0}, point, 0))
                continue;
            best = distance;
            player.ore_target = OrePickup{node.keyid, i};
        }
    for (auto item = dropped_items_.begin(); item != dropped_items_.end() && !player.pruning;
         ++item) {
        auto const &hit = item->impact.value();
        if (hit && hit->horse.value())
            continue;
        if (hit && hit->attached && characters_.contains(hit->attached) &&
            !characters_.at(hit->attached)->dead())
            continue;
        auto const point =
            hit ? item->point() -
                      glm::vec3{hit->direction[0], hit->direction[1], hit->direction[2]} * .22F
                : item->point() + glm::vec3{0, 0.08F, 0};
        auto const offset = point - actor.position();
        auto const horizontal = glm::vec3{offset.x, 0, offset.z};
        auto const distance = glm::length(offset);
        if (distance > best || (pickup != dropped_items_.end() && distance == best) ||
            (glm::length(horizontal) > actor.half_width() &&
             glm::dot(glm::normalize(horizontal), actor.body_heading()) <
                 settings_.interaction.min_alignment) ||
            collision.segment_blocked(actor.position() + glm::vec3{0, 0.7F, 0}, point, 0))
            continue;
        best = distance;
        pickup = item;
    }
    if (pickup != dropped_items_.end()) {
        player.pickup_resource = pickup->resource;
        player.ore_target.reset();
        player.tree_target.reset();
        player.interaction_target = nullptr;
    }
    return pickup;
}

std::vector<DialogPlayer>
GameWorld::process_interactions(float delta_seconds, std::span<Character *const> by_x,
                                std::multimap<PlayerId, EquipmentRequest> const &equipment_requests,
                                std::multimap<PlayerId, DropRequest> const &drop_requests)
{
    std::vector<DialogPlayer> dialog_players;
    dialog_players.reserve(players_.size());
    for (auto &[id, player] : players_) {
        auto &actor = *player.character;
        auto &input = player.controls;
        if (actor.incapacitated())
            input = {};
        if (input.proportions) {
            auto const request = *input.proportions;
            if (auto target = characters_.find(request.character.value);
                target != characters_.end())
                target->second->set_proportions(continent_, request.proportions);
            input.proportions.reset();
        }
        auto const [first, last] = equipment_requests.equal_range(id);
        for (auto request = first; request != last; ++request)
            player.feedback.show(apply_equipment(actor, request->second));
        auto const range = dialogs_.catalog().settings().start_distance;
        player.interaction_target = find_interaction_target(
            actor, nearby_x(by_x, actor.position().x - range, actor.position().x + range));
        player.tree_target.reset();
        player.ore_target.reset();
        player.pickup_resource.reset();
        WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
        auto const [drop_first, drop_last] = drop_requests.equal_range(id);
        for (auto request = drop_first; request != drop_last; ++request) {
            auto const &[character, stack] = request->second;
            auto const *resource = game::find_resource(stack.keyid);
            if (character != actor.id() || !actor.can_act() || !resource || stack.quantity == 0 ||
                stack.quantity > actor.bag().quantity_of(stack.keyid))
                continue;
            auto const feet = actor.position();
            auto const ground = collision.support_below(feet + glm::vec3{0, 0.01F, 0},
                                                        std::numeric_limits<float>::max());
            if (!ground)
                continue;
            // Allocation can fail before the already-checked removal from the bag.
            auto const fit = stack.keyid == game::iron_helmet.keyid
                                 ? std::optional{actor.half_width()}
                                 : std::nullopt;
            dropped_items_.insert(dropped_items_.end(), stack.quantity,
                                  DroppedItem{stack.keyid, {feet.x, ground->height, feet.z}, fit});
            actor.bag().remove(*resource, stack.quantity);
        }
        auto pickup = select_pickup(player, collision);
        bool const pruning_blocked =
            input.movement != glm::vec2{} || input.jump || actor.moving() || input.swing_weapon ||
            input.hold_attack || input.release_attack || actor.preparing_attack() ||
            actor.melee().active() || actor.dead() || actor.reacting_to_hit() ||
            actor.debug_flying() || dialogs_.find(actor);
        if (player.pruning) {
            auto &task = *player.pruning;
            auto &tree = *std::ranges::find(trees_, task.tree, &Tree::keyid);
            if (pruning_blocked || actor.position() != task.position ||
                actor.melee().sequence() != task.attack_sequence || tree.instance.pruned.value()) {
                player.pruning.reset();
            }
            else {
                task.elapsed += delta_seconds;
                if (task.elapsed >= Tree::prune_duration) {
                    tree.instance.pruned = true;
                    player.pruning.reset();
                    player.tree_target.reset();
                }
            }
        }
        if (southfield_)
            visit_southfield(player, delta_seconds);
        if (input.interact && pickup != dropped_items_.end()) {
            if (actor.bag().add(*game::find_resource(pickup->resource), 1)) {
                dropped_items_.erase(pickup);
                player.pickup_resource.reset();
            }
        }
        else if (input.interact && player.ore_target) {
            auto const target = *player.ore_target;
            auto &node = *std::ranges::find(ore_nodes_, target.node, &OreNode::keyid);
            if (node.instance.drops[target.drop] && actor.bag().add(game::pig_iron, 1))
                node.instance.drops[target.drop] = false;
            player.interaction_target = nullptr;
            player.tree_target.reset();
        }
        else if (input.interact && player.tree_target) {
            auto const target = *player.tree_target;
            auto &tree = *std::ranges::find(trees_, target.tree, &Tree::keyid);
            if (target.action == TreeInteractionAction::Prune && !pruning_blocked &&
                !player.pruning)
                player.pruning =
                    TreePruning{tree.keyid, actor.position(), actor.melee().sequence()};
            else if (target.action == TreeInteractionAction::Collect &&
                     !tree.instance.collected.value()[target.section] &&
                     actor.bag().add(game::wood, 1))
                tree.instance.collected.value()[target.section] = true;
            player.interaction_target = nullptr;
            player.tree_target.reset();
        }
        else if (auto *dialog = dialogs_.find(actor)) {
            if (input.interact)
                dialogs_.interrupt(actor);
            else if (auto const *offer = dialog->bounty_request(actor, input.response_index)) {
                auto const result = apply_bounty(actor, *dialog->target(), *offer, collision);
                dialog->resolve_bounty(result == ActionResult::Done);
                if (result != ActionResult::Done)
                    player.feedback.show(result);
            }
            else
                dialog->respond(actor, input.response_index);
        }
        else if (input.interact && player.interaction_target) {
            auto &target = *player.interaction_target;
            target.interactable()->interact(actor);
            if (auto *conversation = dialogs_.find(actor); campaign_ && conversation)
                discuss_bounties(*conversation, collision);
        }
        dialog_players.push_back(
            {&actor, input.view.keyboard_enabled && actor.accepts_ambient_requests()});
        input.toggle_debug_flight = false;
        input.toggle_prone = false;
        input.jump = false;
        input.swing_weapon = false;
        input.secondary_pressed = false;
        input.release_attack = false;
        input.nod = false;
        input.interact = false;
        input.response_index = -1;
        input.view.look_delta = {};
        input.view.view_changed = false;
    }
    return dialog_players;
}

double GameWorld::settle_calendar(double start_hour, float delta_seconds)
{
    advance_lodging(delta_seconds);
    if (supplied_hour_)
        supplied_hour_ = local_hour_;
    double const hours = std::max(0., local_hour_ - start_hour);
    // Recovery and stock changes must be visible at the time of each scheduled transaction.
    if (campaign_ || southfield_) {
        for (double from = start_hour; from < local_hour_;) {
            auto const day = std::floor(from / 24) * 24;
            auto to = std::min(local_hour_, day + 24);
            double service = 0;
            if (southfield_)
                for (int hour : {8, 12, 18})
                    if (from < day + hour && day + hour <= to) {
                        service = day + hour;
                        to = service;
                        break;
                    }
            if (campaign_) {
                if (!campaign_->wounded.empty())
                    for (auto const &camp : campaign_->camps) {
                        double const due = from + (24 - camp.hours);
                        if (due > from)
                            to = std::min(to, due);
                    }
                advance_campaign(from, to);
            }
            if (to == service)
                advance_southfield(to);
            from = to;
        }
        if (campaign_)
            campaign_->hour = local_hour_;
        if (southfield_) {
            southfield_->hour = local_hour_;
            update_news();
        }
    }
    return hours;
}

void GameWorld::update(float delta_seconds, std::map<PlayerId, PlayerControls> const &inputs,
                       std::multimap<PlayerId, EquipmentRequest> const &equipment_requests,
                       std::multimap<PlayerId, DropRequest> const &drop_requests)
{
    double const start_hour = local_hour_;
    local_hour_ =
        supplied_hour_.value_or(start_hour + delta_seconds / settings_.world.seconds_per_hour);
    for (auto const &[id, input] : inputs)
        players_.at(id).controls = input;
    for (auto &[id, player] : players_) {
        player.feedback.remaining = std::max(0.F, player.feedback.remaining - delta_seconds);
        if (auto command = std::exchange(player.controls.social, std::nullopt))
            player.feedback.show(apply_social(*player.character, *command));
    }
    for (auto &[id, player] : players_) {
        for (auto const &request : player.controls.formation_orders)
            player.feedback.show(issue_formation(*player.character, request));
        player.controls.formation_orders.clear();
    }
    schedule_characters(delta_seconds);
    std::vector<CharacterObstacle> bodies;
    bodies.reserve(active_.size());
    for (auto *actor : active_)
        bodies.push_back(obstacle(*actor));
    if (campaign_)
        for (auto &horse : campaign_->horses)
            if (!horse.rider && !horse.dead())
                bodies.push_back({horse.position(), Horse::radius, Horse::body.height});
    CharacterGrid grid{bodies, geometry_revision_};
    decide_characters(delta_seconds, grid, bodies);

    execute_characters(delta_seconds, grid, bodies);
    advance_obstacles(delta_seconds);
    update_arrows(delta_seconds);
    auto by_x = active_;
    auto const x = [](Character const *character) { return character->position().x; };
    std::ranges::sort(by_x, {}, x);
    resolve_attacks(by_x);
    for (auto *character : active_)
        if (character->dead() || character->reacting_to_hit())
            dialogs_.interrupt(*character);

    settle_market_visits();
    auto const hours = settle_calendar(start_hour, delta_seconds);
    auto const dialog_players =
        process_interactions(delta_seconds, by_x, equipment_requests, drop_requests);
    construct(delta_seconds);
    hydrology_.update(continent_, terrain_, delta_seconds);
    for (auto &[id, party] : parties_)
        if (!party.contracts().empty())
            party.update_service(
                hours, [this](CharacterId id) -> Character & { return character(id); }, parties_);
    dialogs_.update(delta_seconds, active_, dialog_players, by_x);
    if (campaign_)
        update_journal();
}

} // namespace lc1

namespace lc1 {

std::span<Tree const> GameWorld::trees() const
{
    return trees_;
}

Continent const &GameWorld::continent() const
{
    return continent_;
}

Character &GameWorld::player(PlayerId id)
{
    return *players_.at(id).character;
}

Character const &GameWorld::player(PlayerId id) const
{
    return *players_.at(id).character;
}

std::map<PlayerId, WorldPlayer> const &GameWorld::players() const
{
    return players_;
}

std::span<Character *const> GameWorld::characters()
{
    return character_roster_;
}

std::span<Character const *const> GameWorld::characters() const
{
    return character_roster_;
}

std::map<std::uint32_t, Party> const &GameWorld::parties() const
{
    return parties_;
}

DialogSystem const &GameWorld::dialogs() const
{
    return dialogs_;
}

Character const *GameWorld::interaction_target(PlayerId id) const
{
    return players_.at(id).interaction_target;
}

} // namespace lc1

namespace lc1 {
Character &GameWorld::character(CharacterId id)
{
    return *character_by_id(id.value, "character lookup");
}

Character const &GameWorld::character(CharacterId id) const
{
    return *character_by_id(id.value, "character lookup");
}

Faction const &GameWorld::faction(std::uint32_t id) const
{
    return *factions_.at(id);
}

bool GameWorld::transfer_control(PlayerId id, CharacterId target)
{
    auto found = characters_.find(target.value);
    if (found == characters_.end() || found->second->dead() ||
        std::ranges::any_of(players_, [&](auto const &entry) {
            return entry.first != id && entry.second.character == found->second.get();
        })) {
        spdlog::debug("[control] player={} target={} transfer rejected reason={}", id.value,
                      target.value,
                      found == characters_.end() ? "unknown-character"
                      : found->second->dead()    ? "dead-character"
                                                 : "controlled-by-another-player");
        return false;
    }
    auto *next = found->second.get();
    auto [it, joined] = players_.try_emplace(id);
    auto &player = it->second;
    if (next == player.character)
        return true;
    if (joined)
        player.controller = std::make_unique<PlayerCharacterController>(player.controls);
    else {
        player.character->set_controller(player.npc_controller);
        player = WorldPlayer{.controls = {},
                             .saved_binding = player.saved_binding,
                             .controller = std::move(player.controller)};
    }
    player.character = next;
    if (!player.saved_binding)
        player.npc_controller = next->controller();
    next->party()->remove_from_formation(next->id());
    next->set_controller(player.controller.get());
    spdlog::info("[control] player={} character={} {}", id.value, target.value,
                 joined ? "joined" : "transferred");
    return true;
}

void GameWorld::release_control(PlayerId id)
{
    auto it = players_.find(id);
    if (it == players_.end())
        return;
    auto &player = it->second;
    player.character->set_controller(player.npc_controller);
    players_.erase(it);
}

} // namespace lc1
