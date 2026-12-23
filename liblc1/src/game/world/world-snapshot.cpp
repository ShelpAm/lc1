#include "lc1/game/world/world-snapshot.hpp"

#include "lc1/game/world/game-world.hpp"

#include "lc1/error.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <format>

namespace lc1 {
CharacterSnapshot const &WorldSnapshot::character(CharacterId id) const
{
    auto const found =
        std::ranges::lower_bound(characters, id.value, {}, &CharacterSnapshot::keyid);
    if (found != characters.end() && found->keyid == id.value)
        return *found;
    if (remote) {
        auto const it = std::ranges::lower_bound(*remote, id.value, {}, &Remote::keyid);
        if (it != remote->end() && it->keyid == id.value)
            return *it->state;
    }
    throw Error("unknown snapshot character {}", id.value);
}

CharacterSnapshot const &WorldSnapshot::player(PlayerId id) const
{
    return character(players.at(id).character_id);
}

Party const &WorldSnapshot::party(std::uint32_t id) const
{
    auto const found = std::ranges::lower_bound(parties, id, {}, &Party::keyid);
    if (found == parties.end() || found->keyid() != id)
        throw Error("unknown snapshot party {}", id);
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
    result.world_hours = std::lerp(previous.world_hours, current.world_hours, double(alpha));
    result.simulation_seconds = std::lerp(previous.simulation_seconds, current.simulation_seconds,
                                          static_cast<double>(alpha));
    for (auto &arrow : result.arrows) {
        auto old = std::ranges::find_if(previous.arrows, [&](Arrow const &a) {
            return a.shooter == arrow.shooter && a.sequence == arrow.sequence;
        });
        if (old != previous.arrows.end()) {
            arrow.position = glm::mix(old->position, arrow.position, alpha);
            arrow.velocity = glm::mix(old->velocity, arrow.velocity, alpha);
        }
    }
    for (auto &tree : result.trees) {
        auto const old = std::ranges::find(previous.trees, tree.keyid, &Tree::keyid);
        if (old == previous.trees.end())
            continue;
        if (old->instance.cuts == tree.instance.cuts)
            tree.instance.fall_time =
                glm::mix(old->instance.fall_time, tree.instance.fall_time, alpha);
        for (std::size_t i = 0; i < 3; ++i)
            tree.instance.log_offset[i] =
                glm::mix(old->instance.log_offset[i], tree.instance.log_offset[i], alpha);
    }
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
        if (prior->attack_sequence == character.attack_sequence && prior->attack_progress < 1 &&
            character.attack_progress < 1) {
            character.attack_progress =
                std::lerp(prior->attack_progress, character.attack_progress, alpha);
            character.attack_phase = std::lerp(prior->attack_phase, character.attack_phase, alpha);
        }
        auto const &previous_animation = prior->timed_animation;
        auto &animation = character.timed_animation;
        if (animation && animation->clip == CharacterAnimation::Attack)
            animation->seconds = character.attack_progress * animation->duration;
        else if (animation && previous_animation && animation->clip == previous_animation->clip &&
                 animation->seconds >= previous_animation->seconds)
            animation->seconds = std::lerp(previous_animation->seconds, animation->seconds, alpha);
    }
    return result;
}

double WorldSnapshot::time_of_day() const
{
    return std::fmod(world_hours, 24.);
}

WorldSnapshot capture_world(GameWorld const &world, float time_rate, WorldSnapshot const *previous)
{
    WorldSnapshot snapshot{.terrain = world.terrain(),
                           .water = world.water(),
                           .world_hours = world.local_hour(),
                           .time_rate = time_rate,
                           .definitions = world.definitions()};
    snapshot.relations = world.relations();
    for (auto const &[id, faction] : world.factions())
        snapshot.factions.emplace(id, faction->name());
    snapshot.trees.assign(world.trees().begin(), world.trees().end());
    snapshot.ore_nodes.assign(world.ore_nodes().begin(), world.ore_nodes().end());
    snapshot.arrows.assign(world.arrows().begin(), world.arrows().end());
    snapshot.dropped_items.assign(world.dropped_items().begin(), world.dropped_items().end());
    auto const roster = world.characters();
    snapshot.characters.reserve(previous ? previous->characters.size() : roster.size());
    using Remote = WorldSnapshot::Remote;
    std::shared_ptr<std::vector<Remote>> remote;
    auto prior = previous && previous->definitions == world.definitions() && previous->remote
                     ? std::span<Remote const>(*previous->remote)
                     : std::span<Remote const>{};
    for (std::size_t index = 0; index < roster.size(); ++index) {
        auto const *character = roster[index];
        auto const id = character->id().value;
        bool const deferred = previous && world.deferred(index);
        if (deferred) {
            if (!remote) {
                remote = std::make_shared<std::vector<Remote>>();
                remote->reserve(roster.size());
            }
            while (!prior.empty() && prior.front().keyid < id)
                prior = prior.subspan(1);
            if (!prior.empty() && prior.front().keyid == id &&
                prior.front().state->health == character->health() &&
                prior.front().state->hit_sequence == character->hit_sequence() &&
                prior.front().state->pose.position() == character->position()) {
                remote->push_back(prior.front());
                continue;
            }
        }
        std::optional<DialogLine> speech;
        auto const *dialog = world.dialogs().find(*character);
        if (dialog && dialog->speaker() == character)
            speech = dialog->line(world.dialogs().dialog_id(*character));
        snapshot.characters.push_back(
            {.keyid = character->id().value,
             .name = character->name(),
             .faction = world.faction(character->faction()).name(),
             .pose = *character,
             .model = character->shared_model_config(),
             .attack_sequence = character->attack_sequence(),
             .nod_sequence = character->nod_sequence(),
             .hit_sequence = character->hit_sequence(),
             .health = character->health(),
             .max_health = character->max_health(),
             .dead = character->dead(),
             .attack_progress = character->attack_progress(),
             .attack_direction = character->attack_direction(),
             .attack_phase = character->attack_phase(),
             .preparing_attack = character->preparing_attack(),
             .bow_draw = character->bow_draw(),
             .bow_aim = character->bow_aim(),
             .draw_stamina = character->draw_stamina(),
             .bow_release = character->bow_release(),
             .archery = character->archery(),
             .ammo = character->ammunition(),
             .ranged = character->main_hand() &&
                       character->main_hand()->definition().kind() == WeaponKind::Ranged,
             .pointing = character->pointing(),
             .point_direction = character->point_direction(),
             .running = character->running(),
             .moving = character->moving(),
             .horizontal_speed = character->horizontal_speed(),
             .crouch_amount = character->crouch_amount(),
             .prone_amount = character->prone_amount(),
             .reaction_time = character->reaction_time(),
             .timed_animation = character->timed_animation(),
             .speech = std::move(speech),
             .dialog_partner =
                 dialog ? std::optional{(dialog->talker() == character ? dialog->target()
                                                                       : dialog->talker())
                                            ->id()
                                            .value}
                        : std::nullopt,
             .age = character->age(),
             .level = character->level().value(),
             .party_id = character->party()->keyid(),
             .companion_order = character->companion_order(),
             .equipment = {},
             .main_hand = character->main_hand()
                              ? std::optional{character->main_hand()->definition().keyid()}
                              : std::nullopt,
             .bag = character->bag(),
             .flashlight_on = character->flashlight_on(),
             .proportions = character->proportions()});
        auto &view = snapshot.characters.back();
        for (auto const &[slot, equipment] : character->equipment())
            view.equipment.emplace(slot, equipment->keyid());
        if (deferred) {
            remote->push_back({id, std::make_shared<CharacterSnapshot const>(std::move(view))});
            snapshot.characters.pop_back();
        }
    }
    snapshot.remote = std::move(remote);
    snapshot.parties.reserve(world.parties().size());
    for (auto const &[id, party] : world.parties())
        snapshot.parties.push_back(party);
    for (auto const &[id, player] : world.players()) {
        auto const &actor = *player.character;
        auto &view =
            snapshot.players.emplace(id, PlayerSnapshot{.character_id = actor.id()}).first->second;
        view.service = player.service;
        view.feedback = player.feedback;
        view.tree_target = player.tree_target;
        view.ore_target = player.ore_target;
        view.pickup_resource = player.pickup_resource;
        for (auto const &node : world.ore_nodes()) {
            auto offset = node.position() - actor.position();
            auto flat = glm::vec3{offset.x, 0, offset.z};
            if (glm::length(offset) > 3 || glm::length(flat) < 0.001F ||
                glm::dot(glm::normalize(flat), actor.body_heading()) < 0.70710678F)
                continue;
            if (node.instance.remaining)
                view.ore_hint = OreHint{OreHint::State::Mine};
            else if (std::ranges::any_of(node.instance.drops, [](bool v) { return v; }))
                view.ore_hint = OreHint{OreHint::State::Collect};
            else
                view.ore_hint = OreHint{OreHint::State::Recovering,
                                        node.definition.respawn_seconds - node.instance.recovery};
            break;
        }
        if (player.pruning)
            view.pruning_progress = player.pruning->elapsed / Tree::prune_duration;
        if (player.interaction_target)
            view.interaction_target = player.interaction_target->id();
        if (auto const *dialog = world.dialogs().find(actor)) {
            view.dialog = DialogSnapshot{.speaker = dialog->speaker()->id(), .responses = {}};
            if (dialog->respondent() == &actor) {
                for (std::size_t i = 0; i < dialog->response_count(); ++i) {
                    view.dialog->responses.emplace_back(dialog->response_id(i));
                    view.dialog->response_enabled.push_back(dialog->response_available(i));
                }
            }
        }
    }
    return snapshot;
}
} // namespace lc1
