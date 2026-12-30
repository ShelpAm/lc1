#include "lc1/game/world/character-presentation.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/scene/lights/spot-light.hpp"
#include <algorithm>
#include <format>
#include <glm/gtx/intersect.hpp>
#include <glm/gtx/quaternion.hpp>
#include <limits>
#include <ranges>

namespace lc1 {

void AlternateMotion::update(scene::ModelState &pose, CharacterSnapshot const &actor,
                             float delta_seconds, bool mounted)
{
    if (!clip_)
        return;
    float time = 0;
    if (pose.use_alternate_layer && !actor.dead) {
        auto const duration = pose.definition().animations()[*clip_].duration();
        bool const active = (actor.moving && !mounted) || actor.crouch_amount > 0;
        float const step = active ? delta_seconds : -delta_seconds / 3;
        // The layer may become visible partway through a crouch.
        time = std::clamp(time_ + step, duration * actor.crouch_amount, duration);
    }
    else if (time_ == 0)
        return;
    pose.overlay_animation(*clip_, time);
    time_ = time;
}

EyeMount::EyeMount(scene::ModelState const &rest, std::size_t node, glm::mat4 const &offset)
    : node_(node), offset_(offset), rest_(animated_transform(rest))
{
}

glm::mat4 EyeMount::animated_transform(scene::ModelState const &model) const
{
    return model.node_world_matrix(node_) * offset_;
}

glm::mat4 EyeMount::camera_transform(scene::ModelState const &model,
                                     CharacterSnapshot const &actor) const
{
    if (actor.dead || actor.fall_remaining > 0)
        return animated_transform(model);

    // Keep the authored eye alignment. Posture, leg length and saddle height are already
    // reflected in the gameplay eye height, independently of the animated head.
    auto const scale = actor.proportions.scale;
    auto eye = glm::scale(actor.pose.transform().rigid_matrix(), glm::vec3{scale}) * rest_;
    eye[3].y += actor.pose.body.eye_height - actor.base_body.eye_height * scale;
    if (actor.moving) {
        auto const rise = animated_transform(model)[3].y - eye[3].y;
        eye[3].y += std::clamp(rise * .15F, -.015F, .015F);
    }
    return eye;
}

static bool uses_humanoid_rig(MotionProfile profile)
{
    return profile == MotionProfile::Knight || profile == MotionProfile::Bandit ||
           profile == MotionProfile::Villager;
}

bool CharacterPresentation::sync(scene::Scene &scene)
{
    auto const &roster = world_->characters;
    auto const &observer = world_->player(observer_);
    auto const origin = observer.pose.position();
    bool ready = true;
    for (auto &[id, model] : placeholders_)
        model->state.visible = false;
    auto const mounted = [&](std::uint32_t id) {
        return world_->campaign &&
               std::ranges::contains(world_->campaign->horses, id, &Horse::rider);
    };
    active_.clear();
    {
        auto existing = character_models_.begin();
        for (std::size_t i = 0; i < roster.size(); ++i) {
            auto const &person = roster[i];
            while (existing != character_models_.end() && existing->keyid < person.keyid)
                ++existing;
            bool const resident =
                existing != character_models_.end() && existing->keyid == person.keyid;
            auto const distance = glm::distance(origin, person.pose.position());
            if (resident && distance <= person.resident_range()) {
                existing->mounted = mounted(person.keyid);
                active_.push_back(i);
                continue;
            }
            // Look ahead without instantiating distant crowds.
            if (distance > person.prefetch_range(observer))
                continue;
            if (resources_->request(person, distance)) {
                if (distance <= person.visible_range() + 20.F)
                    active_.push_back(i);
                continue;
            }
            ready = false;
            if (distance > person.visible_range())
                continue;
            auto &proxy = placeholders_[person.keyid];
            if (!proxy)
                proxy = scene.add_model(resources_->instantiate({}, {}));
            auto const height = person.base_body.scaled(person.proportions).height;
            proxy->state.world_transform = glm::scale(person.pose.transform().rigid_matrix(),
                                                      glm::vec3(height / CharacterBody{}.height));
            proxy->state.visible = true;
        }
    }
    std::erase_if(placeholders_, [&](auto const &entry) {
        if (entry.second->state.visible)
            return false;
        scene.remove_model(entry.second);
        return true;
    });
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
        return ready;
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

        auto body = resources_->instantiate(config.asset(), character.base_body);
        auto const &definition = body.state.definition();
        std::optional<EyeMount> eyes_mount;
        if (!config.eyes.value().empty()) {
            auto const node = definition.find_node(config.eyes.value());
            if (!node)
                throw Error("character model is missing eyes mount {}", config.eyes.value());
            eyes_mount.emplace(body.state, *node, config.eyes_offset.value().transform().matrix());
        }
        body.state.world_transform = character.pose.transform().model_matrix();
        body.state.use_alternate_layer = alternate_outfits_.contains(character.keyid);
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
                // A skinned strike already turns the blade through the animated grip.
                if (mount && animations[static_cast<std::size_t>(CharacterAnimation::Attack)] &&
                    weapon_definition.action() == WeaponAction::MeleeAttack)
                    animation.reset();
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
        next.push_back(
            {.keyid = character.keyid,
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
             .animations = animations,
             .crouch_animation = find_animation(*config.crouch_animation),
             .alternate_motion = AlternateMotion{definition},
             .gait = GaitRig::bind(
                 definition, animations[static_cast<std::size_t>(CharacterAnimation::Walk)],
                 animations[static_cast<std::size_t>(CharacterAnimation::Sprint)]),
             .left_hand = HandRig::bind(definition, mount, true),
             .right_hand = HandRig::bind(definition, mount, false),
             .mounted = mounted(character.keyid)});
        if (config.motion_profile.value() == MotionProfile::Remiel) {
            next.back().remiel_motion.emplace(model->state.definition());
            next.back().prone_animation = find_animation("Prone");
        }
    }
    character_models_ = std::move(next);
    return ready;
}

scene::Model const &CharacterPresentation::character_model(std::uint32_t keyid) const
{
    if (auto it = placeholders_.find(keyid); it != placeholders_.end())
        return *it->second;
    auto const found = std::ranges::find(character_models_, keyid, &CharacterModels::keyid);
    if (found == character_models_.end())
        throw Error("unknown character model {}", keyid);
    return *found->character;
}

scene::Model const *CharacterPresentation::weapon_model(std::uint32_t keyid) const
{
    if (placeholders_.contains(keyid))
        return nullptr;
    auto const found = std::ranges::find(character_models_, keyid, &CharacterModels::keyid);
    if (found == character_models_.end())
        throw Error("unknown character model {}", keyid);
    if (found->mallet && found->mallet->state.visible)
        return found->mallet;
    return found->weapon ? found->weapon->model : nullptr;
}

// The simulation hits a body box. Resolve the visible surface once, in the pose
// displayed when the impact arrives. Do not pick a new limb as the actor moves.
static std::size_t arrow_joint(scene::Model const &model, glm::vec3 &point, glm::vec3 direction,
                               float height)
{
    auto const &pose = model.state;
    auto const matrices = pose.model_matrices();
    // Hands and feet can reach outside the collision box on the incoming side.
    auto const from = point - direction * height;
    auto const ray = direction * (2 * height);
    float first = 1.F;
    std::optional<std::size_t> joint;
    auto const skins = model.asset->skins();
    std::vector<glm::mat4x3> palette;
    std::vector<glm::vec3> vertices;
    std::vector<float> weights;
    for (std::size_t i = 0; i < skins.size(); ++i) {
        auto const &mesh = skins[i];
        if (!pose.mesh_index(mesh.node))
            continue;
        auto const &skin = mesh.skin;
        palette.resize(skin.joints.size());
        glm::vec3 lo{std::numeric_limits<float>::max()}, hi{std::numeric_limits<float>::lowest()};
        for (auto const &box : model.asset->skin_binding(i).bounds) {
            auto const k = box.node;
            palette[k] =
                pose.world_transform * matrices[skin.joints[k]] * skin.inverse_bind_matrices[k];
            auto const bounds = scene::transformed_bounds(palette[k], box.bounds);
            lo = glm::min(lo, bounds[0]);
            hi = glm::max(hi, bounds[1]);
        }
        if (!segment_box_fraction(from, from + ray * first, lo, hi))
            continue;

        // Only skin positions of intersected primitives. No GPU readback.
        vertices.resize(mesh.vertices.size());
        for (std::size_t j = 0; j < vertices.size(); ++j)
            vertices[j] = scene::ModelState::skin_transform(mesh.influences[j], palette) *
                          glm::vec4{mesh.vertices[j].position, 1};
        for (std::size_t j = 0; j < mesh.indices.size(); j += 3) {
            auto const *triangle = mesh.indices.data() + j;
            glm::vec2 uv;
            float t;
            if (!glm::intersectRayTriangle(from, ray, vertices[triangle[0]], vertices[triangle[1]],
                                           vertices[triangle[2]], uv, t) ||
                t < 0 || t >= first)
                continue;
            first = t;
            // Interpolate the triangle's skin weights at the contact. A rigid
            // shaft follows the dominant joint even at a blended elbow.
            weights.assign(skin.joints.size(), 0.F);
            glm::vec3 const bary{1 - uv.x - uv.y, uv.x, uv.y};
            for (int v = 0; v < 3; ++v) {
                auto const &influence = mesh.influences[triangle[v]];
                for (int k = 0; k < 4; ++k)
                    if (influence.weights[k] > 0)
                        weights[influence.joints[k]] += bary[v] * influence.weights[k];
            }
            joint = skin.joints[std::ranges::max_element(weights) - weights.begin()];
        }
    }

    // Rigid residents keep mesh-local bounds. If the collision box caught a
    // glancing shot through a gap in the mesh, use the closest body part.
    float nearest = std::numeric_limits<float>::max();
    std::size_t fallback = 0;
    glm::vec3 surface = point;
    auto consider = [&](std::size_t node, std::array<glm::vec3, 2> const &bounds) {
        auto const world = pose.world_transform * matrices[node];
        auto const inverse = glm::inverse(world);
        auto const start = glm::vec3{inverse * glm::vec4{from, 1}};
        auto const end = start + glm::mat3{inverse} * ray;
        if (auto t = segment_box_fraction(start, end, bounds[0], bounds[1]); t && *t < first) {
            first = *t;
            joint = node;
        }
        if (joint)
            return;
        auto const p = glm::clamp(glm::vec3{inverse * glm::vec4{point, 1}}, bounds[0], bounds[1]);
        auto const contact = glm::vec3{world * glm::vec4{p, 1}};
        float const distance = glm::distance(contact, point);
        if (distance < nearest) {
            nearest = distance;
            fallback = node;
            surface = contact;
        }
    };
    if (skins.empty()) {
        for (std::size_t node = 0; node < matrices.size(); ++node)
            if (auto mesh = pose.mesh_index(node))
                consider(node, model.asset->meshes()[*mesh].bounds());
    }
    else if (!joint)
        for (auto const &box : model.asset->joint_bounds())
            consider(box.node, box.bounds);
    point = joint ? from + ray * first : surface;
    return joint.value_or(fallback);
}

void CharacterPresentation::attach_arrow(ArrowImpact const &hit, glm::vec3 &point,
                                         glm::vec3 &direction)
{
    auto const actor =
        std::ranges::lower_bound(character_models_, hit.attached, {}, &CharacterModels::keyid);
    if (actor == character_models_.end() || actor->keyid != hit.attached)
        return;
    bool const shield = hit.shield.value();
    if (shield && !actor->shield->state.visible)
        return;
    auto mount = [&](std::size_t node) {
        return shield ? actor->shield->state.world_transform
                      : actor->character->node_world_matrix(node);
    };
    auto &anchors = actor->arrows;
    auto anchor = std::ranges::find(anchors, hit.serial, &ArrowAnchor::serial);
    if (anchor == anchors.end()) {
        auto const index = active_[actor - character_models_.begin()];
        auto const height = world_->characters[index].pose.body.height;
        auto const node = shield ? 0 : arrow_joint(*actor->character, point, direction, height);
        auto const inverse = glm::inverse(mount(node));
        anchors.push_back({hit.serial, node, glm::vec3{inverse * glm::vec4{point, 1}},
                           glm::mat3{inverse} * direction});
        return;
    }
    auto const matrix = mount(anchor->node);
    point = glm::vec3{matrix * glm::vec4{anchor->point, 1}};
    direction = glm::normalize(glm::mat3{matrix} * anchor->direction);
}

void CharacterPresentation::prepare_animation(float delta_seconds)
{
    for (std::size_t i = 0; i < character_models_.size(); ++i) {
        auto &models = character_models_[i];
        auto const &state = world_->characters[active_[i]];
        auto &pose = models.character->state;
        models.sprint_weight = 0;
        auto const last_direction = models.gait_direction;
        auto const horizontal_speed = glm::length(state.horizontal_velocity);
        if (state.moving && !models.mounted && horizontal_speed > 0) {
            // Free look changes the camera, not the reference frame of the legs.
            auto const velocity = state.horizontal_velocity;
            auto const local = glm::transpose(glm::mat3(state.pose.transform().rigid_matrix())) *
                               glm::vec3{velocity.x, 0, velocity.y};
            auto const direction = glm::vec2{local.x, local.z} / horizontal_speed;
            // Shorten the stride through a reversal rather than turning the actor around.
            float const blend =
                models.gait_direction == glm::vec2{} ? 1.F : 1.F - std::exp(-delta_seconds / .05F);
            models.gait_direction = glm::mix(models.gait_direction, direction, blend);
        }
        else
            models.gait_direction = {};
        float sprint_weight = 0;
        auto locomotion = models.animation(CharacterAnimation::Idle);
        float rate = 1;
        if (state.moving && !models.mounted) {
            auto const walk = models.animation(CharacterAnimation::Walk);
            auto const run = models.animation(CharacterAnimation::Sprint);
            auto const profile = state.model->motion_profile.value();
            float const speed = horizontal_speed / state.proportions.scale;
            if (walk && run && models.gait && uses_humanoid_rig(profile) &&
                models.gait->walk.speed > 0 &&
                models.gait->sprint.speed > models.gait->walk.speed &&
                models.gait->walk.left_contact == models.gait->sprint.left_contact) {
                // Blend phase-aligned clips at the measured support-foot speeds.
                float const gait_speed = speed / state.proportions.leg_height_scale;
                float const slow = models.gait->walk.speed;
                float const fast = models.gait->sprint.speed;
                auto const clips = pose.definition().animations();
                float const walk_time = clips[*walk].duration();
                float const run_time = clips[*run].duration();
                // Interpolate cadence. The pose weight is the fraction of a stride
                // contributed by running cycles at this cadence.
                float const blend = std::clamp((gait_speed - slow) / (fast - slow), 0.F, 1.F);
                float const cadence = std::lerp(1.F / walk_time, 1.F / run_time, blend);
                sprint_weight = blend / (run_time * cadence);
                float const stride = std::lerp(slow * walk_time, fast * run_time, sprint_weight);
                // A full forward sprint throws the trailing foot up behind the hip.
                // Side steps and backpedalling use a lower, quicker stride.
                float const lateral = glm::smoothstep(-.7F, 0.F, models.gait_direction.y);
                sprint_weight *= 1.F - .65F * lateral;
                locomotion = walk;
                rate = gait_speed * walk_time / (stride * (1.F - .22F * lateral * blend));
            }
            else if (state.running && run) {
                locomotion = run;
                rate = speed / 2.8F;
            }
            else if (walk) {
                locomotion = walk;
                rate = speed / 1.75F;
            }
        }
        // Crossfade from the displayed gait, including a turn or a partial transition.
        // Remove grip, aiming and other upper-body layers first: they will be applied again.
        auto const restore = [&](std::size_t end) {
            while (models.proportion_pose.size() > end) {
                auto const &[node, transform] = models.proportion_pose.back();
                pose.set_local_transform(node, transform);
                models.proportion_pose.pop_back();
            }
        };
        restore(models.gait_end);
        auto const prior = pose.playback();
        float start_time = 0;
        if (prior && prior->looping && locomotion && prior->animation != *locomotion &&
            !models.remiel_motion && !models.mounted) {
            models.previous_gait.assign_range(pose.local_transforms());
            models.gait_elapsed = 0;
            models.gait_duration = .16F;
            models.gait_travel.reset();
            if (models.gait) {
                auto const idle = models.animation(CharacterAnimation::Idle);
                auto const clips = pose.definition().animations();
                auto const duration = clips[prior->animation].duration();
                auto const phase = duration > 0 ? static_cast<float>(prior->time / duration) : 0.F;
                if (locomotion == idle || prior->animation == idle)
                    models.gait_travel.emplace(0.F);
                if (locomotion == idle) {
                    // Slow the recovery for long strides, without moving the gameplay body.
                    if (prior->rate > 0)
                        models.gait_duration =
                            std::clamp(.51F * duration / prior->rate, .46F, 1.10F);
                    models.stop = models.gait->plan_stop(pose, last_direction);
                }
                else {
                    // Preserve the support phase across a walk/run change.
                    auto const &next = models.gait->cycle(*locomotion);
                    float start =
                        glm::fract(phase - models.gait->cycle(prior->animation).left_contact +
                                   next.left_contact);
                    if (prior->animation == idle) {
                        float const cycle = clips[*locomotion].duration();
                        float const stride =
                            rate > 0 ? cycle * horizontal_speed / (rate * state.proportions.scale)
                                     : 0;
                        auto const support = models.gait->plan_stop(pose, models.gait_direction);
                        bool const left = !support || support->left;
                        float const ahead =
                            support ? glm::dot(support->ankle, support->direction) : 0;
                        float const mid = next.mid_stance;
                        float const contact =
                            stride > 0 ? std::clamp(mid - ahead / stride, 0.F, mid) : 0;
                        start = glm::fract(next.left_contact + contact + (left ? 0.F : .5F));
                        // Give the trailing leg time to reach its swing phase.
                        if (rate > 0) {
                            float const blend = std::max(.14F, mid - contact + .075F);
                            models.gait_duration = std::max(.14F, blend * cycle / rate);
                        }
                    }
                    models.stop.reset();
                    start_time = start * clips[*locomotion].duration();
                }
            }
        }
        restore(0);
        if (models.remiel_motion)
            models.remiel_motion->restore(pose);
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
        auto const playback = pose.playback();
        bool const action_playing =
            !state.timed_animation && playback && !playback->looping &&
            playback->animation != models.crouch_animation &&
            playback->animation != models.prone_animation &&
            (playback->animation != body_attack || state.attack_progress < 1) &&
            playback->time < pose.definition().animations()[playback->animation].duration();
        if (action_playing)
            continue;

        if (locomotion) {
            if (!playback || !playback->looping || playback->animation != *locomotion)
                pose.play_animation(*locomotion, true, start_time);
            pose.set_playback_rate(rate);
            models.sprint_weight = sprint_weight;
        }
        else if (playback)
            pose.reset_pose();
    }
}

void CharacterPresentation::finish_animation(float delta_seconds, WorldCollision const &collision)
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
        if (!state.dead && !models.gait && models.crouch_animation && state.crouch_amount > 0) {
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
        auto &pose = models.character->state;
        auto const profile = state.model->motion_profile.value();
        float const bend =
            models.crouch_animation ? 0.F : glm::smoothstep(0.F, 1.F, state.crouch_amount);
        if (models.gait && !models.mounted && !state.dead) {
            auto const playback = pose.playback();
            auto const timed = state.timed_animation;
            bool const moving =
                models.gait_direction != glm::vec2{} && playback &&
                (playback->looping || (timed && timed->clip != CharacterAnimation::Attack &&
                                       timed->clip != CharacterAnimation::HitReact));
            constexpr glm::vec2 forward{0, -1};
            auto direction = moving ? models.gait_direction : forward;
            if (moving && timed) {
                using enum CharacterAnimation;
                float const t = glm::smoothstep(0.F, timed->duration, timed->seconds);
                if (timed->clip == WalkStart || timed->clip == SprintStart)
                    direction = glm::mix(forward, direction, t);
                else if (timed->clip == WalkStopLeft || timed->clip == WalkStopRight ||
                         timed->clip == SprintStopLeft || timed->clip == SprintStopRight)
                    direction = glm::mix(direction, forward, t);
            }
            if (bend > 0 || glm::distance(direction, forward) > .0001F) {
                float stride = 0;
                if (moving && playback->rate > 0) {
                    float const period =
                        timed ? timed->duration
                              : pose.definition().animations()[playback->animation].duration() /
                                    playback->rate;
                    stride =
                        period * glm::length(state.horizontal_velocity) / state.proportions.scale;
                }
                models.gait->apply(pose, direction, stride, .29F * bend, models.proportion_pose);
            }
        }
        if (!models.previous_gait.empty() || models.stop) {
            auto const playback = pose.playback();
            if (!playback || !playback->looping || models.mounted ||
                (models.stop &&
                 playback->animation != models.animation(CharacterAnimation::Idle))) {
                models.previous_gait.clear();
                models.stop.reset();
            }
            else {
                models.gait_elapsed =
                    std::min(models.gait_duration, models.gait_elapsed + delta_seconds);
                auto const progress = models.gait_elapsed / models.gait_duration;
                if (progress < 1 || models.stop) {
                    if (models.gait_travel && state.moving)
                        *models.gait_travel +=
                            models.gait_direction * (glm::length(state.horizontal_velocity) *
                                                     delta_seconds / state.proportions.scale);
                    blend_gait(pose, models.gait ? &*models.gait : nullptr,
                               models.previous_gait.empty()
                                   ? pose.local_transforms()
                                   : std::span<scene::NodeTransform const>{models.previous_gait},
                               progress, models.gait_travel, models.proportion_pose, models.stop);
                }
                if (progress == 1)
                    models.previous_gait.clear();
            }
        }
        models.gait_end = models.proportion_pose.size();
        if (models.gait && models.crouch_animation && state.crouch_amount > 0 && !models.mounted &&
            !state.dead && !state.timed_animation && (!pose.playback() || pose.playback()->looping))
            models.gait->crouch(pose, *models.crouch_animation, state.crouch_amount,
                                models.proportion_pose);
        // Keep terrain correction out of the next gait transition. A sampled
        // attack, hit reaction or fall owns the whole lower body.
        if (models.gait && !models.mounted && !state.dead && !state.pose.debug_flying &&
            state.fall_remaining == 0 && state.prone_amount == 0 &&
            state.reaction_time >= combat::hit_duration && state.attack_progress >= 1 &&
            (!pose.playback() || pose.playback()->looping || state.timed_animation)) {
            auto const placement = glm::scale(state.pose.transform().model_matrix(),
                                              glm::vec3{state.proportions.scale});
            models.gait->place_feet(pose, collision, placement, state.pose.body,
                                    models.proportion_pose);
        }
        // Apply rotations in model space after sampling the humanoid rig.
        auto pitch = [&](std::string_view name, float angle, float roll = 0.F) {
            auto const node = pose.definition().find_node(name);
            if (!node)
                return;
            auto local = pose.local_transforms()[*node];
            models.proportion_pose.emplace_back(*node, local);
            auto const parent = pose.definition().nodes()[*node].parent_index;
            auto const basis =
                parent ? glm::inverse(pose.node_rotation(*parent)) : glm::quat{1, 0, 0, 0};
            local.rotation = glm::angleAxis(angle, basis * glm::vec3{1, 0, 0}) * local.rotation;
            if (roll != 0)
                local.rotation = glm::angleAxis(roll, basis * glm::vec3{0, 0, 1}) * local.rotation;
            pose.set_local_transform(*node, local);
        };
        if (models.mounted) {
            pitch("thigh_l", .8F, -.5F);
            pitch("thigh_r", .8F, .5F);
            pitch("calf_l", -1.1F);
            pitch("calf_r", -1.1F);
            pitch("foot_l", .3F);
            pitch("foot_r", .3F);
        }
        else if (!state.dead && models.gait) {
            if (bend > 0) {
                pitch("spine_01", -.48F * bend);
                pitch("neck_01", .4F * bend);
                pitch("upperarm_l", .8F * bend);
                pitch("upperarm_r", .8F * bend);
            }
            else if (!state.moving && state.attack_progress >= 1 && state.pointing &&
                     profile == MotionProfile::Villager) {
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
            apply_archery(models.character->state, state.main_hand == game::crossbow.keyid,
                          state.bow_draw.value_or(1), state.bow_release, aim,
                          models.proportion_pose);
        }
        // Blend only the pose. The simulation handles the guard immediately.
        if (state.guard) {
            auto const axis = combat::guard_axis(*state.guard);
            if (models.guard_progress == 0)
                models.guard_axis = axis;
            else {
                auto const delta = axis - models.guard_axis;
                auto const step = 2.F * delta_seconds / combat::windup;
                models.guard_axis += glm::clamp(delta, -step, step);
            }
            models.guard_progress =
                std::min(1.F, models.guard_progress + delta_seconds / combat::windup);
        }
        else if (state.dead || state.reaction_time < combat::hit_duration ||
                 state.attack_progress < 1 || state.hammer_phase || state.bow_draw)
            models.guard_progress = 0;
        else
            models.guard_progress =
                std::max(0.F, models.guard_progress - delta_seconds / combat::windup);
        if (models.guard_progress > 0)
            apply_guard(models.character->state, models.guard_axis,
                        glm::smoothstep(0.F, 1.F, models.guard_progress), models.proportion_pose);
        else if (state.hammer_phase)
            apply_punch(models.character->state, AttackDirection::Overhead, *state.hammer_phase,
                        models.proportion_pose);
        else if (!state.dead && !state.main_hand && state.attack_progress < 1)
            apply_punch(models.character->state, state.attack_direction, state.attack_phase,
                        models.proportion_pose);
        else if (!state.dead && models.weapon && models.mount &&
                 models.weapon->action == WeaponAction::MeleeAttack) {
            if (state.attack_progress < 1) {
                if (state.attack_direction != AttackDirection::Overhead)
                    apply_sword_strike(pose, state.attack_direction, state.attack_phase,
                                       models.proportion_pose);
            }
            else if ((state.moving || !models.previous_gait.empty()) && !models.mounted &&
                     pose.playback() && pose.playback()->looping) {
                // The sprint clip pumps an empty hand back toward the shoulder.
                // Share the correction between elbow and wrist to carry the blade forward.
                auto const blade = pose.node_rotation(*models.mount) * glm::vec3{0, 1, 0};
                float const correction = -.45F - std::atan2(blade.z, blade.y);
                if (correction < 0) {
                    pitch("lowerarm_r", .55F * correction);
                    pitch("hand_r", .45F * correction);
                }
            }
        }
        models.alternate_motion.update(pose, state, delta_seconds, models.mounted);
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

void CharacterPresentation::toggle_outfit()
{
    auto const id = world_->player(observer_).keyid;
    auto const actor = std::ranges::find(character_models_, id, &CharacterModels::keyid);
    if (actor != character_models_.end() &&
        !std::ranges::contains(actor->character->state.definition().nodes(),
                               scene::MeshLayer::Alternate, &scene::ModelNode::layer))
        return;
    // A key press during streaming applies when the local model arrives.
    bool const alternate = !alternate_outfits_.erase(id);
    if (alternate)
        alternate_outfits_.insert(id);
    if (actor != character_models_.end())
        actor->character->state.use_alternate_layer = alternate;
}

void CharacterPresentation::update_instances(scene::Scene &scene, bool first_person)
{
    auto const &local = world_->player(observer_);
    for (auto &[id, model] : placeholders_)
        model->state.view_visible = !first_person || id != local.keyid;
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
        if (!models.arrows.empty())
            std::erase_if(models.arrows, [&](ArrowAnchor const &anchor) {
                return std::ranges::none_of(world_->dropped_items, [&](DroppedItem const &item) {
                    auto const &hit = item.impact.value();
                    return hit && hit->attached == state.keyid && hit->serial == anchor.serial;
                });
            });
        auto body = state.pose.transform().rigid_matrix();
        auto rider = state.pose.body;
        if (models.mounted) {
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
        bool const nearby =
            glm::distance(local.pose.position(), state.pose.position()) <= state.visible_range();
        models.character->state.visible = nearby;
        auto &pose = models.character->state;
        bool const aiming = models.weapon && state.ranged && !state.dead && !state.hammer_phase &&
                            (state.bow_draw || state.bow_release > 0);
        bool const shield = !state.dead && state.equipment.contains(EquipmentType::Shield);
        pose.use_alternate_meshes = models.weapon || state.hammer_phase;
        if (models.right_hand && pose.use_alternate_meshes)
            models.right_hand->close(pose, models.proportion_pose);
        if (models.left_hand && (aiming || shield))
            models.left_hand->close(pose, models.proportion_pose);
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
                if (models.right_hand && !state.dead)
                    tool.world_transform[3] =
                        glm::vec4{models.right_hand->reach(pose, hand, tool.world_transform[1],
                                                           models.proportion_pose),
                                  1};
            }
        }
        auto const observer = first_person && state.keyid == local.keyid;
        auto const guard = glm::smoothstep(0.F, 1.F, models.guard_progress);
        auto const axis = models.guard_axis;
        models.character->state.use_view_indices = observer;
        models.shield->state.visible = nearby && shield;
        models.shield->state.view_visible = !observer;
        if (models.shield->state.visible) {
            auto &shield_pose = models.shield->state.world_transform;
            shield_pose =
                body *
                glm::translate(glm::mat4{1},
                               glm::vec3{-.12F + (.08F + .24F * axis.x) * guard,
                                         rider.height * (.56F + (.03F + .11F * axis.y) * guard),
                                         -state.pose.body.half_width - .13F});
            if (models.left_hand && !aiming) {
                auto const handle = glm::vec3{shield_pose * glm::vec4{shield_handle, 1}};
                auto const palm =
                    models.left_hand->reach(pose, handle, shield_pose[1], models.proportion_pose);
                shield_pose[3] += glm::vec4{palm - handle, 0};
            }
        }
        models.helmet->state.view_visible = !observer;
        auto const head = state.equipment.find(EquipmentType::Head);
        models.helmet->state.visible =
            head != state.equipment.end() && head->second == game::iron_helmet.keyid;
        if (models.helmet->state.visible) {
            auto const scale = helmet_scale(state.base_body.scaled(state.proportions).half_width);
            auto mount =
                body * reaction * glm::translate(glm::mat4{1}, glm::vec3{0, rider.eye_height, 0});
            glm::vec3 offset{0, 0.025F, 0.08F};
            if (models.eyes_mount)
                mount = models.eyes_mount->animated_transform(models.character->state);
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
                float const side = std::abs(axis.x);
                auto const blade = glm::normalize(
                    glm::vec3{-.8F + .2F * axis.x, .06F * (1 + axis.y) + .74F * side, -.6F});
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
                auto const blade =
                    combat::blade_endpoint(state.attack_direction, std::clamp(phase, 0.0F, 1.0F));
                auto const yaw =
                    glm::angleAxis(glm::radians(state.pose.body_yaw()), glm::vec3{0, 1, 0});
                auto const strike = yaw * glm::rotation(glm::vec3{0, 1, 0}, glm::normalize(blade));
                float const weight = glm::smoothstep(0.F, 1.F, std::min(phase + 1, 2 - phase));
                orientation =
                    glm::mat4_cast(glm::slerp(glm::quat_cast(orientation), strike, weight));
                models.weapon->model->state.reset_pose();
            }
            if (aiming) {
                // Brace the butt of the stock at the shoulder. A bow needs
                // more clearance for the string hand beside the cheek.
                float const distance = state.main_hand == game::crossbow.keyid ? .22F : .34F;
                hand = state.pose.eye_position() + state.bow_aim * distance +
                       state.pose.right() * .12F - glm::vec3{0, .08F, 0};
                orientation = glm::mat4_cast(glm::rotation(glm::vec3{0, 0, -1}, state.bow_aim)) *
                              glm::rotate(glm::mat4{1}, glm::half_pi<float>(), glm::vec3{0, 1, 0});
            }
            auto const axes = glm::mat3{orientation};
            if (models.weapon->action == WeaponAction::RangedAttack) {
                auto const &config =
                    world_->definitions->weapons.at(*state.main_hand).model_config();
                auto const bow = bow_geometry(config.path.value());
                auto const shaft = axes * (bow.top - bow.bottom);
                if (aiming) {
                    std::optional<HandRig::Contact> draw;
                    if (models.right_hand && (bow.crossbow || state.bow_draw)) {
                        auto const grip = bow.crossbow
                                              ? bow.handle()
                                              : bow.nock(state.bow_draw, state.bow_release);
                        // Pull the string with the elbow out and back. The crossbow's
                        // trigger hand stays under the stock through the whole draw.
                        auto const elbow = bow.crossbow
                                               ? .45F * state.pose.right() - glm::vec3{0, 1, 0}
                                               : state.pose.right() - .6F * state.bow_aim -
                                                     glm::vec3{0, 1.F - *state.bow_draw, 0};
                        draw = HandRig::Contact{&*models.right_hand, hand + axes * grip,
                                                bow.crossbow ? shaft : axes[1], elbow};
                    }
                    if (models.left_hand) {
                        auto const support =
                            bow.crossbow ? glm::vec3{.38F, -.05F, 0} : bow.handle();
                        auto const offset = axes * support;
                        hand = models.left_hand->reach(pose, hand + offset,
                                                       bow.crossbow ? axes[0] : shaft,
                                                       models.proportion_pose, draw) -
                               offset;
                    }
                    else if (draw) {
                        hand += draw->hand->reach(pose, draw->position, draw->axis,
                                                  models.proportion_pose) -
                                draw->position;
                    }
                }
                else {
                    if (models.right_hand && !state.dead && !state.hammer_phase)
                        hand = models.right_hand->reach(pose, hand, shaft, models.proportion_pose);
                    hand -= axes * bow.handle();
                }
            }
            else if (models.right_hand && !state.hammer_phase && !state.dead) {
                auto const action = models.weapon->action;
                bool const light = action == WeaponAction::ToggleLight;
                // A free sword follows its authored socket. Independent item
                // rotations must carry the hand with them, including tool swings.
                if (light || action == WeaponAction::Torch || guard > 0 ||
                    state.attack_progress < 1) {
                    auto const shaft = light ? -axes[2] : axes[1];
                    hand = models.right_hand->reach(pose, hand, shaft, models.proportion_pose);
                }
                if (light)
                    hand += .085F * axes[2];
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

        if (models.torch.burning)
            models.torch = {};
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
    auto const normalization = glm::rotate(glm::mat4{1}, glm::radians(yaw), glm::vec3{0, 1, 0}) *
                               glm::inverse(world_->character(id).pose.transform().model_matrix());
    if (auto it = placeholders_.find(id.value); it != placeholders_.end()) {
        auto proxy = *it->second;
        proxy.state.world_transform = normalization * proxy.state.world_transform;
        return make_preview({std::move(proxy)}, zoom);
    }
    auto const found = std::ranges::find(character_models_, id.value, &CharacterModels::keyid);
    if (found == character_models_.end()) {
        // A distant party member can still be inspected in the roster.
        scene::Scene scene;
        WorldSnapshot selection{.characters = {world_->character(id)},
                                .definitions = world_->definitions};
        selection.players.emplace(observer_, PlayerSnapshot{.character_id = id});
        CharacterPresentation portrait{selection, observer_, *resources_, *items_};
        if (alternate_outfits_.contains(id.value))
            portrait.alternate_outfits_.insert(id.value);
        portrait.sync(scene);
        portrait.update_instances(scene, false);
        return portrait.preview(id, yaw, zoom);
    }
    std::vector<scene::Model> models;
    auto const &equipment = world_->character(id).equipment;
    auto const head = equipment.find(EquipmentType::Head);
    auto *helmet = head != equipment.end() && head->second == game::iron_helmet.keyid
                       ? found->helmet
                       : nullptr;
    for (auto const *source :
         std::array<scene::Model const *, 3>{found->character, helmet, weapon_model(id.value)}) {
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
        return models->eyes_mount->camera_transform(models->character->state, observer);
    auto transform = observer.pose.transform().model_matrix();
    transform[3] = glm::vec4{observer.pose.eye_position(), 1.0F};

    return transform;
}

} // namespace lc1
