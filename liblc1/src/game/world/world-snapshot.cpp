#include "lc1/game/world/world-snapshot.hpp"

#include "lc1/game/world/game-world.hpp"

#include "../../batch-workers.hpp"
#include "lc1/error.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <format>
#include <glm/gtx/hash.hpp>
#include <unordered_map>

namespace lc1 {
CharacterSnapshot const &WorldSnapshot::character(CharacterId id) const
{
    auto const found =
        std::ranges::lower_bound(characters, id.value, {}, &CharacterSnapshot::keyid);
    if (found != characters.end() && found->keyid == id.value)
        return *found;
    if (remote) {
        auto const &ids = *remote->ids;
        auto const it = std::ranges::lower_bound(ids, id.value);
        if (it != ids.end() && *it == id.value) {
            auto index = static_cast<std::size_t>(it - ids.begin());
            auto const &page = remote->pages[index / Remote::page_size];
            if (page && (*page)[index % Remote::page_size])
                return *(*page)[index % Remote::page_size];
        }
    }
    throw Error("unknown snapshot character {}", id.value);
}

CharacterSnapshot const &WorldSnapshot::character_at(std::size_t index) const
{
    if (!remote)
        return characters.at(index);
    auto const id = remote->ids->at(index);
    auto const &page = remote->pages[index / Remote::page_size];
    if (page && (*page)[index % Remote::page_size])
        return *(*page)[index % Remote::page_size];
    return character(CharacterId{id});
}

CharacterSnapshot const &WorldSnapshot::player(PlayerId id) const
{
    return character(players.at(id).character_id);
}

DefenseState const *WorldSnapshot::nearest_defense(glm::vec3 observer) const
{
    DefenseState const *nearest = nullptr;
    float distance = 350.F;
    for (auto const &defense : defenses) {
        if (defense.phase == DefensePhase::Quiet)
            continue;
        auto const d = glm::length(glm::vec2{observer.x - defense.x, observer.z - defense.z});
        if (d <= distance) {
            nearest = &defense;
            distance = d;
        }
    }
    return nearest;
}

CharacterSnapshot &WorldSnapshot::local_player(PlayerId id)
{
    auto const key = players.at(id).character_id.value;
    auto it = std::ranges::lower_bound(characters, key, {}, &CharacterSnapshot::keyid);
    assert(it != characters.end() && it->keyid == key);
    return *it;
}

Party const &WorldSnapshot::party(std::uint32_t id) const
{
    auto const found = std::ranges::lower_bound(parties, id, {}, &Party::keyid);
    if (found == parties.end() || found->keyid() != id)
        throw Error("unknown snapshot party {}", id);
    return *found;
}

bool WorldSnapshot::controlled(CharacterId id) const
{
    return std::ranges::any_of(players,
                               [&](auto const &entry) { return entry.second.character_id == id; });
}

bool WorldSnapshot::can_manage_equipment(PlayerId player_id, CharacterSnapshot const &target) const
{
    auto const &actor = player(player_id);
    CharacterId const target_id{target.keyid};
    return !actor.dead && !target.dead &&
           party(actor.party_id)
               .can_manage_equipment(CharacterId{actor.keyid}, target_id, controlled(target_id));
}

namespace {
// Most entries retain their position. Index only the suffix after an insertion or removal.
template <class T>
void interpolate_matching(std::vector<T> const &from, std::vector<T> &to, auto key, auto blend)
{
    std::size_t i = 0;
    for (; i < from.size() && i < to.size() && key(from[i]) == key(to[i]); ++i)
        blend(from[i], to[i]);
    if (i == from.size() || i == to.size())
        return;
    std::unordered_map<decltype(key(from.front())), T const *> index;
    index.reserve(from.size() - i);
    for (auto const &old : std::span{from}.subspan(i))
        index.emplace(key(old), &old);
    for (auto &current : std::span{to}.subspan(i))
        if (auto it = index.find(key(current)); it != index.end())
            blend(*it->second, current);
}
} // namespace

WorldSnapshot interpolate_world(WorldSnapshot const &previous, WorldSnapshot const &current,
                                float alpha)
{
    assert(alpha >= 0 && alpha <= 1);
    auto result = current;
    result.world_hours = std::lerp(previous.world_hours, current.world_hours, double(alpha));
    result.simulation_seconds = std::lerp(previous.simulation_seconds, current.simulation_seconds,
                                          static_cast<double>(alpha));
    if (result.campaign && previous.campaign)
        interpolate_matching(
            previous.campaign->horses, result.campaign->horses,
            [](Horse const &h) { return h.keyid; },
            [alpha](Horse const &prev, Horse &horse) {
                if (!horse.rider && !prev.rider)
                    horse.place(glm::mix(prev.position(), horse.position(), alpha),
                                prev.yaw + alpha * std::remainder(horse.yaw - prev.yaw, 360.F));
            });
    interpolate_matching(
        previous.arrows, result.arrows,
        [](Arrow const &a) { return glm::u64vec2{a.shooter.value, a.sequence}; },
        [alpha](Arrow const &old, Arrow &arrow) {
            arrow.position = glm::mix(old.position, arrow.position, alpha);
            arrow.velocity = glm::mix(old.velocity, arrow.velocity, alpha);
        });
    interpolate_matching(
        previous.trees, result.trees, [](Tree const &t) { return t.keyid; },
        [alpha](Tree const &old, Tree &tree) {
            if (old.instance.cuts == tree.instance.cuts)
                tree.instance.fall_time =
                    glm::mix(old.instance.fall_time, tree.instance.fall_time, alpha);
            for (std::size_t i = 0; i < 3; ++i)
                tree.instance.log_offset[i] =
                    glm::mix(old.instance.log_offset[i], tree.instance.log_offset[i], alpha);
        });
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
        // A turn must rotate the stride and the body on the same render frame.
        // Interpolate speed even on a sharp reversal. Let the gait shorten through
        // the switch instead of sweeping the legs through a sideways stride.
        auto const v0 = prior->horizontal_velocity;
        auto const v1 = character.horizontal_velocity;
        if (prior->moving && character.moving && v0 != v1) {
            float const speed = std::lerp(glm::length(v0), glm::length(v1), alpha);
            float angle = std::atan2(v1.y, v1.x);
            if (auto const dot = glm::dot(v0, v1); dot > 0) {
                float const turn = std::atan2(v0.x * v1.y - v0.y * v1.x, dot);
                angle -= (1 - alpha) * turn;
            }
            character.horizontal_velocity = speed * glm::vec2{std::cos(angle), std::sin(angle)};
        }
        pose.relative_look_yaw = glm::mix(from.look_yaw(), to.look_yaw(), alpha);
        pose.relative_look_pitch = glm::mix(from.look_pitch(), to.look_pitch(), alpha);
        pose.body.height = glm::mix(from.body.height, to.body.height, alpha);
        pose.body.eye_height = glm::mix(from.body.eye_height, to.body.eye_height, alpha);
        if (prior->fall_remaining > 0)
            character.fall_remaining =
                std::lerp(prior->fall_remaining, character.fall_remaining, alpha);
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
    snapshot.campaign = world.campaign();
    snapshot.relations = world.relations();
    for (auto const &[id, faction] : world.factions())
        snapshot.factions.emplace(id, faction->name());
    snapshot.sites = world.construction_.sites;
    snapshot.defenses = world.construction_.defenses.value();
    snapshot.trees.assign(world.trees().begin(), world.trees().end());
    snapshot.ore_nodes.assign(world.ore_nodes().begin(), world.ore_nodes().end());
    snapshot.arrows.assign(world.arrows().begin(), world.arrows().end());
    snapshot.dropped_items.assign(world.dropped_items().begin(), world.dropped_items().end());
    auto const roster = world.characters();
    using Remote = WorldSnapshot::Remote;
    constexpr auto width = Remote::page_size;
    // Never apply a delta across a reload, a roster edit or a skipped tick.
    auto remote = previous ? std::make_shared<Remote>() : nullptr;
    bool const incremental = remote && previous->remote &&
                             previous->remote->ids == world.roster_ids_ &&
                             previous->remote->generation + 1 == world.schedule_generation_;
    if (remote) {
        remote->ids = world.roster_ids_;
        remote->generation = world.schedule_generation_;
        if (incremental)
            remote->pages = previous->remote->pages;
        else
            remote->pages.resize((roster.size() + width - 1) / width);
    }
    // Wounds and transfers can arrive after scheduling, e.g. from a projectile.
    auto const &scheduled = world.scheduled_;
    std::vector<std::size_t> merged;
    if (incremental && !world.wake_queue_.empty()) {
        merged = scheduled;
        merged.insert(merged.end(), world.wake_queue_.begin(), world.wake_queue_.end());
        std::ranges::sort(merged);
        merged.erase(std::unique(merged.begin(), merged.end()), merged.end());
    }
    auto const &work = merged.empty() ? scheduled : merged;
    auto size = incremental ? work.size() : roster.size();
    auto slot = [&](std::size_t n) { return incremental ? work[n] : n; };
    auto distant = [&](std::size_t index) {
        auto const &entry = world.schedule_[index];
        // Neighbours keep full simulation contacts, but a distant conversation
        // does not put the entire crowd on the render interpolation path.
        return remote && !entry.local;
    };

    // Split on page boundaries. Each output page and hot slice has one writer.
    struct Batch {
        std::size_t first, hot;
    };

    std::vector<Batch> batches;
    std::size_t detailed = 0;
    for (std::size_t n = 0; n < size; ++n) {
        auto i = slot(n);
        if (!n || (n - batches.back().first >= 128 && i / width != slot(n - 1) / width))
            batches.push_back({n, detailed});
        detailed += !distant(i);
    }
    snapshot.characters.resize(detailed);
    distribute(world.workers_.get(), batches.size(), 1, [&](std::size_t block) {
        auto [first, hot] = batches[block];
        auto const end = block + 1 < batches.size() ? batches[block + 1].first : size;
        std::shared_ptr<Remote::Page> writable;
        std::size_t current = roster.size();
        for (auto n = first; n < end; ++n) {
            auto index = slot(n);
            auto const *character = roster[index];
            auto const id = remote ? (*remote->ids)[index] : character->id().value;
            bool const deferred = distant(index);
            if (remote) {
                auto const page = index / width, offset = index % width;
                if (page != current) {
                    current = page;
                    writable.reset();
                }
                auto &output = remote->pages[page];
                auto const *old = output ? (*output)[offset].get() : nullptr;
                if (deferred && old && !world.schedule_[index].dormant &&
                    !world.schedule_[index].marching && !old->dialog_partner &&
                    (world.schedule_[index].asleep || world.schedule_[index].pending > 0) &&
                    !world.dialogs().find(*character) &&
                    old->health == character->health().current() &&
                    old->party_id == character->party()->keyid() &&
                    old->bag.quantities() == character->bag().quantities() &&
                    old->hit_sequence == character->hit_sequence() &&
                    old->pose.position() == character->position())
                    continue;
                if ((deferred || old) && !writable) {
                    writable = output ? std::make_shared<Remote::Page>(*output)
                                      : std::make_shared<Remote::Page>();
                    output = writable;
                }
                if (!deferred && old)
                    (*writable)[offset].reset();
            }
            std::optional<DialogLine> speech;
            auto const *dialog = world.dialogs().find(*character);
            if (dialog && dialog->speaker() == character) {
                speech = dialog->line(world.dialogs().dialog_id(*character));
                auto const topic = dialog->bulletin();
                if (world.southfield_ && (topic == Bulletin::News || topic == Bulletin::Jobs))
                    speech->details.emplace_back(
                        world.bulletin(topic, *character, *dialog->talker()));
            }
            auto const velocity = character->velocity();
            CharacterSnapshot view{
                .keyid = id,
                .name = character->name(),
                .faction = world.faction(character->faction()).name(),
                .pose = *character,
                .base_body = character->body(),
                .model = character->shared_model_config(),
                .attack_sequence = character->melee().sequence(),
                .nod_sequence = character->nod_sequence(),
                .hit_sequence = character->hit_sequence(),
                .health = character->health().current(),
                .max_health = character->health().maximum(),
                .dead = character->dead(),
                .attack_progress = character->melee().progress(),
                .attack_direction = character->melee().direction(),
                .attack_phase = character->melee().phase(),
                .preparing_attack = character->preparing_attack(),
                .guard = character->guard(),
                .bow_draw = character->archery().draw(),
                .bow_aim = character->archery().aim(),
                .stamina = character->stamina().current(),
                .bow_release = character->archery().release(),
                .archery = character->archery().skill(),
                .ammo = character->ammunition(),
                .ranged = character->loadout().ranged(),
                .pointing = character->pointing(),
                .point_direction = character->point_direction(),
                .running = character->running(),
                .moving = character->moving(),
                .horizontal_velocity = {velocity.x, velocity.z},
                .crouch_amount = character->posture().crouch(),
                .prone_amount = character->posture().prone(),
                .reaction_time = character->reaction_time(),
                .fall_remaining = character->fall().remaining,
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
                .main_hand = character->loadout().main_hand_id(),
                .bag = character->bag(),
                .flashlight_on = character->flashlight_on(),
                .proportions = character->proportions()};
            if (auto it = world.hammer_phases_.find(character->id().value);
                it != world.hammer_phases_.end())
                view.hammer_phase = it->second;
            for (auto const &[slot, equipment] : character->loadout().slots())
                view.equipment.emplace(slot, equipment->keyid());
            if (deferred)
                (*writable)[index % width] =
                    std::make_shared<CharacterSnapshot const>(std::move(view));
            else
                snapshot.characters[hot++] = std::move(view);
        }
    });
    snapshot.remote = std::move(remote);
    snapshot.parties.reserve(world.parties().size());
    std::vector<WorldSnapshot::PartyMarker> markers;
    markers.reserve(world.parties().size());
    for (auto const &[id, party] : world.parties()) {
        snapshot.parties.push_back(party);
        if (auto leader = party.leader()) {
            auto const &actor = world.character(*leader);
            if (actor.dead())
                continue;
            auto p = actor.position();
            markers.push_back(
                {id, party.faction(), *leader, {p.x, p.z}, party.members().size() + 1});
        }
    }
    if (previous && previous->party_markers && *previous->party_markers == markers)
        snapshot.party_markers = previous->party_markers;
    else
        snapshot.party_markers =
            std::make_shared<std::vector<WorldSnapshot::PartyMarker> const>(std::move(markers));
    for (auto const &[id, player] : world.players()) {
        auto const &actor = *player.character;
        auto &view =
            snapshot.players.emplace(id, PlayerSnapshot{.character_id = actor.id()}).first->second;
        view.motion = actor.player_motion();
        if (world.campaign())
            view.campaign = std::make_shared<CampaignView const>(
                world.campaign_view(actor, snapshot.characters));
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
        if (player.interaction_target) {
            view.interaction_target = player.interaction_target->id();
            if (!world.dialogs().find(*player.interaction_target))
                view.greeting = player.greeting;
        }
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
