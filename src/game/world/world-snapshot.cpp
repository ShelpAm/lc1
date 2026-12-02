#include "lc1/game/world/world-snapshot.hpp"

#include "lc1/game/world/game-world.hpp"
#include <rfl/enums.hpp>

#include "lc1/error.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace lc1 {
CharacterSnapshot const &WorldSnapshot::character(CharacterId id) const
{
    auto const found =
        std::ranges::lower_bound(characters, id.value, {}, &CharacterSnapshot::keyid);
    if (found == characters.end() || found->keyid != id.value)
        fail("unknown snapshot character {}", id.value);
    return *found;
}

CharacterSnapshot const &WorldSnapshot::player(PlayerId id) const
{
    return character(players.at(id).character_id);
}

Party const &WorldSnapshot::party(std::uint32_t id) const
{
    auto const found = std::ranges::lower_bound(parties, id, {}, &Party::keyid);
    if (found == parties.end() || found->keyid() != id)
        fail("unknown snapshot party {}", id);
    return *found;
}

bool WorldSnapshot::can_manage_equipment(PlayerId player_id, CharacterSnapshot const &target) const
{
    auto const &actor = player(player_id);
    CharacterId const target_id{target.keyid};
    bool const target_is_player = std::ranges::any_of(
        players, [&](auto const &entry) { return entry.second.character_id == target_id; });
    return !actor.dead && !target.dead &&
           party(actor.party_id)
               .can_manage_equipment(CharacterId{actor.keyid}, target_id, target_is_player);
}

WorldSnapshot interpolate_world(WorldSnapshot const &previous, WorldSnapshot const &current,
                                float alpha)
{
    assert(alpha >= 0 && alpha <= 1);
    auto result = current;
    auto prior = previous.characters.begin();
    for (auto &character : result.characters) {
        while (prior != previous.characters.end() && prior->keyid < character.keyid)
            ++prior;
        if (prior == previous.characters.end() || prior->keyid != character.keyid)
            continue;
        auto const &from = prior->pose;
        auto const to = character.pose;
        auto &pose = character.pose;
        pose.world_transform.position = glm::mix(from.position(), to.position(), alpha);
        // Upright gameplay transforms rotate only around Y. Cross the yaw seam by
        // the shortest arc; relative look angles have bounded, non-wrapping ranges.
        pose.world_transform.rotation.y =
            from.body_yaw() + std::remainder(to.body_yaw() - from.body_yaw(), 360.0F) * alpha;
        pose.relative_look_yaw = glm::mix(from.look_yaw(), to.look_yaw(), alpha);
        pose.relative_look_pitch = glm::mix(from.look_pitch(), to.look_pitch(), alpha);
        pose.body.height = glm::mix(from.body.height, to.body.height, alpha);
        pose.body.eye_height = glm::mix(from.body.eye_height, to.body.eye_height, alpha);
        character.prone_amount = glm::mix(prior->prone_amount, character.prone_amount, alpha);
        character.crouch_amount = glm::mix(prior->crouch_amount, character.crouch_amount, alpha);
        auto const &previous_animation = prior->timed_animation;
        auto &animation = character.timed_animation;
        if (animation && previous_animation && animation->clip == previous_animation->clip &&
            animation->seconds >= previous_animation->seconds)
            animation->seconds = std::lerp(previous_animation->seconds, animation->seconds, alpha);
    }
    return result;
}

WorldSnapshot capture_world(GameWorld const &world)
{
    WorldSnapshot snapshot;
    for (auto const &[id, equipment] : world.equipments())
        snapshot.equipments.emplace(id, *equipment);
    for (auto const &[id, weapon] : world.weapons())
        snapshot.weapons.emplace(id, *weapon);
    snapshot.characters.reserve(world.characters().size());
    for (auto const *character : world.characters()) {
        auto model = character->config().model;
        if (auto const &motion = character->config().animation_motion) {
            for (std::size_t slot = 0; slot < motion->clips.size(); ++slot) {
                auto const &clip = motion->clips[slot];
                if (!clip.name.empty())
                    model.animation_bindings.value().try_emplace(
                        rfl::enum_to_string(static_cast<CharacterAnimation>(slot)), clip.name);
            }
        }
        std::string speech;
        auto const *dialog = world.dialogs().find(*character);
        if (dialog && dialog->speaker() == character)
            speech = dialog->current_speech_text();
        snapshot.characters.push_back(
            {.keyid = character->config().keyid,
             .name = character->config().name,
             .faction = world.faction(character->faction()).name(),
             .pose = *character,
             .model = std::move(model),
             .attack_sequence = character->attack_sequence(),
             .nod_sequence = character->nod_sequence(),
             .hit_sequence = character->hit_sequence(),
             .health = character->config().health(),
             .max_health = character->config().max_health(),
             .dead = character->dead(),
             .attack_progress = character->attack_progress(),
             .pointing = character->pointing(),
             .point_direction = character->point_direction(),
             .running = character->running(),
             .moving = character->moving(),
             .crouch_amount = character->crouch_amount(),
             .prone_amount = character->prone_amount(),
             .reaction_time = character->reaction_time(),
             .timed_animation = character->timed_animation(),
             .speech = std::move(speech),
             .dialog_partner =
                 dialog ? std::optional{(dialog->talker() == character ? dialog->target()
                                                                       : dialog->talker())
                                            ->config()
                                            .keyid}
                        : std::nullopt,
             .age = character->config().age,
             .level = character->config().level.value(),
             .party_id = character->config().party->keyid(),
             .companion_order = character->companion_order(),
             .equipment = {},
             .main_hand = character->config().main_hand
                              ? std::optional{character->config().main_hand->keyid()}
                              : std::nullopt,
             .bag = character->bag(),
             .flashlight_on = character->flashlight_on(),
             .proportions = character->proportions()});
        auto &view = snapshot.characters.back();
        for (auto const &[slot, equipment] : character->config().equipment)
            view.equipment.emplace(slot, equipment->keyid());
    }
    snapshot.parties.reserve(world.parties().size());
    for (auto const &[id, party] : world.parties())
        snapshot.parties.push_back(party);
    for (auto const &[id, player] : world.players()) {
        auto const &actor = *player.character;
        auto &view =
            snapshot.players.emplace(id, PlayerSnapshot{.character_id = actor.id()}).first->second;
        if (player.interaction_target)
            view.interaction_target = player.interaction_target->config().name;
        if (auto const *dialog = world.dialogs().find(actor))
            view.dialog = DialogSnapshot{.speaker = dialog->speaker()->config().name,
                                         .speech = std::string{dialog->current_speech_text()},
                                         .responses = dialog->respondent() == &actor
                                                          ? dialog->candidate_responses()
                                                          : std::vector<std::string>{}};
    }
    return snapshot;
}
} // namespace lc1
