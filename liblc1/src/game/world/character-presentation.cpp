#include "lc1/game/world/character-presentation.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/scene/lights/spot-light.hpp"
#include <algorithm>
#include <glm/gtx/quaternion.hpp>

namespace lc1 {

void CharacterPresentation::sync(scene::Scene &scene)
{
    auto const &roster = world_->characters;
    auto const origin = world_->player(observer_).pose.position();
    active_.clear();
    {
        auto existing = character_models_.begin();
        for (std::size_t i = 0; i < roster.size(); ++i) {
            auto const &person = roster[i];
            while (existing != character_models_.end() && existing->keyid < person.keyid)
                ++existing;
            bool const resident =
                existing != character_models_.end() && existing->keyid == person.keyid;
            // Preload just beyond the visible boundary and evict further out.
            if (glm::distance(origin, person.pose.position()) <=
                (resident ? CharacterSnapshot::residency_distance
                          : CharacterSnapshot::visibility_distance + 20.F))
                active_.push_back(i);
        }
    }
    auto const key = [&](std::size_t i) { return roster[i].keyid; };
    std::erase_if(horses_, [&](auto const &entry) {
        if (world_->campaign &&
            std::ranges::contains(world_->campaign->horses, entry.first, &Horse::id))
            return false;
        scene.remove_model(entry.second);
        return true;
    });
    if (world_->campaign)
        for (auto &horse : world_->campaign->horses) {
            if (horses_.contains(horse.id()))
                continue;
            ModelAssetConfig config{};
            config.path = "builtin:resident/horse";
            config.first_person_hidden_nodes.clear();
            horses_.emplace(horse.id(), scene.add_model(resources_->instantiate(config, {})));
        }
    if (std::ranges::equal(character_models_, active_, {}, &CharacterModels::keyid, key))
        return;
    for (auto const &models : character_models_) {
        if (std::ranges::binary_search(active_, models.keyid, {}, key))
            continue;
        for (auto const &[id, weapon] : models.weapons)
            scene.remove_model(weapon.model);
        scene.remove_model(models.character);
        if (models.mallet)
            scene.remove_model(models.mallet);
        scene.remove_model(models.helmet);
        scene.remove_model(models.shield);
        scene.remove_light(models.hand_light);
    }

    std::vector<CharacterModels> next;
    next.reserve(active_.size());
    auto existing = character_models_.begin();
    for (auto index : active_) {
        auto const &character = roster[index];
        while (existing != character_models_.end() && existing->keyid < character.keyid)
            ++existing;
        if (existing != character_models_.end() && existing->keyid == character.keyid) {
            next.push_back(std::move(*existing));
            continue;
        }
        auto const i = next.size();
        auto const &config = *character.model;

        auto body = resources_->instantiate(config.asset(), character.pose.body);
        auto const &definition = body.state.definition();
        body.state.world_transform = character.pose.transform().model_matrix();
        body.state.view_hidden_nodes =
            first_person_hidden_nodes(config.first_person_hidden_nodes.value(), definition.nodes());
        auto *model = scene.add_model(std::move(body));

        auto const find_animation = [&](std::string const &name) -> std::optional<std::size_t> {
            if (name.empty())
                return std::nullopt;
            auto const clip = definition.find_animation(name);
            if (!clip)
                throw Error("character model is missing animation {}", name);
            return clip;
        };
        std::array<std::optional<std::size_t>, character_animation_count> animations{};
        for (std::size_t index = 0; index < animations.size(); ++index)
            animations[index] =
                find_animation(config.animation_name(static_cast<CharacterAnimation>(index)));
        auto const idle_animation = animations[static_cast<std::size_t>(CharacterAnimation::Idle)];
        auto const death_animation =
            animations[static_cast<std::size_t>(CharacterAnimation::Death)];
        if (auto const animation = character.timed_animation;
            animation && animations[static_cast<std::size_t>(animation->clip)]) {
            auto const index = *animations[static_cast<std::size_t>(animation->clip)];
            model->state.play_animation(
                index, false, animation->sample_time(definition.animations()[index].duration()));
        }
        else if (idle_animation) {
            auto const &clip = definition.animations()[*idle_animation];
            model->state.play_animation(*idle_animation, true,
                                        static_cast<float>(i % 11) * clip.duration() / 11.0F);
        }
        if (character.dead && !death_animation) {
            model->state.reset_pose();
        }
        else if (character.dead && !character.timed_animation) {
            model->state.play_animation(*death_animation, false, character.reaction_time);
        }
        auto const mount = definition.find_node(config.weapon_mount.value());
        std::optional<std::size_t> eyes_mount;
        if (!config.eyes.value().empty()) {
            eyes_mount = definition.find_node(config.eyes.value());
            if (!eyes_mount)
                throw Error("character model is missing eyes mount {}", config.eyes.value());
        }
        std::map<std::uint32_t, WeaponModel> weapons;
        std::optional<WeaponModel> equipped;
        // Preload definition assets and retain hidden placements. Switching equipment
        // does not destroy resources borrowed by in-flight frames or grow frame capacity.
        for (auto const &[id, weapon_definition] : world_->definitions->weapons) {
            auto const &weapon_config = weapon_definition.model_config();
            if (weapon_config.path.value().empty())
                continue;

            auto *placement = scene.add_model(items_->model(id));
            placement->state.visible = false;
            auto const &name = weapon_config.action_animation.value();
            std::optional<std::size_t> animation;
            if (!name.empty()) {
                animation = placement->state.definition().find_animation(name);
                if (!animation)
                    throw Error("model is missing animation {}", name);
            }
            WeaponModel const weapon{placement, animation, weapon_definition.action()};
            weapons.emplace(id, weapon);
            if (character.main_hand == id) {
                placement->state.visible = true;
                equipped = weapon;
            }
        }

        auto helmet_model = items_->model(game::iron_helmet.keyid);
        helmet_model.state.visible = false;
        auto *helmet = scene.add_model(std::move(helmet_model));
        auto *hand_light = scene.add_light(to_light(scene::SpotLight{}));
        next.push_back({.keyid = character.keyid,
                        .character = model,
                        .weapon = equipped,
                        .mount = mount,
                        .attack_sequence = character.attack_sequence,
                        .nod_sequence = character.nod_sequence,
                        .hit_sequence = character.hit_sequence,
                        .dead = character.dead,
                        .weapons = std::move(weapons),
                        .hand_light = hand_light,
                        .helmet = helmet,
                        .shield = scene.add_model(items_->model(game::shield.keyid)),
                        .head_mount = definition.find_node("Head"),
                        .eyes_mount = eyes_mount,
                        .eyes_offset = config.eyes_offset.value().transform().matrix(),
                        .animations = animations,
                        .crouch_animation = find_animation(*config.crouch_animation)});
        if (config.motion_profile.value() == MotionProfile::Remiel) {
            next.back().remiel_motion.emplace(model->state.definition());
            next.back().prone_animation = find_animation("Prone");
        }
    }
    character_models_ = std::move(next);
}

scene::Model const &CharacterPresentation::character_model(std::uint32_t keyid) const
{
    auto const found = std::ranges::find(character_models_, keyid, &CharacterModels::keyid);
    if (found == character_models_.end())
        throw Error("unknown character model {}", keyid);
    return *found->character;
}

scene::Model const *CharacterPresentation::weapon_model(std::uint32_t keyid) const
{
    auto const found = std::ranges::find(character_models_, keyid, &CharacterModels::keyid);
    if (found == character_models_.end())
        throw Error("unknown character model {}", keyid);
    if (found->mallet && found->mallet->state.visible)
        return found->mallet;
    return found->weapon ? found->weapon->model : nullptr;
}

void CharacterPresentation::prepare_animation()
{
    for (auto &models : character_models_) {
        models.sprint_weight = 0;
        for (auto const &[node, transform] : models.proportion_pose)
            models.character->state.set_local_transform(node, transform);
        models.proportion_pose.clear();
        if (models.remiel_motion)
            models.remiel_motion->restore(models.character->state);
    }
    for (std::size_t i = 0; i < character_models_.size(); ++i) {
        auto &models = character_models_[i];
        auto const &state = world_->characters[active_[i]];
        auto const selected =
            state.main_hand ? models.weapons.find(*state.main_hand) : models.weapons.end();
        auto const equipped =
            selected == models.weapons.end() ? std::nullopt : std::optional{selected->second};
        if (models.weapon != equipped) {
            if (models.weapon)
                models.weapon->model->state.visible = false;
            models.weapon = equipped;
            if (equipped) {
                equipped->model->state.reset_pose();
                equipped->model->state.visible = true;
            }
            models.attack_sequence = state.attack_sequence;
        }
        if (state.timed_animation && models.animation(state.timed_animation->clip)) {
            if (models.weapon && (state.hit_sequence != models.hit_sequence ||
                                  state.attack_sequence != models.attack_sequence))
                models.weapon->model->state.reset_pose();
            models.hit_sequence = state.hit_sequence;
            models.attack_sequence = state.attack_sequence;
            continue;
        }
        if (state.dead || state.hit_sequence != models.hit_sequence) {
            if (state.dead && !models.dead) {
                if (auto const death = models.animation(CharacterAnimation::Death))
                    models.character->state.play_animation(*death, false);
                else
                    models.character->state.reset_pose();
            }
            if (!state.dead)
                if (auto const hit = models.animation(CharacterAnimation::HitReact))
                    models.character->state.play_animation(*hit, false);
            if (models.weapon && (state.hit_sequence != models.hit_sequence || !models.dead))
                models.weapon->model->state.reset_pose();
            models.dead = state.dead;
            models.hit_sequence = state.hit_sequence;
            models.nod_sequence = state.nod_sequence;
            models.attack_sequence = state.attack_sequence;
            continue;
        }
        auto const nod = state.nod_sequence;
        if (nod != models.nod_sequence) {
            if (auto const action = models.animation(CharacterAnimation::Action))
                models.character->state.play_animation(*action, false);
            models.nod_sequence = nod;
        }
        auto const body_attack = models.animation(CharacterAnimation::Attack);
        auto const sequence = state.attack_sequence;
        if (sequence != models.attack_sequence) {
            if (models.weapon && models.weapon->attack_animation)
                models.weapon->model->state.play_animation(*models.weapon->attack_animation, false);
            if (state.main_hand && body_attack)
                models.character->state.play_animation(*body_attack, false);
            models.attack_sequence = sequence;
        }
        auto &pose = models.character->state;
        auto const playback = pose.playback();
        bool const action_playing =
            !state.timed_animation && playback && !playback->looping &&
            playback->animation != models.crouch_animation &&
            playback->animation != models.prone_animation &&
            (playback->animation != body_attack || state.attack_progress < 1) &&
            playback->time < pose.definition().animations()[playback->animation].duration();
        if (action_playing)
            continue;

        auto locomotion = models.animation(CharacterAnimation::Idle);
        float rate = 1;
        if (state.moving) {
            auto const walk = models.animation(CharacterAnimation::Walk);
            auto const run = models.animation(CharacterAnimation::Sprint);
            auto const &path = state.model->path.value();
            bool const knight = path == "models/characters/runtime/knight.glb";
            if (walk && run && (knight || path == "models/characters/runtime/bandit.glb")) {
                // Both clips start at left foot contact. Stance foot travel gives the
                // unscaled ground speeds of the shared rig and its shorter retarget.
                float const speed = state.horizontal_speed /
                                    (state.proportions.scale * state.proportions.leg_height_scale);
                float const slow = knight ? .62F : .58F;
                float const fast = knight ? 4.2F : 3.9F;
                auto const clips = pose.definition().animations();
                float const walk_time = clips[*walk].duration();
                float const run_time = clips[*run].duration();
                // Interpolate cadence. The pose weight is the fraction of a stride
                // contributed by running cycles at this cadence.
                float const blend = std::clamp((speed - slow) / (fast - slow), 0.F, 1.F);
                float const cadence = std::lerp(1.F / walk_time, 1.F / run_time, blend);
                models.sprint_weight = blend / (run_time * cadence);
                float const stride =
                    std::lerp(slow * walk_time, fast * run_time, models.sprint_weight);
                locomotion = walk;
                rate = speed * walk_time / stride;
            }
            else if (state.running && run) {
                locomotion = run;
                rate = state.horizontal_speed / 2.8F;
            }
            else if (walk) {
                locomotion = walk;
                rate = state.horizontal_speed / 1.75F;
            }
        }
        if (locomotion) {
            if (!playback || !playback->looping || playback->animation != *locomotion)
                pose.play_animation(*locomotion, true);
            pose.set_playback_rate(rate);
        }
        else if (playback)
            pose.reset_pose();
    }
}

void CharacterPresentation::finish_animation(float delta_seconds)
{
    for (std::size_t i = 0; i < character_models_.size(); ++i) {
        auto &models = character_models_[i];
        auto const &state = world_->characters[active_[i]];
        if (!state.dead && models.prone_animation && state.prone_amount > 0) {
            auto &pose = models.character->state;
            pose.play_animation(
                *models.prone_animation, false,
                state.prone_amount *
                    pose.definition().animations()[*models.prone_animation].duration());
            continue;
        }
        if (!state.dead && models.crouch_animation && state.crouch_amount > 0) {
            auto &pose = models.character->state;
            pose.play_animation(
                *models.crouch_animation, false,
                state.crouch_amount *
                    pose.definition().animations()[*models.crouch_animation].duration());
            continue;
        }
        if (models.sprint_weight > 0)
            models.character->state.blend_animation(*models.animation(CharacterAnimation::Sprint),
                                                    models.sprint_weight);
        bool sampled_timed_animation = false;
        if (auto const animation = state.timed_animation) {
            if (auto const index = models.animation(animation->clip)) {
                auto &pose = models.character->state;
                pose.play_animation(
                    *index, false,
                    animation->sample_time(pose.definition().animations()[*index].duration()));
                sampled_timed_animation = true;
            }
        }
        auto const body_attack = models.animation(CharacterAnimation::Attack);
        if (state.main_hand && !sampled_timed_animation && !state.dead && body_attack &&
            state.attack_progress < 1) {
            auto &pose = models.character->state;
            pose.play_animation(*body_attack, false,
                                state.attack_progress *
                                    pose.definition().animations()[*body_attack].duration());
        }
        if (!state.dead && models.weapon && models.weapon->attack_animation &&
            state.attack_progress < 1) {
            auto &pose = models.weapon->model->state;
            pose.play_animation(
                *models.weapon->attack_animation, false,
                state.attack_progress *
                    pose.definition().animations()[*models.weapon->attack_animation].duration());
        }
    }
    for (std::size_t i = 0; i < character_models_.size(); ++i) {
        auto &models = character_models_[i];
        auto const &state = world_->characters[active_[i]];
        if (world_->campaign &&
            std::ranges::contains(world_->campaign->horses, state.keyid, &Horse::rider)) {
            auto &pose = models.character->state;
            for (auto name : {"L_Hip", "R_Hip", "L_Knee", "R_Knee"}) {
                auto node = pose.definition().find_node(name);
                if (!node)
                    continue;
                auto local = pose.local_transforms()[*node];
                models.proportion_pose.emplace_back(*node, local);
                auto parent = pose.definition().nodes()[*node].parent_index;
                auto basis =
                    parent ? glm::inverse(pose.node_rotation(*parent)) : glm::quat{1, 0, 0, 0};
                bool hip = name[2] == 'H';
                local.rotation =
                    glm::angleAxis(hip ? .8F : -1.1F, basis * glm::vec3{1, 0, 0}) * local.rotation;
                if (hip)
                    local.rotation =
                        glm::angleAxis(name[0] == 'L' ? -.5F : .5F, basis * glm::vec3{0, 0, 1}) *
                        local.rotation;
                pose.set_local_transform(*node, local);
            }
        }
        // The villager rig supplies locomotion but no work or crouch clips.
        // Rotate relative to model axes after sampling, keeping both feet planted.
        if (!state.dead && !state.moving && state.attack_progress >= 1 &&
            (state.crouch_amount > 0 || state.pointing) &&
            state.model->path.value() == "models/characters/runtime/villager.glb") {
            auto &pose = models.character->state;
            auto pitch = [&](std::string_view name, float angle, float drop = 0.F) {
                auto const node = pose.definition().find_node(name);
                if (!node)
                    return;
                auto local = pose.local_transforms()[*node];
                models.proportion_pose.emplace_back(*node, local);
                auto const parent = pose.definition().nodes()[*node].parent_index;
                auto const basis =
                    parent ? glm::inverse(pose.node_rotation(*parent)) : glm::quat{1, 0, 0, 0};
                local.rotation = glm::angleAxis(angle, basis * glm::vec3{1, 0, 0}) * local.rotation;
                local.translation += basis * glm::vec3{0, -drop, 0};
                pose.set_local_transform(*node, local);
            };
            float const bend = state.crouch_amount;
            if (bend > 0) {
                float const flex = 0.91F * bend;
                pitch("pelvis", 0, 0.86F * (1.F - std::cos(flex)));
                pitch("thigh_l", flex);
                pitch("thigh_r", flex);
                pitch("calf_l", -2 * flex);
                pitch("calf_r", -2 * flex);
                pitch("foot_l", flex);
                pitch("foot_r", flex);
                pitch("spine_01", -0.66F * bend);
                pitch("neck_01", 0.24F * bend);
                pitch("upperarm_l", 0.95F * bend);
                pitch("upperarm_r", 1.08F * bend);
            }
            else {
                pitch("upperarm_r", 1.03F);
                pitch("lowerarm_r", 0.29F);
            }
        }
        if (models.remiel_motion)
            models.remiel_motion->update(models.character->state,
                                         state.pose.transform().model_matrix(), delta_seconds,
                                         !state.moving && state.crouch_amount == 0 &&
                                             state.prone_amount == 0 && state.attack_progress >= 1,
                                         state.dead, state.pointing && state.prone_amount == 0,
                                         state.point_direction, state.prone_amount);
        if (!state.dead && state.ranged && (state.bow_draw || state.bow_release > 0)) {
            auto const aim =
                glm::transpose(glm::mat3(state.pose.transform().rigid_matrix())) * state.bow_aim;
            apply_archery(models.character->state, state.bow_draw.value_or(1), state.bow_release,
                          aim, models.proportion_pose);
        }
        // Blend only the pose. The simulation handles the guard immediately.
        if (state.guarding)
            models.guard_progress =
                std::min(1.F, models.guard_progress + delta_seconds / combat::windup);
        else if (state.dead || state.reaction_time < combat::hit_duration ||
                 state.attack_progress < 1 || state.hammer_phase || state.bow_draw)
            models.guard_progress = 0;
        else
            models.guard_progress =
                std::max(0.F, models.guard_progress - delta_seconds / combat::windup);
        if (models.guard_progress > 0)
            apply_guard(models.character->state, glm::smoothstep(0.F, 1.F, models.guard_progress),
                        models.proportion_pose);
        else if (state.hammer_phase)
            apply_punch(models.character->state, AttackDirection::Overhead, *state.hammer_phase,
                        models.proportion_pose);
        else if (!state.dead && !state.main_hand && state.attack_progress < 1)
            apply_punch(models.character->state, state.attack_direction, state.attack_phase,
                        models.proportion_pose);
    }
    for (std::size_t i = 0; i < character_models_.size(); ++i) {
        auto &models = character_models_[i];
        auto const scale = world_->characters[active_[i]].proportions.leg_height_scale;
        if (scale == 1)
            continue;
        auto &pose = models.character->state;
        for (auto const name : {"腰", "下半身"})
            if (auto node = pose.definition().find_node(name))
                models.proportion_pose.emplace_back(*node, pose.local_transforms()[*node]);
        apply_remiel_leg_height(pose, scale, world_->characters[active_[i]].prone_amount);
    }
}

void CharacterPresentation::update_instances(scene::Scene &scene, bool first_person)
{
    auto const &local = world_->player(observer_);
    if (world_->campaign)
        for (auto &horse : world_->campaign->horses) {
            auto &instance = horses_.at(horse.id())->state;
            auto rider = horse.rider ? &world_->character({horse.rider}) : nullptr;
            auto pose = rider ? rider->pose.transform()
                              : scene::Transform{.position = horse.position(),
                                                 .rotation = {0, horse.yaw, 0}};
            instance.visible = glm::distance(local.pose.position(), pose.position) <=
                               CharacterSnapshot::visibility_distance;
            instance.world_transform = pose.rigid_matrix();
            if (horse.dead()) {
                auto t = 1.F - horse.reaction.value() / Horse::collapse_seconds;
                auto angle = glm::half_pi<float>() * glm::smoothstep(0.F, 1.F, t);
                instance.world_transform =
                    glm::rotate(glm::translate(instance.world_transform,
                                               glm::vec3{0, .35F * std::sin(angle), 0}),
                                angle, glm::vec3{0, 0, 1});
            }
            else if (horse.reaction.value() > 0) {
                instance.world_transform =
                    glm::rotate(instance.world_transform,
                                .08F * std::sin(horse.reaction.value() * glm::pi<float>() / .25F),
                                glm::vec3{1, 0, 0});
            }
            if (!horse.dead() && horse.speed.value() > .05F)
                instance.play_animation(0, true,
                                        float(std::fmod(world_->simulation_seconds * 1.65, 1.)));
            else
                instance.reset_pose();
        }
    for (std::size_t i = 0; i < character_models_.size(); ++i) {
        auto const &state = world_->characters[active_[i]];
        auto &models = character_models_[i];
        auto body = state.pose.transform().rigid_matrix();
        auto rider = state.pose.body;
        if (world_->campaign &&
            std::ranges::contains(world_->campaign->horses, state.keyid, &Horse::rider)) {
            body[3].y += saddle_height;
            rider.height -= saddle_height;
            rider.eye_height -= saddle_height;
        }
        auto reaction =
            (state.dead && models.animation(CharacterAnimation::Death)) ||
                    (!state.dead && models.animation(CharacterAnimation::HitReact))
                ? glm::mat4{1}
                : character_reaction_transform(state.dead, state.reaction_time, state.pose.body);
        if (state.fall_remaining > 0 && !state.dead) {
            float elapsed = Fall::duration - state.fall_remaining;
            auto progress = std::min({elapsed / .42F, state.fall_remaining / .55F, 1.F});
            reaction = character_reaction_transform(true, progress * combat::death_duration,
                                                    state.pose.body);
            body[3].y += std::max(0.F, saddle_height - 4.9F * elapsed * elapsed);
        }
        if (world_->campaign &&
            std::ranges::contains(world_->campaign->wounded, state.keyid, &Casualty::person))
            reaction = character_reaction_transform(true, combat::death_duration, state.pose.body);
        if (!state.dead) {
            for (auto const &crime : world_->relations.crimes) {
                if (crime.offender != state.keyid || crime.sentence <= 0)
                    continue;
                auto const elapsed = crime.detention_duration() - crime.sentence;
                reaction = character_reaction_transform(true, std::min(elapsed, crime.sentence),
                                                        state.pose.body);
                break;
            }
        }
        models.character->state.world_transform =
            glm::scale(body, state.pose.transform().scale) * reaction *
            glm::scale(glm::mat4{1}, glm::vec3{state.proportions.scale});
        // Keep remote residents in simulation without skinning an entire continent.
        bool const nearby = glm::distance(local.pose.position(), state.pose.position()) <=
                            CharacterSnapshot::visibility_distance;
        models.character->state.visible = nearby;
        if (models.weapon)
            models.weapon->model->state.visible = nearby && !state.hammer_phase;
        if (state.hammer_phase && !models.mallet) {
            ModelAssetConfig config{};
            config.path = "builtin:mallet";
            config.first_person_hidden_nodes.clear();
            models.mallet = scene.add_model(resources_->instantiate(config, {}));
        }
        if (models.mallet) {
            auto &tool = models.mallet->state;
            tool.visible = nearby && state.hammer_phase.has_value();
            if (tool.visible) {
                float const swing =
                    .5F - .5F * std::cos(*state.hammer_phase * glm::two_pi<float>());
                auto hand =
                    models.mount
                        ? glm::vec3{models.character->node_world_matrix(*models.mount)[3]}
                        : state.pose.position() + state.pose.right() * .32F +
                              glm::vec3{0, state.pose.body.eye_height - .22F - .34F * swing, 0} +
                              state.pose.heading() * .48F;
                auto mat = glm::rotate(glm::translate(glm::mat4{1}, hand),
                                       glm::radians(state.pose.body_yaw()), glm::vec3{0, 1, 0});
                tool.world_transform = glm::rotate(mat, .12F - 2.F * swing, glm::vec3{1, 0, 0});
            }
        }
        auto const observer = first_person && state.keyid == local.keyid;
        auto const guard = glm::smoothstep(0.F, 1.F, models.guard_progress);
        models.character->state.use_view_indices = observer;
        models.shield->state.visible =
            nearby && !state.dead && state.equipment.contains(EquipmentType::Shield);
        models.shield->state.view_visible = !observer;
        if (models.shield->state.visible)
            models.shield->state.world_transform =
                body * glm::translate(glm::mat4{1}, glm::vec3{-.12F + .08F * guard,
                                                              rider.height * (.56F + .14F * guard),
                                                              -state.pose.body.half_width - .13F});
        models.helmet->state.view_visible = !observer;
        auto const head = state.equipment.find(EquipmentType::Head);
        models.helmet->state.visible =
            head != state.equipment.end() && head->second == game::iron_helmet.keyid;
        if (models.helmet->state.visible) {
            auto const scale = helmet_scale(state.pose.body.half_width);
            auto mount =
                body * reaction * glm::translate(glm::mat4{1}, glm::vec3{0, rider.eye_height, 0});
            glm::vec3 offset{0, 0.025F, 0.08F};
            if (models.eyes_mount)
                mount =
                    models.character->node_world_matrix(*models.eyes_mount) * models.eyes_offset;
            else if (models.head_mount) {
                mount = models.character->node_world_matrix(*models.head_mount);
                offset = {0, 0.08F, 0};
            }
            // The asset's visor faces +Z. The character/camera forward axis is -Z.
            auto const rigid_mount =
                glm::mat4{glm::vec4{glm::normalize(glm::vec3{mount[0]}), 0},
                          glm::vec4{glm::normalize(glm::vec3{mount[1]}), 0},
                          glm::vec4{glm::normalize(glm::vec3{mount[2]}), 0}, mount[3]};
            models.helmet->state.world_transform =
                glm::scale(glm::rotate(glm::translate(rigid_mount, offset * scale),
                                       glm::pi<float>(), glm::vec3{0, 1, 0}),
                           glm::vec3{scale});
        }
        models.helmet->state.visible &= nearby;
        if (models.weapon) {
            auto hand = models.mount
                            ? glm::vec3{models.character->node_world_matrix(*models.mount)[3]}
                            : state.pose.position() +
                                  glm::vec3{0, state.pose.body.eye_height - 0.3F, 0} +
                                  state.pose.right() * 0.35F;
            glm::mat4 orientation;
            if (models.weapon->action == WeaponAction::ToggleLight)
                orientation = glm::mat4_cast(
                    glm::quatLookAt(state.pose.look_direction(), glm::vec3{0, 1, 0}));
            else if (models.mount && models.weapon->action != WeaponAction::Torch)
                orientation = glm::mat4{glm::mat3{body} * glm::mat3{reaction}} *
                              glm::mat4_cast(models.character->state.node_rotation(*models.mount));
            else
                orientation = glm::rotate(glm::mat4{1}, glm::radians(state.pose.body_yaw()),
                                          glm::vec3{0, 1, 0});
            if (guard > 0 && can_guard(models.weapon->action)) {
                auto const blade = glm::normalize(glm::vec3{-.8F, .12F, -.6F});
                auto const raised = glm::quat_cast(body) * glm::rotation(glm::vec3{0, 1, 0}, blade);
                orientation =
                    glm::mat4_cast(glm::slerp(glm::quat_cast(orientation), raised, guard));
                models.weapon->model->state.reset_pose();
            }
            if ((models.weapon->action == WeaponAction::MeleeAttack ||
                 models.weapon->action == WeaponAction::ChopTree ||
                 models.weapon->action == WeaponAction::DigTerrain ||
                 models.weapon->action == WeaponAction::MineOre) &&
                state.attack_progress < 1 &&
                (state.attack_direction != AttackDirection::Overhead ||
                 models.weapon->action == WeaponAction::ChopTree ||
                 models.weapon->action == WeaponAction::DigTerrain ||
                 models.weapon->action == WeaponAction::MineOre)) {
                // The configured weapon's resting blade points along local +Y.
                auto const phase = state.attack_phase;
                if (!models.mount && models.weapon->action == WeaponAction::ChopTree &&
                    state.attack_direction == AttackDirection::Overhead)
                    hand.y -= combat::axe_lowering(state.pose.body.height, phase);
                auto blade =
                    combat::blade_endpoint(state.attack_direction, std::clamp(phase, 0.0F, 1.0F));
                glm::vec3 const rest{0, 0.70710678F, -0.70710678F};
                if (phase < 0)
                    blade = glm::mix(rest, blade, phase + 1);
                else if (phase > 1)
                    blade = glm::mix(blade, rest, phase - 1);
                auto const yaw =
                    glm::angleAxis(glm::radians(state.pose.body_yaw()), glm::vec3{0, 1, 0});
                orientation =
                    glm::mat4_cast(yaw * glm::rotation(glm::vec3{0, 1, 0}, glm::normalize(blade)));
                models.weapon->model->state.reset_pose();
            }
            if (state.ranged && (state.bow_draw || state.bow_release > 0)) {
                hand = state.pose.eye_position() + state.bow_aim * .22F - glm::vec3{0, .12F, 0};
                orientation = glm::mat4_cast(glm::rotation(glm::vec3{0, 0, -1}, state.bow_aim)) *
                              glm::rotate(glm::mat4{1}, glm::half_pi<float>(), glm::vec3{0, 1, 0});
            }
            models.weapon->model->state.world_transform =
                glm::translate(glm::mat4{1}, hand) * orientation;
        }
    }
}

void CharacterPresentation::update_lights(ParticleSystem &particles, std::size_t lighting_mode)
{
    for (std::size_t i = 0; i < character_models_.size(); ++i) {
        auto &models = character_models_[i];
        auto &light = *models.hand_light;
        auto const &state = world_->characters[active_[i]];
        bool const burning = models.character->state.visible && models.weapon &&
                             !state.hammer_phase && models.weapon->action == WeaponAction::Torch &&
                             !state.dead;

        if (burning) {
            light.parameters = particles.emit_torch(models.torch, models.keyid,
                                                    models.weapon->model->state.world_transform);
            light.enabled = lighting_mode == 0 || lighting_mode == 4;
            continue;
        }

        if (models.torch.burning) {
            models.torch.particles.clear();
            models.torch.burning = false;
        }
        light.parameters =
            to_light(scene::SpotLight{.base = {.color = {1.0F, 0.95F, 0.8F}, .intensity = 64},
                                      .inner_angle = glm::radians(15.0F),
                                      .outer_angle = glm::radians(30.0F)});
        light.enabled = models.character->state.visible && !state.hammer_phase &&
                        state.flashlight_on && models.weapon &&
                        models.weapon->action == WeaponAction::ToggleLight &&
                        (lighting_mode == 0 || lighting_mode == 3);
        if (light.enabled) {
            light.parameters.position =
                glm::vec3{models.weapon->model->state.world_transform * glm::vec4{0, 0, -0.25F, 1}};
            light.parameters.direction = glm::normalize(
                glm::vec3{models.weapon->model->state.world_transform * glm::vec4{0, 0, -1, 0}});
        }
    }
}

CharacterPreview CharacterPresentation::preview(CharacterId id, float yaw, float zoom) const
{
    auto const found = std::ranges::find(character_models_, id.value, &CharacterModels::keyid);
    if (found == character_models_.end()) {
        // A distant party member can still be inspected in the roster.
        scene::Scene scene;
        WorldSnapshot selection{.characters = {world_->character(id)},
                                .definitions = world_->definitions};
        selection.players.emplace(observer_, PlayerSnapshot{.character_id = id});
        CharacterPresentation portrait{selection, observer_, *resources_, *items_};
        portrait.sync(scene);
        portrait.update_instances(scene, false);
        return portrait.preview(id, yaw, zoom);
    }
    auto const normalization = glm::rotate(glm::mat4{1}, glm::radians(yaw), glm::vec3{0, 1, 0}) *
                               glm::inverse(world_->character(id).pose.transform().model_matrix());
    std::vector<scene::Model> models;
    auto const &equipment = world_->character(id).equipment;
    auto const head = equipment.find(EquipmentType::Head);
    auto *helmet = head != equipment.end() && head->second == game::iron_helmet.keyid
                       ? found->helmet
                       : nullptr;
    for (auto const *source :
         {found->character, helmet, found->weapon ? found->weapon->model : nullptr}) {
        if (!source)
            continue;
        auto model = *source;
        model.state.visible = true;
        model.state.world_transform = normalization * source->state.world_transform;
        models.push_back(std::move(model));
    }
    return make_preview(std::move(models), zoom);
}

glm::mat4 CharacterPresentation::observer_eye_transform() const
{
    auto const &observer = world_->player(observer_);
    auto const models =
        std::ranges::find(character_models_, observer.keyid, &CharacterModels::keyid);
    if (models != character_models_.end() && models->eyes_mount)
        return models->character->node_world_matrix(*models->eyes_mount) * models->eyes_offset;
    auto transform = world_->player(observer_).pose.transform().model_matrix();
    transform[3] = glm::vec4{world_->player(observer_).pose.eye_position(), 1.0F};

    return transform;
}

} // namespace lc1
