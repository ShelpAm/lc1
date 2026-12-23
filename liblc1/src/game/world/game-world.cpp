#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"

#include "../../batch-workers.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/interactable.hpp"
#include <atomic>
#include <bit>
#include <chrono>
#include <spdlog/spdlog.h>
#include <thread>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace lc1 {

GameWorld::~GameWorld() = default;

namespace {
void distribute(BatchWorkers *workers, std::size_t count, std::size_t stride, auto const &process)
{
    if (!workers || count <= stride) {
        for (std::size_t i = 0; i < count; ++i)
            process(i);
        return;
    }
    std::atomic_size_t cursor{};
    workers->run([&] {
        for (auto begin = cursor.fetch_add(stride, std::memory_order_relaxed); begin < count;
             begin = cursor.fetch_add(stride, std::memory_order_relaxed)) {
            for (auto i = begin; i < std::min(begin + stride, count); ++i)
                process(i);
        }
    });
}
} // namespace

GameWorld::GameWorld(Save const &save, std::filesystem::path const &dialog_catalog,
                     std::filesystem::path const &server_root,
                     std::span<ContinentBlock const> spawn_blocks, SimulationSettings settings)
    : motion_profiles_(server_root),
      continent_(Continent::load(save.continent(), server_root, spawn_blocks)), settings_(settings),
      dialogs_(dialog_catalog)
{
    load(save);
}

void GameWorld::load(Save const &save)
{
    southfield_ = save.southfield();
    local_hour_ = southfield_ ? southfield_->hour : settings_.world.initial_hour;
    auto const started = std::chrono::steady_clock::now();
    spdlog::info("[world] loading continent={} save={}", save.continent().id,
                 save.directory().string());
    if (save.continent() != continent_.identity())
        throw Error("cannot load a different continent into an existing world");
    auto lookup = [this](CharacterId id) -> Character & { return character(id); };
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
            binding.character,
            demo::make_ambient_controller(continent_, binding.route, dialogs_, lookup,
                                          {record.x, record.y, record.z}, local_hour_, near_player,
                                          settings_.villager));
        patrols.emplace(binding.character, binding.route);
    }
    terrain_ = save.terrain();
    terrain_.restore_ruins(continent_, save.ruins());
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
    remote_steps_.clear();
    schedule_.clear();
    schedule_time_ = 0;
    retired_character_ids_.clear();
    characters_.clear();
    motion_profiles_.clear();
    parties_.clear();
    weapons_.clear();
    equipments_.clear();
    factions_.clear();
    relations_ = save.relations();
    warnings_.clear();
    leader_threats_.clear();
    conflicts_.clear();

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
    definitions_ = std::move(definitions);
    std::vector<Character *> controlled;
    for (auto const &binding : save.players()) {
        auto *character = characters_.at(binding.character).get();
        auto &player =
            players_.emplace(PlayerId{binding.keyid}, WorldPlayer{character, {}}).first->second;
        controlled.push_back(character);
        auto &controller =
            controllers_.emplace_back(std::make_unique<PlayerCharacterController>(player.controls));
        character->set_controller(controller.get());
        spdlog::debug("[control] player={} character={} bound", binding.keyid, binding.character);
    }
    if (save.has_example()) {
        example_ = characters_.at(save.example()).get();
        if (example_->controller() == nullptr && save.characters().at(save.example()).patrol) {
            auto &controller = controllers_.emplace_back(demo::make_example_controller(
                continent_, dialogs_, lookup, controlled, example_->position()));
            example_->set_controller(controller.get());
            spdlog::debug("[ai] character={} controller=demo", example_->id().value);
        }
    }
    for (auto const &[id, character] : characters_) {
        if (!character->controller()) {
            if (auto const binding = ambient_patrols_.find(id);
                binding != ambient_patrols_.end() &&
                (save.characters().at(id).patrol ||
                 character->party()->contract(character->id()))) {
                auto &controller = controllers_.emplace_back(std::move(patrol_controllers.at(id)));
                character->set_controller(controller.get());
                spdlog::debug("[ai] character={} controller=patrol route={}", id, binding->second);
            }
            else {
                auto &controller = controllers_.emplace_back(
                    std::make_unique<IdleAiCharacterController>(dialogs_, lookup));
                character->set_controller(controller.get());
                spdlog::debug("[ai] character={} controller=idle", id);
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
            .equipment = {},
            .main_hand = nullptr,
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
        auto character = std::make_unique<Character>(
            continent_, pose, std::move(config), record.body.value(),
            CharacterMotionSettings{settings_.physics.gravity, record.jump_height.value(),
                                    settings_.physics.max_step_seconds},
            record.crouch_amount.value(), record.proportions.value(), &terrain_);
        character->set_look_angles(record.look_yaw, record.look_pitch);
        character->set_flashlight_on(record.flashlight_on.value());
        character->bag() = game::Bag{record.bag_capacity};
        for (auto const &stack : record.bag)
            if (!character->bag().add(*game::find_resource(stack.keyid), stack.quantity))
                throw Error("cannot restore character {} bag", record.keyid);
        characters_.emplace(record.keyid, std::move(character));
    }

    link_party_members(save);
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
    auto controller = std::make_unique<IdleAiCharacterController>(
        dialogs_, [this](CharacterId id) -> Character & { return this->character(id); });
    npc.set_controller(controller.get());
    npc.set_interactable(std::make_unique<InteractableCharacter>(&npc, &dialogs_));
    characters_.emplace(npc.id().value, std::move(character));
    controllers_.push_back(std::move(controller));
    party.members_.push_back(npc.id());
    auto const index = std::ranges::lower_bound(character_roster_, npc.id().value, {},
                                                [](auto const *a) { return a->id().value; });
    schedule_.insert(schedule_.begin() + (index - character_roster_.begin()), Schedule{});
    character_roster_.insert(index, &npc);
    spdlog::info("[character] spawned id={} name={} party={} controller=idle position=({},{},{})",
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
    if (auto &v = southfield_) {
        if (id.value == v->host || id.value == v->merchant || id.value == v->traveller ||
            id.value == v->farmer)
            return false;
        if (v->guest == id.value) {
            v->guest = 0;
            v->checkout = 0;
        }
    }
    std::erase_if(arrows_, [&](auto const &a) { return a.shooter == id; });
    retired_character_ids_.insert(id.value);
    std::erase_if(relations_.grudges,
                  [&](auto g) { return g.holder == id.value || g.target == id.value; });
    std::erase_if(relations_.duels,
                  [&](auto d) { return d.first == id.value || d.second == id.value; });
    std::erase_if(relations_.crimes, [&](auto c) { return c.offender == id.value; });
    std::erase_if(relations_.raids, [&](auto r) { return r.raider == id.value; });
    std::erase(relations_.guards, id.value);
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
    std::erase(party.members_, id);
    std::erase(party.captives_, id);
    if (example_ == &npc)
        example_ = nullptr;
    ambient_patrols_.erase(id.value);
    auto const index = std::ranges::find(character_roster_, &npc);
    schedule_.erase(schedule_.begin() + (index - character_roster_.begin()));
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
    if (target == characters_.end() || !resource || actor.dead() || actor.detained())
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
        else if (auto const slot = character.equipment().find(equipment.type());
                 slot != character.equipment().end() && slot->second->keyid() == resource->keyid)
            changed = character.unequip(equipment.type());
    }
    else if (auto const definition = weapons_.find(resource->keyid); definition != weapons_.end()) {
        auto &weapon = *definition->second;
        if (auto *ai = character.ai_controller())
            ai->stowed_bow = 0;
        if (request.equip)
            changed = character.equip(*resource, weapon);
        else if (character.main_hand() &&
                 character.main_hand()->definition().keyid() == resource->keyid)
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
        for (auto const *character : character_roster_) {
            auto const p = character->position();
            auto const body = character->collision_body();
            if (!after.can_stand(p, body.half_width, body.height) &&
                before.can_stand(p, body.half_width, body.height))
                return {};
        }
    }
    hydrology_.reshape(continent_, candidate, terrain_);
    terrain_ = std::move(candidate);
    return dirty;
}

void GameWorld::schedule_characters(float dt)
{
    active_.clear();
    movement_steps_.clear();
    remote_steps_.clear();
    auto const count = character_roster_.size();
    bool const terrain_changed = motion_terrain_ != terrain_;
    // A one-second route step is at most two metres. Keep contacts exact well
    // before either actor can enter melee, conversation or perception range.
    double const next = schedule_time_ + dt;
    auto const range = std::max(800.F, settings_.villager.near_distance);
    auto const chat = std::max(8.F, dialogs_.catalog().settings().start_distance + 4.F);
    auto const cell_size = std::max(24.F, chat);
    buckets_.assign(std::bit_ceil(4 * count + 1), count);
    auto bucket = [&](int x, int z) {
        return (static_cast<unsigned>(x) * 73856093U ^ static_cast<unsigned>(z) * 19349663U) &
               (buckets_.size() - 1);
    };
    if (count >= 4096 && !workers_) {
        auto const cores = std::min(8U, std::thread::hardware_concurrency());
        if (cores > 1)
            workers_ = std::make_unique<BatchWorkers>(cores - 1);
    }
    distribute(workers_.get(), count, 256, [&](std::size_t i) {
        auto &entry = schedule_[i];
        auto const &actor = *character_roster_[i];
        entry.id = actor.id().value;
        auto const p = actor.position();
        entry.position = {p.x, p.z};
        entry.party = actor.party();
        entry.local =
            dt <= 0 || dt > .1F ||
            (terrain_changed && (terrain_.overlaps(p - glm::vec3{2}, p + glm::vec3{3}) ||
                                 motion_terrain_.overlaps(p - glm::vec3{2}, p + glm::vec3{3}))) ||
            !actor.controller() || !actor.controller()->allows_coarse_update() ||
            entry.party->raid_zone() || !entry.party->formations().empty() ||
            actor.half_width() > 1.F || actor.dead() || actor.detained() ||
            actor.reacting_to_hit() || !actor.on_ground() || actor.debug_flying() ||
            actor.preparing_attack() || actor.attack_progress() < 1 || actor.walk_speed() > 2 ||
            actor.running() || actor.jump_pending() || actor.animation_motion() ||
            dialogs_.find(actor) || std::ranges::any_of(players_, [&](auto const &player) {
                auto const d = player.second.character->position() - p;
                return d.x * d.x + d.z * d.z <= range * range;
            });
        entry.immediate = entry.local;
    });
    for (std::size_t i = 0; i < count; ++i) {
        auto &entry = schedule_[i];
        auto const cell = glm::ivec2(glm::floor(entry.position / cell_size));
        auto const b = bucket(cell.x, cell.y);
        entry.next = buckets_[b];
        buckets_[b] = i;
    }
    distribute(workers_.get(), count, 256, [&](std::size_t i) {
        auto &entry = schedule_[i];
        entry.neighbour = false;
        if (!entry.local) {
            auto const cell = glm::ivec2(glm::floor(entry.position / cell_size));
            for (int x = cell.x - 1; x <= cell.x + 1 && !entry.local; ++x)
                for (int z = cell.y - 1; z <= cell.y + 1 && !entry.local; ++z)
                    for (auto j = buckets_[bucket(x, z)]; j < count; j = schedule_[j].next) {
                        if (i == j)
                            continue;
                        auto const d = entry.position - schedule_[j].position;
                        auto const d2 = glm::dot(d, d);
                        if (d2 <= chat * chat)
                            entry.neighbour = true;
                        if (d2 <= cell_size * cell_size &&
                            (entry.party != schedule_[j].party || schedule_[j].immediate)) {
                            entry.local = true;
                            break;
                        }
                    }
        }
    });
    for (std::size_t i = 0; i < count; ++i) {
        auto &entry = schedule_[i];
        auto *actor = character_roster_[i];
        // Spread routine decisions over simulation time, independent of tick rate.
        // Neighbours keep their collision bodies and dialogue eligibility even
        // between decisions. Only isolated walkers can use the parallel batch.
        double const phase = (entry.id * 2654435769U) / 4294967296.;
        bool const due = std::floor(schedule_time_ + phase) != std::floor(next + phase);
        float const elapsed = entry.pending + dt;
        entry.pending = entry.local || due ? 0.F : elapsed;
        if (entry.local || entry.neighbour) {
            active_.push_back(actor);
            movement_steps_.push_back(entry.local ? dt : due ? elapsed : 0.F);
        }
        else if (due)
            remote_steps_.push_back({actor, elapsed});
    }
    schedule_time_ = next;
}

void GameWorld::update_combat(float delta_seconds)
{
    std::erase_if(warnings_, [&](auto const &entry) { return entry.second <= delta_seconds; });
    for (auto &[pair, remaining] : warnings_)
        remaining -= delta_seconds;
    std::erase_if(relations_.duels, [&](auto duel) {
        auto const &a = character(CharacterId{duel.first}),
                   &b = character(CharacterId{duel.second});
        return a.dead() || b.dead() || glm::distance(a.position(), b.position()) > 16;
    });
    for (auto &crime : relations_.crimes)
        crime.sentence = std::max(0.F, crime.sentence - delta_seconds);
    for (auto *actor : active_) {
        actor->set_detained(relations_.detained(actor->id().value));
        if (auto *ai = actor->ai_controller()) {
            if (ai->stowed_bow && !ai->engaged() && !ai->in_formation())
                archer_loadout(*actor, 1000.F);
            ai->disengage();
        }
    }
    constexpr float disengage_seconds = 10;
    std::erase_if(leader_threats_, [&](auto const &entry) {
        auto [leader, attacker] = entry.first;
        if (!characters_.contains(leader) || !characters_.contains(attacker) ||
            entry.second >= disengage_seconds)
            return true;
        auto const &victim = character(CharacterId{leader});
        auto const &enemy = character(CharacterId{attacker});
        return victim.dead() || victim.detained() || enemy.dead() ||
               victim.party()->leader() != victim.id() ||
               (!enforces(enemy, victim) && !relations_.resents(attacker, leader) &&
                !relations_.resents(leader, attacker));
    });
    for (auto &[pair, elapsed] : leader_threats_)
        elapsed += delta_seconds;
    bool const peace = leader_threats_.empty() && conflicts_.empty() && relations_.duels.empty() &&
                       relations_.grudges.empty() && relations_.raids.empty() &&
                       std::ranges::none_of(relations_.crimes, [](auto c) { return c.fine > 0; }) &&
                       std::ranges::none_of(relations_.diplomacy, [](auto r) {
                           return r.status == DiplomaticStatus::War;
                       });
    if (peace && std::ranges::none_of(parties_, [](auto const &entry) {
            return entry.second.raid_zone().has_value();
        }))
        return;
    constexpr float perception = 16;
    for (auto &[pair, conflict] : conflicts_)
        conflict.lost_contact += delta_seconds;

    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    auto by_x = active_;
    auto const x = [](Character const *c) { return c->position().x; };
    std::ranges::sort(by_x, {}, x);
    for (auto *actor : active_) {
        auto *ai = actor->ai_controller();
        auto const &zone = actor->party()->raid_zone();
        if (peace && !zone)
            continue;
        if (zone && !zone->contains(actor->position()))
            continue;
        if (actor->detained() || actor->dead() || actor->party()->has_captive(actor->id()))
            continue;
        auto const behavior = actor->combat_behavior();
        Character const *target = nullptr;
        auto const leader = actor->party()->leader();
        auto const &groups = actor->party()->formations();
        auto const group = std::ranges::find_if(groups, [&](auto const &g) {
            return std::ranges::contains(g.members, actor->id().value);
        });
        bool const formed = group != groups.end();
        auto const leader_pos = formed && leader ? character(*leader).position() : glm::vec3{};
        bool supporting = false;
        float nearest = perception;
        auto it = std::ranges::lower_bound(by_x, x(actor) - perception, {}, x);
        for (; it != by_x.end() && x(*it) <= x(actor) + perception; ++it) {
            auto const *other = *it;
            if (other == actor || other->dead() || other->detained())
                continue;
            if (zone && (!zone->contains(other->position()) || other->debug_flying()))
                continue;
            float const distance = glm::distance(actor->position(), other->position());
            if (distance > perception)
                continue;
            bool const hostile = is_hostile(*actor, *other);
            bool const witness = behavior == CombatBehavior::Passive && other->reacting_to_hit();
            if (!hostile && !witness)
                continue;
            if (collision.segment_blocked(actor->eye_position(), other->eye_position(), 0))
                continue;
            auto conflict =
                conflicts_.find(std::minmax(actor->party()->keyid(), other->party()->keyid()));
            if (hostile && conflict != conflicts_.end())
                conflict->second.lost_contact = 0;
            bool const direct = hostile && threatens_leader(*actor->party(), *other);
            if (direct)
                leader_threats_.at({leader->value, other->id().value}) = 0;
            if (formed &&
                (group->routing || group->adherence.value() == FormationAdherence::Strict ||
                 group->target ||
                 !group->allows_pursuit({other->position().x, other->position().z},
                                        {leader_pos.x, leader_pos.z})))
                continue;
            if (!ai ||
                (!direct && behavior == CombatBehavior::Defensive && conflict == conflicts_.end() &&
                 !relations_.dueling(actor->id().value, other->id().value) &&
                 !relations_.resents(actor->id().value, other->id().value) &&
                 !enforces(*actor, *other) && !raiding(*actor, *other)))
                continue;
            bool const support = hostile && leader && actor->party()->has_member(actor->id()) &&
                                 (direct || (conflict != conflicts_.end() &&
                                             conflict->second.engaged_leaders.contains(*leader)));
            if (supporting && !support)
                continue;
            if ((!supporting && support) || distance < nearest ||
                (distance == nearest && (!target || other->id() < target->id()))) {
                supporting = support;
                target = other;
                nearest = distance;
            }
        }
        if (ai && (ai->stowed_bow || target) && !formed)
            archer_loadout(*actor, target ? nearest : 1000.F);
        if (!target)
            continue;
        dialogs_.interrupt(*actor);
        auto response = CombatResponse::Fight;
        if (enforces(*actor, *target))
            response = CombatResponse::Arrest;
        else if (zone || (formed && supporting)) {
            if (supporting)
                response = CombatResponse::Support;
            // Local numerical superiority matters, not the size of a distant faction.
            unsigned allies = 0, enemies = 0;
            auto near = std::ranges::lower_bound(by_x, x(actor) - perception, {}, x);
            for (; near != by_x.end() && x(*near) <= x(actor) + perception; ++near) {
                auto const &fighter = **near;
                if (fighter.dead() || fighter.detained() || fighter.debug_flying() ||
                    fighter.party()->has_captive(fighter.id()) ||
                    glm::distance(actor->position(), fighter.position()) > perception)
                    continue;
                allies += fighter.party() == actor->party();
                enemies +=
                    fighter.party() == target->party() && (zone || is_hostile(*actor, fighter));
            }
            if (enemies * 2 > allies * 3)
                response = CombatResponse::Flee;
        }
        else if (supporting)
            response = CombatResponse::Support;
        else if (behavior == CombatBehavior::Passive &&
                 !relations_.dueling(actor->id().value, target->id().value) &&
                 !raiding(*actor, *target))
            response = CombatResponse::Flee;
        if (formed && (response != CombatResponse::Flee || group->target) && actor->main_hand() &&
            actor->main_hand()->definition().kind() == WeaponKind::Ranged && actor->ammunition())
            continue; // Formation fire control resolves volleys, focus and hold fire together.
        if (response != CombatResponse::Flee && aim_bow(*actor, *target, collision))
            continue;
        ai->engage(*target, response, collision);
    }
    std::erase_if(conflicts_, [&](auto const &entry) {
        return entry.second.lost_contact >= disengage_seconds;
    });
}

void GameWorld::update(float delta_seconds, std::map<PlayerId, PlayerControls> const &inputs,
                       std::multimap<PlayerId, EquipmentRequest> const &equipment_requests,
                       std::multimap<PlayerId, DropRequest> const &drop_requests)
{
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
    update_combat(delta_seconds);
    update_formations(delta_seconds);
    // Leaders move before followers, with stable keyid order inside each phase. The player
    // participates in the first phase, so its intent is applied before followers decide.
    auto obstacle = [](Character const &actor) {
        auto body = actor.collision_body();
        return CharacterObstacle{actor.position(), body.half_width,
                                 actor.dead() || actor.debug_flying() ? 0.F : body.height};
    };
    std::vector<CharacterObstacle> bodies;
    bodies.reserve(active_.size());
    for (auto *actor : active_)
        bodies.push_back(obstacle(*actor));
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
    if (motion_terrain_ != terrain_ || boxes != motion_boxes_) {
        motion_terrain_ = terrain_;
        motion_boxes_ = std::move(boxes);
        ++geometry_revision_;
    }
    // Independent remote steps share only immutable geometry. Complete them
    // before moving any player, since residents read live player positions.
    CharacterGrid const empty{{}, geometry_revision_};
    distribute(workers_.get(), remote_steps_.size(), 16, [&](std::size_t i) {
        auto const &step = remote_steps_[i];
        step.actor->update(step.elapsed, continent_, trees_, ore_nodes_, &empty, true);
    });
    CharacterGrid grid{bodies, geometry_revision_};
    for (bool following : {false, true}) {
        for (std::size_t i = 0; i < active_.size(); ++i) {
            auto &actor = *active_[i];
            if ((actor.companion_order() == CompanionOrder::Follow) != following)
                continue;
            auto const *ai = actor.ai_controller();
            auto const elapsed =
                ai && (ai->engaged() || ai->in_formation()) ? delta_seconds : movement_steps_[i];
            if (elapsed == 0 && delta_seconds > 0)
                continue;
            // Exclude self and publish each resolved position before the next sweep.
            bodies[i].height = 0;
            bool const distant = std::ranges::none_of(players_, [&](auto const &entry) {
                auto const offset = entry.second.character->position() - actor.position();
                auto const distance = settings_.villager.near_distance;
                return offset.x * offset.x + offset.z * offset.z <= distance * distance;
            });
            actor.update(elapsed, continent_, trees_, ore_nodes_, &grid, distant);
            grid.publish(i, obstacle(actor));
        }
    }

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
    update_arrows(delta_seconds);
    auto by_x = active_;
    auto const x = [](Character const *character) { return character->position().x; };
    std::ranges::sort(by_x, {}, x);
    auto const nearby = [&](float lower, float upper) {
        auto const first = std::ranges::lower_bound(by_x, lower, {}, x);
        auto const last = std::ranges::upper_bound(first, by_x.end(), upper, {}, x);
        return std::span{first, last};
    };
    float max_half_width = 0;
    for (auto const *character : by_x)
        max_half_width = std::max(max_half_width, character->half_width());
    std::vector<Character *> attack_candidates;
    for (auto *character : active_)
        if (auto const bounds = character->attack_bounds()) {
            if (auto fill = character->take_shovel_stroke()) {
                auto const reach = character->point_direction() *
                                   character->main_hand()->definition().property().range;
                WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
                if (auto brush = collision.shovel_stroke(character->eye_position(), reach, *fill)) {
                    auto &bag = character->bag();
                    auto const &soil = game::soil;
                    bool const available =
                        *fill ? bag.quantity_of(soil.keyid) > 0
                              : bag.max_weight() - bag.total_weight() >= soil.weight;
                    if (available && !edit_terrain(*brush).empty()) {
                        if (*fill)
                            bag.remove(soil, 1);
                        else
                            bag.add(soil, 1);
                    }
                }
            }
            auto const candidates =
                nearby(bounds->min.x - max_half_width, bounds->max.x + max_half_width);
            attack_candidates.assign(candidates.begin(), candidates.end());
            std::ranges::sort(attack_candidates, {}, &Character::id);
            // Let the normal blade sweep decide which nearby trunks were actually hit.
            // Only those newly cut enter the persistent roster.
            auto const existing = trees_.size();
            auto const *held = character->main_hand();
            if (held && held->definition().action() == WeaponAction::ChopTree &&
                (character->attack_direction() == AttackDirection::Left ||
                 character->attack_direction() == AttackDirection::Right)) {
                std::uint32_t next = trees_.empty() ? 1 : trees_.back().keyid + 1;
                auto candidate = [&](glm::vec3 root, float yaw, float scale, float radius) {
                    if (terrain_.managed_tree(root))
                        return;
                    while (!next || std::ranges::find(trees_, next, &Tree::keyid) != trees_.end())
                        ++next;
                    trees_.push_back({.keyid = next++,
                                      .definition = {.trunk_radius = radius,
                                                     .scale = scale,
                                                     .yaw = yaw,
                                                     .landscape = true},
                                      .instance = {.position = {root.x, root.y, root.z}}});
                };
                visit_forest(continent_, *bounds, [&](LandscapeSite const &site) {
                    candidate(site.root(), site.a * 2.F * std::numbers::pi_v<float>, site.scale,
                              site.radius());
                    return false;
                });
                for (auto index : continent_.collision_candidates(
                         (bounds->min + bounds->max) * .5F,
                         .5F * std::max(bounds->max.x - bounds->min.x,
                                        bounds->max.y - bounds->min.y))) {
                    auto const &block = continent_.blocks()[index];
                    if (block.shape != BlockShape::TreeTrunk || block.max.x < bounds->min.x ||
                        block.min.x > bounds->max.x || block.max.z < bounds->min.y ||
                        block.min.z > bounds->max.y)
                        continue;
                    auto root = trunk_position(block);
                    candidate(root, trunk_yaw(root), 1.F, (block.max.x - block.min.x) * .5F);
                }
            }
            character->resolve_attack(
                attack_candidates, continent_, trees_, ore_nodes_,
                [&](Character &victim, float damage) { resolve_hit(*character, victim, damage); });
            auto const pending = std::span{trees_}.subspan(existing);
            if (pending.empty())
                continue;
            auto const missed = std::ranges::remove_if(
                pending, [](Tree const &tree) { return !tree.instance.cuts; });
            trees_.resize(trees_.size() - missed.size());
            if (trees_.size() == existing)
                continue;
            for (auto &tree : std::span{trees_}.subspan(existing)) {
                auto &offsets = tree.instance.ground_offsets.value();
                for (unsigned section = 0; section < offsets.size(); ++section) {
                    auto const p = tree.section_position(section);
                    if (auto ground = continent_.exterior({p.x, p.z}))
                        offsets[section] = ground->height - tree.position().y;
                }
            }
            terrain_.sync_tree_roots(trees_);
        }
    for (auto *character : active_)
        if (character->dead() || character->reacting_to_hit())
            dialogs_.interrupt(*character);

    double skipped_hours = 0;
    if (southfield_) {
        for (auto &[id, p] : players_) {
            if (!p.sleep_hit)
                continue;
            auto const &actor = *p.character;
            if (actor.hit_sequence() != *p.sleep_hit || actor.dead() || actor.detained() ||
                actor.moving() || p.controls.interact || actor.id().value != southfield_->guest) {
                p.sleep_hit.reset();
                continue;
            }
            skipped_hours =
                std::clamp(southfield_->checkout - local_hour_, 0., double(delta_seconds));
            local_hour_ += skipped_hours;
            if (local_hour_ >= southfield_->checkout)
                p.sleep_hit.reset();
        }
        advance_southfield();
    }
    // Resolve each player's actions in stable player-id order, then advance dialogue once.
    std::vector<DialogPlayer> dialog_players;
    dialog_players.reserve(players_.size());
    for (auto &[id, player] : players_) {
        auto &actor = *player.character;
        auto &input = player.controls;
        if (actor.detained())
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
            actor, nearby(actor.position().x - range, actor.position().x + range));
        player.tree_target.reset();
        player.ore_target.reset();
        player.pickup_resource.reset();
        WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
        auto const [drop_first, drop_last] = drop_requests.equal_range(id);
        for (auto request = drop_first; request != drop_last; ++request) {
            auto const &[character, stack] = request->second;
            auto const *resource = game::find_resource(stack.keyid);
            if (character != actor.id() || actor.dead() || actor.detained() || !resource ||
                stack.quantity == 0 || stack.quantity > actor.bag().quantity_of(stack.keyid))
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
        if (!actor.dead() && !actor.reacting_to_hit() && !actor.debug_flying() &&
            !dialogs_.find(actor)) {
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
                        collision.segment_blocked(actor.position() + glm::vec3{0, 0.7F, 0}, point,
                                                  0, tree.keyid))
                        continue;
                    best_distance = distance;
                    player.tree_target = TreeInteraction{
                        tree.keyid,
                        tree.section_detached(i)       ? TreeInteractionAction::Collect
                        : tree.instance.pruned.value() ? TreeInteractionAction::Cut
                                                       : TreeInteractionAction::Prune,
                        i};
                }
            }
        }
        auto pickup = dropped_items_.end();
        if (!actor.dead() && !actor.reacting_to_hit() && !actor.debug_flying() &&
            !dialogs_.find(actor)) {
            float best = settings_.interaction.pickup_distance;
            if (player.interaction_target)
                best = std::min(
                    best, glm::length(player.interaction_target->position() - actor.position()));
            if (player.tree_target) {
                auto const &t = *std::ranges::find(trees_, player.tree_target->tree, &Tree::keyid);
                best = std::min(best, glm::length(t.section_position(player.tree_target->section) -
                                                  actor.position()));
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
                        collision.segment_blocked(actor.position() + glm::vec3{0, 0.7F, 0}, point,
                                                  0))
                        continue;
                    best = distance;
                    player.ore_target = OrePickup{node.keyid, i};
                }
            for (auto item = dropped_items_.begin();
                 item != dropped_items_.end() && !player.pruning; ++item) {
                auto const &hit = item->impact.value();
                if (hit && hit->attached && characters_.contains(hit->attached) &&
                    !characters_.at(hit->attached)->dead())
                    continue;
                auto const point =
                    hit ? item->point() -
                              glm::vec3{hit->direction[0], hit->direction[1], hit->direction[2]} *
                                  .22F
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
        }
        bool const pruning_blocked =
            input.movement != glm::vec2{} || input.jump || actor.moving() || input.swing_weapon ||
            input.hold_attack || input.release_attack || actor.preparing_attack() ||
            actor.attack_progress() < 1 || actor.dead() || actor.reacting_to_hit() ||
            actor.debug_flying() || dialogs_.find(actor);
        if (player.pruning) {
            auto &task = *player.pruning;
            auto &tree = *std::ranges::find(trees_, task.tree, &Tree::keyid);
            if (pruning_blocked || actor.position() != task.position ||
                actor.attack_sequence() != task.attack_sequence || tree.instance.pruned.value()) {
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
                player.pruning = TreePruning{tree.keyid, actor.position(), actor.attack_sequence()};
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
            else
                dialog->respond(actor, input.response_index);
        }
        else if (input.interact && player.interaction_target) {
            player.interaction_target->interactable()->interact(actor);
        }
        dialog_players.push_back(
            {&actor, input.view.keyboard_enabled && actor.accepts_ambient_requests()});
        input.toggle_debug_flight = false;
        input.toggle_prone = false;
        input.jump = false;
        input.swing_weapon = false;
        input.fill_soil = false;
        input.release_attack = false;
        input.nod = false;
        input.interact = false;
        input.response_index = -1;
        input.view.look_delta = {};
        input.view.view_changed = false;
    }
    hydrology_.update(continent_, terrain_, delta_seconds);
    for (auto &[id, party] : parties_)
        if (!party.contracts().empty())
            party.update_service(
                delta_seconds / settings_.world.seconds_per_hour + skipped_hours,
                [this](CharacterId id) -> Character & { return character(id); }, parties_);
    dialogs_.update(delta_seconds, active_, dialog_players);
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
    auto &player = players_.at(id);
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
    if (next == player.character)
        return true;
    auto const previous = player.character->id();
    auto *controller = player.character->controller();
    player.character->set_controller(nullptr);
    next->party()->remove_from_formation(next->id());
    next->set_controller(controller);
    player.character = next;
    player.feedback = {};
    player.service.reset();
    player.sleep_hit.reset();
    player.controls = {};
    player.interaction_target = nullptr;
    player.tree_target.reset();
    player.pickup_resource.reset();
    player.pruning.reset();
    spdlog::info("[control] player={} transferred from={} to={}", id.value, previous.value,
                 target.value);
    return true;
}

} // namespace lc1
