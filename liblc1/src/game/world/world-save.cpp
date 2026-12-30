#include "lc1/game/world/world-save.hpp"

#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>

namespace lc1 {

SerializedCharacter serialize_character(Character const &character)
{
    auto const position = character.position();
    auto const *ai = character.ai_controller();
    SerializedCharacter record{.keyid = character.id().value,
                               .name = character.name(),
                               .gender = character.gender(),
                               .age = character.age(),
                               .party = character.party()->keyid(),
                               .level = character.level(),
                               .archery = character.archery().skill(),
                               .recruitment = character.recruitment(),
                               .renown = character.renown(),
                               .combat_behavior = character.combat_behavior(),
                               .courage = character.morale().courage(),
                               .morale = character.morale().value(),
                               .routing = character.morale().routing(),
                               .equipment = {},
                               .main_hand = character.loadout().main_hand_id().value_or(0),
                               .stowed_bow = character.loadout().stowed_bow(character.bag()),
                               .model = character.model_config(),
                               .movement_profile = character.animation_motion()
                                                       ? character.animation_motion()->id
                                                       : std::string{},
                               .control_style = character.control_style(),
                               .body = character.body(),
                               .proportions = character.proportions(),
                               .base_walk_speed = character.base_walk_speed(),
                               .run_speed_bonus = character.run_speed_bonus(),
                               .stride_scale = character.stride_scale(),
                               .jump_height = character.jump_height(),
                               .x = position.x,
                               .y = position.y,
                               .z = position.z,
                               .body_yaw = character.body_yaw(),
                               .look_yaw = character.look_yaw(),
                               .look_pitch = character.look_pitch(),
                               .patrol = ai && ai->patrolling(),
                               .attack_recovery = ai ? character.attack_recovery() : 0.F,
                               .thrust = ai ? character.melee_checkpoint() : std::nullopt,
                               .hit_reaction = ai ? character.remaining_reaction() : 0.F,
                               .fall = character.fall(),
                               .companion_order = character.companion_order(),
                               .bag_capacity = character.bag().max_weight(),
                               .bag = {},
                               .health_lost = character.health().lost(),
                               .flashlight_on = character.flashlight_on(),
                               .crouch_amount = character.posture().crouch()};
    for (auto const &[slot, equipment] : character.loadout().slots())
        record.equipment.emplace(slot, equipment->keyid());
    for (auto const &[keyid, quantity] : character.bag().quantities())
        record.bag.push_back({keyid, quantity});
    std::ranges::sort(record.bag, {}, &SerializedResourceStack::keyid);
    return record;
}

SerializedParty serialize_party(Party const &party)
{
    SerializedParty record{.keyid = party.keyid(),
                           .faction = party.faction(),
                           .leader = party.leader() ? party.leader()->value : 0,
                           .members = {},
                           .captives = {},
                           .contracts = party.contracts(),
                           .formations = party.formations(),
                           .raid_zone = party.raid_zone()};
    for (auto member : party.members())
        record.members.push_back(member.value);
    for (auto captive : party.captives())
        record.captives.push_back(captive.value);
    return record;
}

SerializedWorld GameWorld::snapshot() const
{
    SerializedWorld world{
        .continent = continent_.identity(),
        .session = {.players = {}, .example = example_ ? example_->id().value : 0},
        .factions = {},
        .equipments = {},
        .weapons = {},
        .parties = {},
        .characters = {}};
    if (!southfield_ && !campaign_ && local_hour_ != settings_.world.initial_hour)
        world.session.world_hours = local_hour_;
    world.session.campaign = campaign_;
    world.session.southfield = southfield_;
    world.session.relations = relations_;
    world.session.terrain = terrain_.records();
    world.session.ruins = terrain_.ruins();
    if (!hydrology_.pristine())
        world.session.water = hydrology_.save();
    world.session.construction = construction_;
    world.session.trees = trees_;
    world.session.ore_nodes = ore_nodes_;
    world.session.dropped_items = dropped_items_;
    std::map<CharacterId, CharacterController const *> suspended;
    for (auto const &[id, player] : players_) {
        if (!player.saved_binding)
            suspended.emplace(player.character->id(), player.npc_controller);
        else
            world.session.players.push_back({id.value, player.character->id().value});
    }
    for (auto const &[id, faction] : factions_)
        world.factions.push_back({.keyid = id, .name = faction->name()});
    for (auto const &[id, equipment] : equipments_)
        world.equipments.push_back(
            {.keyid = id, .type = equipment->type(), .armor = equipment->property().armor});
    for (auto const &[id, weapon] : weapons_)
        world.weapons.push_back({.keyid = id,
                                 .attack = weapon->definition().property().attack,
                                 .range = weapon->definition().property().range,
                                 .attack_duration = weapon->definition().property().attack_duration,
                                 .model = weapon->definition().model_config(),
                                 .action = weapon->definition().action()});
    for (auto const &[_, party] : parties_)
        world.parties.push_back(serialize_party(party));
    for (std::size_t index = 0; index < character_roster_.size(); ++index) {
        auto const *character = character_roster_[index];
        auto &record = world.characters.emplace_back(serialize_character(*character));
        if (auto found = ambient_patrols_.find(character->id().value);
            found != ambient_patrols_.end())
            record.patrol_route = found->second;
        if (auto &strike = record.thrust.value(); strike)
            std::erase_if(strike->victims, [&](auto id) { return !characters_.contains(id); });
        // A network seat is temporary. Preserve the NPC's assignment across a save.
        auto controller = character->controller();
        if (auto found = suspended.find(character->id()); found != suspended.end()) {
            controller = found->second;
            if (auto ai = dynamic_cast<AiCharacterController const *>(controller)) {
                record.patrol = ai->patrolling();
                record.companion_order = ai->companion_order().value_or(CompanionOrder::None);
            }
        }
        if (record.patrol && character != example_) {
            if (auto const *patrol =
                    dynamic_cast<PatrolAiCharacterController const *>(controller)) {
                Journey state{static_cast<std::uint32_t>(patrol->target()),
                              patrol->wait_remaining(),
                              patrol->arrival_radius(),
                              {}};
                // Time spent waiting between coarse decisions has already
                // passed. Never reload a completed visit as a fresh arrival.
                if (state.wait_remaining > 0) {
                    state.wait_remaining =
                        std::max(0.F, state.wait_remaining - schedule_[index].pending);
                    if (state.wait_remaining == 0)
                        state.target =
                            static_cast<std::uint32_t>((state.target + 1) % patrol->path().size());
                }
                if (record.patrol_route.value().empty())
                    for (auto const &stop : patrol->path())
                        state.stops.push_back({stop.position.x, stop.position.y, stop.position.z,
                                               stop.wait_seconds, stop.sprint,
                                               characters_.contains(stop.market) ? stop.market : 0,
                                               stop.sell_grain});
                if (auto it = caravans_.find(character->id()); it != caravans_.end())
                    state.caravan = it->second;
                record.journey = std::move(state);
            }
        }
    }
    return world;
}

} // namespace lc1
