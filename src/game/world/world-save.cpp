#include "lc1/game/world/world-save.hpp"

#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>

namespace lc1 {

SerializedCharacter serialize_character(Character const &character)
{
    auto const &config = character.config();
    auto const position = character.position();
    auto const *ai = character.ai_controller();
    SerializedCharacter record{.keyid = config.keyid,
                               .name = config.name,
                               .sex = config.sex,
                               .age = config.age,
                               .party = config.party->keyid(),
                               .level = config.level,
                               .equipment = {},
                               .main_hand = config.main_hand ? config.main_hand->keyid() : 0,
                               .model = config.model,
                               .body = character.body(),
                               .proportions = character.proportions(),
                               .base_walk_speed = config.base_walk_speed,
                               .run_speed_bonus = config.run_speed_bonus,
                               .jump_height = character.jump_height(),
                               .x = position.x,
                               .y = position.y,
                               .z = position.z,
                               .body_yaw = character.body_yaw(),
                               .look_yaw = character.look_yaw(),
                               .look_pitch = character.look_pitch(),
                               .patrol = ai && ai->patrolling(),
                               .companion_order = character.companion_order(),
                               .bag_capacity = character.bag().max_weight(),
                               .bag = {},
                               .health_lost = config.health_lost,
                               .flashlight_on = character.flashlight_on(),
                               .crouch_amount = character.crouch_amount()};
    for (auto const &[slot, equipment] : config.equipment)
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
                           .captives = {}};
    for (auto member : party.members())
        record.members.push_back(member.value);
    for (auto captive : party.captives())
        record.captives.push_back(captive.value);
    return record;
}

SerializedWorld GameWorld::snapshot() const
{
    SerializedWorld world{
        .continent = setup_.continent.identity(),
        .session = {.players = {}, .example = example_ ? example_->config().keyid : 0},
        .factions = {},
        .equipments = {},
        .weapons = {},
        .parties = {},
        .characters = {}};
    auto &patrols = world.session.ambient_patrols.value().emplace();
    for (auto const &[id, route] : ambient_patrols_)
        patrols.push_back({id, route});
    for (auto const &[id, player] : players_)
        world.session.players.push_back({id.value, player.character->config().keyid});
    for (auto const &[id, faction] : factions_)
        world.factions.push_back({.keyid = id, .name = faction->name()});
    for (auto const &[id, equipment] : equipments_)
        world.equipments.push_back(
            {.keyid = id, .type = equipment->type(), .armor = equipment->property().armor});
    for (auto const &[id, weapon] : weapons_)
        world.weapons.push_back({.keyid = id,
                                 .attack = weapon->property().attack,
                                 .range = weapon->property().range,
                                 .model = weapon->model_config(),
                                 .action = weapon->action()});
    for (auto const &[_, party] : parties_)
        world.parties.push_back(serialize_party(party));
    for (auto const *character : character_roster_)
        world.characters.push_back(serialize_character(*character));
    return world;
}

} // namespace lc1
