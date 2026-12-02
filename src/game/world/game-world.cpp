#include "lc1/game/world/game-world.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/interactable.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace lc1 {
namespace {
void resolve_character_motion(CharacterConfig &config, std::filesystem::path const &asset_root)
{
    config.animation_motion = load_animation_motion(config.model, asset_root);
    config.attack_animation_duration =
        config.animation_motion &&
                (*config.animation_motion)[CharacterAnimation::Attack].duration > 0
            ? (*config.animation_motion)[CharacterAnimation::Attack].duration
            : configured_animation_duration(config.model,
                                            config.model.animation_name(CharacterAnimation::Attack),
                                            asset_root);
}

template <typename Map, typename Value>
void insert_unique(Map &map, std::uint32_t keyid, Value value, std::string_view kind)
{
    if (!map.try_emplace(keyid, std::move(value)).second)
        fail("duplicate {} keyid {}", kind, keyid);
}

} // namespace

GameWorld::GameWorld(Save const &save, std::filesystem::path const &dialog_catalog,
                     std::filesystem::path const &asset_root)
    : asset_root_(asset_root), setup_(demo::world_setup(save.continent())), dialogs_(dialog_catalog)
{
    load(save);
}

void GameWorld::load(Save const &save)
{
    if (save.continent() != setup_.continent.identity())
        fail("cannot load a different continent into an existing world");
    if (save.has_example() && save.characters().at(save.example()).patrol && !setup_.example_patrol)
        fail("saved patrol requires a scenario route");
    std::map<std::uint32_t, std::string> patrols;
    for (auto const &binding : save.ambient_patrols()) {
        if (!setup_.ambient_routes.contains(binding.route))
            fail("character {} refers to unknown ambient patrol '{}' on continent '{}'",
                 binding.character, binding.route, save.continent().id);
        patrols.emplace(binding.character, binding.route);
    }
    ambient_patrols_ = std::move(patrols);
    // Release participant and roster borrows before destroying their owners.
    dialogs_.reset();
    controllers_.clear();
    players_.clear();
    example_ = nullptr;
    character_roster_.clear();
    retired_character_ids_.clear();
    characters_.clear();
    parties_.clear();
    weapons_.clear();
    equipments_.clear();
    factions_.clear();

    build_world(save);
    std::vector<Character *> controlled;
    for (auto const &binding : save.players()) {
        auto *character = character_by_id(binding.character, "player binding");
        auto &player =
            players_.emplace(PlayerId{binding.keyid}, WorldPlayer{character, {}}).first->second;
        controlled.push_back(character);
        auto &controller =
            controllers_.emplace_back(std::make_unique<PlayerCharacterController>(player.controls));
        character->set_controller(controller.get());
    }
    auto lookup = [this](CharacterId id) -> Character & { return character(id); };
    if (save.has_example()) {
        example_ = character_by_id(save.example(), "AI example");
        if (example_->controller() == nullptr && setup_.example_patrol &&
            save.characters().at(save.example()).patrol) {
            auto const &patrol = *setup_.example_patrol;
            auto &controller =
                controllers_.emplace_back(std::make_unique<DemoAiCharacterController>(
                    dialogs_, lookup, controlled, patrol.route, patrol.arrival_radius,
                    patrol.resume_nearest ? std::optional{example_->position()} : std::nullopt));
            example_->set_controller(controller.get());
        }
    }
    for (auto const &[id, character] : characters_) {
        if (!character->controller()) {
            if (auto const binding = ambient_patrols_.find(id);
                binding != ambient_patrols_.end() && save.characters().at(id).patrol) {
                auto const &patrol = setup_.ambient_routes.at(binding->second);
                auto &controller =
                    controllers_.emplace_back(std::make_unique<PatrolAiCharacterController>(
                        dialogs_, lookup, patrol.route, patrol.arrival_radius,
                        patrol.resume_nearest ? std::optional{character->position()}
                                              : std::nullopt));
                character->set_controller(controller.get());
            }
            else {
                auto &controller = controllers_.emplace_back(
                    std::make_unique<IdleAiCharacterController>(dialogs_, lookup));
                character->set_controller(controller.get());
            }
        }
        character->set_interactable(
            std::make_unique<InteractableCharacter>(character.get(), &dialogs_));
    }
    for (auto const &[id, state] : save.characters()) {
        if (state.companion_order != CompanionOrder::None) {
            auto *character = character_by_id(id, "companion order");
            auto *party = character->config().party;
            party->command(this->character(*party->leader()), *character, state.companion_order);
        }
    }
}

void GameWorld::build_world(Save const &save)
{
    // Save already proved every reference resolves, so the lookups below cannot miss: a
    // dangling keyid fails the load before this runs.
    for (auto const &entry : save.factions()) {
        auto const &record = entry.second;
        insert_unique(factions_, record.keyid, std::make_unique<Faction>(record.keyid, record.name),
                      "faction");
    }
    for (auto const &entry : save.equipments()) {
        auto const &record = entry.second;
        insert_unique(equipments_, record.keyid,
                      std::make_unique<Equipment>(record.keyid, record.type,
                                                  EquipmentProperty{.armor = record.armor}),
                      "equipment");
    }
    for (auto const &entry : save.weapons()) {
        auto const &record = entry.second;
        std::unique_ptr<Weapon> weapon;
        auto const duration = configured_animation_duration(
            record.model.value(), record.model.value().action_animation.value(), asset_root_);
        WeaponProperty const property{.attack = record.attack,
                                      .range = record.range,
                                      .attack_duration =
                                          duration > 0 ? duration : combat::swing_duration};
        // Decode the saved discriminator once; use() dispatches through the definition.
        switch (record.action.value()) {
        case WeaponAction::MeleeAttack:
            weapon = std::make_unique<MeleeWeapon>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::RangedAttack:
            weapon = std::make_unique<RangedWeapon>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::Torch:
            weapon = std::make_unique<Torch>(record.keyid, property, record.model.value());
            break;
        case WeaponAction::ToggleLight:
            weapon = std::make_unique<Flashlight>(record.keyid, property, record.model.value());
            break;
        }
        insert_unique(weapons_, record.keyid, std::move(weapon), "weapon");
    }

    // Parties precede characters because a character record names the party it belongs to.
    for (auto const &entry : save.parties()) {
        auto const &record = entry.second;
        insert_unique(parties_, record.keyid, Party{record.keyid, record.faction}, "party");
    }

    for (auto const &entry : save.characters()) {
        auto const &record = entry.second;
        CharacterConfig config{
            .keyid = record.keyid,
            .name = record.name,
            .sex = record.sex,
            .age = record.age,
            .party = &parties_.at(record.party),
            .level = record.level,
            .equipment = {},
            .main_hand = nullptr,
            .model = record.model.value(),
            .animation_motion = {},
        };
        config.base_walk_speed = record.base_walk_speed.value();
        config.run_speed_bonus = record.run_speed_bonus.value();
        resolve_character_motion(config, asset_root_);
        for (auto const &slot : record.equipment)
            config.equipment[slot.first] = equipments_.at(slot.second).get();
        if (record.main_hand)
            config.main_hand = weapons_.at(record.main_hand).get();
        scene::Transform const pose{.position = {record.x, record.y, record.z},
                                    .rotation = {0, record.body_yaw, 0}};
        config.health_lost = record.health_lost.value();
        auto character = std::make_unique<Character>(
            setup_.continent, pose, std::move(config), record.body.value(),
            CharacterMotionSettings{.jump_height = record.jump_height.value()},
            record.crouch_amount.value(), record.proportions.value());
        character->set_look_angles(record.look_yaw, record.look_pitch);
        character->set_flashlight_on(record.flashlight_on.value());
        character->bag() = game::Bag{record.bag_capacity};
        for (auto const &stack : record.bag)
            if (!character->bag().add(*game::find_resource(stack.keyid), stack.quantity))
                fail("cannot restore character {} bag", record.keyid);
        insert_unique(characters_, record.keyid, std::move(character), "character");
    }

    link_party_members(save);
    refresh_character_roster();
}

void GameWorld::refresh_character_roster()
{
    character_roster_.clear();
    character_roster_.reserve(characters_.size());
    for (auto const &[_, character] : characters_)
        character_roster_.push_back(character.get());
    std::ranges::sort(character_roster_, {},
                      [](Character const *character) { return character->config().keyid; });
}

Character &GameWorld::spawn_npc(std::uint32_t party_id, CharacterConfig config,
                                scene::Transform pose)
{
    auto &party = parties_.at(party_id);
    if (config.keyid == 0 || characters_.contains(config.keyid))
        fail("invalid or duplicate character keyid {}", config.keyid);
    if (retired_character_ids_.contains(config.keyid))
        fail("character keyid {} was already removed from this world", config.keyid);
    config.party = &party;
    resolve_character_motion(config, asset_root_);
    auto character = std::make_unique<Character>(setup_.continent, pose, std::move(config));
    auto &npc = *character;
    auto controller = std::make_unique<IdleAiCharacterController>(
        dialogs_, [this](CharacterId id) -> Character & { return this->character(id); });
    npc.set_controller(controller.get());
    npc.set_interactable(std::make_unique<InteractableCharacter>(&npc, &dialogs_));
    controllers_.reserve(controllers_.size() + 1);
    party.members_.reserve(party.members_.size() + 1);
    character_roster_.reserve(characters_.size() + 1);
    characters_.emplace(npc.id().value, std::move(character));
    controllers_.push_back(std::move(controller));
    party.members_.push_back(npc.id());
    refresh_character_roster();
    return npc;
}

bool GameWorld::remove_npc(CharacterId id)
{
    auto const found = characters_.find(id.value);
    if (found == characters_.end())
        return false;
    auto &npc = *found->second;
    auto &party = *npc.config().party;
    if (party.leader() == id || std::ranges::any_of(players_, [&](auto const &entry) {
            return entry.second.character == &npc;
        }))
        return false;
    retired_character_ids_.insert(id.value);
    dialogs_.interrupt(npc);
    for (auto &[player_id, player] : players_)
        if (player.interaction_target == &npc)
            player.interaction_target = nullptr;
    for (auto const &controller : controllers_)
        if (auto *ai = dynamic_cast<DemoAiCharacterController *>(controller.get()))
            ai->forget_action_target(npc);
    std::erase_if(controllers_,
                  [&](auto const &controller) { return controller.get() == npc.controller(); });
    std::erase(party.members_, id);
    std::erase(party.captives_, id);
    if (example_ == &npc)
        example_ = nullptr;
    ambient_patrols_.erase(id.value);
    characters_.erase(found);
    refresh_character_roster();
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
            members.push_back(character_by_id(member, "party member"));
        for (auto const captive : record.captives)
            captives.push_back(character_by_id(captive, "party captive"));
        party.restore_roster(record.leader == 0 ? nullptr
                                                : character_by_id(record.leader, "party leader"),
                             std::move(members), std::move(captives));
    }
}

Character *GameWorld::character_by_id(std::uint32_t keyid, std::string_view what) const
{
    auto const character = characters_.find(keyid);
    if (character == characters_.end())
        fail("{} refers to unknown character {}", what, keyid);
    return character->second.get();
}

Character *GameWorld::find_interaction_target(Character &actor,
                                              std::span<Character *const> nearby) const
{
    constexpr float min_alignment = 0.70710678F;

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

void GameWorld::apply_equipment(Character &actor, EquipmentRequest const &request)
{
    auto const target = characters_.find(request.character.value);
    auto const *resource = game::find_resource(request.resource);
    if (target == characters_.end() || !resource || actor.dead())
        return;
    auto &character = *target->second;
    bool const target_is_player = std::ranges::any_of(
        players_, [&](auto const &entry) { return entry.second.character == &character; });
    if (!actor.config().party->can_manage_equipment(actor.id(), character.id(), target_is_player))
        return;
    if (auto const definition = equipments_.find(resource->keyid);
        definition != equipments_.end()) {
        auto &equipment = *definition->second;
        if (request.equip)
            character.equip(*resource, equipment);
        else if (auto const slot = character.config().equipment.find(equipment.type());
                 slot != character.config().equipment.end() &&
                 slot->second->keyid() == resource->keyid)
            character.unequip(equipment.type());
    }
    else if (auto const definition = weapons_.find(resource->keyid); definition != weapons_.end()) {
        auto &weapon = *definition->second;
        if (request.equip)
            character.equip(*resource, weapon);
        else if (character.config().main_hand &&
                 character.config().main_hand->keyid() == resource->keyid)
            character.unequip_weapon();
    }
}

void GameWorld::update(float delta_seconds, std::map<PlayerId, PlayerControls> const &inputs,
                       std::multimap<PlayerId, EquipmentRequest> const &equipment_requests)
{
    for (auto const &[id, input] : inputs)
        players_.at(id).controls = input;
    // Leaders move before followers, with stable keyid order inside each phase. The player
    // participates in the first phase, so its intent is applied before followers decide.
    for (auto *character : character_roster_)
        if (character->companion_order() != CompanionOrder::Follow)
            character->update(delta_seconds, setup_.continent);
    for (auto *character : character_roster_)
        if (character->companion_order() == CompanionOrder::Follow)
            character->update(delta_seconds, setup_.continent);

    auto by_x = character_roster_;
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
    for (auto *character : character_roster_)
        if (auto const bounds = character->attack_x_bounds()) {
            auto const candidates = nearby(bounds->x - max_half_width, bounds->y + max_half_width);
            attack_candidates.assign(candidates.begin(), candidates.end());
            std::ranges::sort(attack_candidates, {}, &Character::id);
            character->resolve_attack(attack_candidates, setup_.continent);
        }
    for (auto *character : character_roster_)
        if (character->dead() || character->reacting_to_hit())
            dialogs_.interrupt(*character);

    // Resolve each player's actions in stable player-id order, then advance dialogue once.
    std::vector<DialogPlayer> dialog_players;
    dialog_players.reserve(players_.size());
    for (auto &[id, player] : players_) {
        auto &actor = *player.character;
        auto &input = player.controls;
        if (input.proportions) {
            auto const request = *input.proportions;
            if (auto target = characters_.find(request.character.value);
                target != characters_.end())
                target->second->set_proportions(setup_.continent, request.proportions);
            input.proportions.reset();
        }
        auto const [first, last] = equipment_requests.equal_range(id);
        for (auto request = first; request != last; ++request)
            apply_equipment(actor, request->second);
        auto const range = dialogs_.catalog().settings().start_distance;
        player.interaction_target = find_interaction_target(
            actor, nearby(actor.position().x - range, actor.position().x + range));
        if (auto *dialog = dialogs_.find(actor)) {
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
        input.nod = false;
        input.interact = false;
        input.response_index = -1;
        input.view.look_delta = {};
        input.view.view_changed = false;
    }
    dialogs_.update(delta_seconds, character_roster_, dialog_players);
}

} // namespace lc1

namespace lc1 {

Continent const &GameWorld::continent() const
{
    return setup_.continent;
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
        }))
        return false;
    auto *next = found->second.get();
    if (next == player.character)
        return true;
    auto *controller = player.character->controller();
    player.character->set_controller(nullptr);
    next->set_controller(controller);
    player.character = next;
    player.controls = {};
    player.interaction_target = nullptr;
    return true;
}

} // namespace lc1
