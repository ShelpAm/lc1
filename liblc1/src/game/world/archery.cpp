#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace lc1 {
namespace {
constexpr float radius = .02F;

GroundBounds flight_bounds(glm::vec3 from, glm::vec3 to)
{
    glm::vec2 const a{from.x, from.z}, b{to.x, to.z};
    return {glm::min(a, b) - radius, glm::max(a, b) + radius};
}

std::optional<float> intersect(Character const &actor, glm::vec3 from, glm::vec3 to)
{
    if (actor.dead() || actor.debug_flying())
        return {};
    float const w = actor.half_width() + radius;
    if (actor.position().x < std::min(from.x, to.x) - w ||
        actor.position().x > std::max(from.x, to.x) + w ||
        actor.position().z < std::min(from.z, to.z) - w ||
        actor.position().z > std::max(from.z, to.z) + w)
        return {};
    return segment_box_fraction(from, to, actor.position() - glm::vec3{w, radius, w},
                                actor.position() + glm::vec3{w, actor.height() + radius, w});
}
} // namespace

void GameWorld::archer_loadout(Character &actor, float distance)
{
    auto &ai = *actor.ai_controller();
    if (actor.dead() || actor.detained() || actor.attack_progress() < 1)
        return;
    if (ai.stowed_bow) {
        if (distance > 6 && actor.ammunition()) {
            auto const id = ai.stowed_bow;
            if (actor.equip(*game::find_resource(id), *weapons_.at(id)))
                ai.stowed_bow = 0;
        }
        return;
    }
    auto *weapon = actor.main_hand();
    if (!weapon || weapon->definition().kind() != WeaponKind::Ranged ||
        (distance > 2.8F && actor.ammunition()) || distance > 16)
        return;
    std::uint32_t backup = 0;
    for (auto const &[id, option] : weapons_)
        if (option->definition().kind() == WeaponKind::Melee && actor.bag().quantity_of(id) &&
            (!backup || id < backup))
            backup = id;
    if (backup && actor.equip(*game::find_resource(backup), *weapons_.at(backup)))
        ai.stowed_bow = weapon->definition().keyid();
}

bool GameWorld::aim_bow(Character &shooter, Character const &target,
                        WorldCollision const &collision, bool lob)
{
    auto const *weapon = shooter.main_hand();
    if (!weapon || weapon->definition().kind() != WeaponKind::Ranged || !shooter.ammunition() ||
        shooter.reacting_to_hit())
        return false;
    auto const &def = weapon->definition();
    auto const from = shooter.eye_position();
    auto const to = target.position() + glm::vec3{0, target.height() * .71F, 0};
    float const range = def.property().range;
    float const distance = glm::distance(from, to);
    if (distance <= 0 || distance > range)
        return false;
    auto const g = settings_.physics.gravity;
    float const speed = bow_profile(def.keyid()).speed;
    float flight = distance / speed;
    glm::vec3 launch{};
    // Iterate the intercept time using the last measured target velocity. Lob at reduced speed.
    lob = lob && distance > 5 && g > 0 && def.keyid() != game::crossbow.keyid;
    for (int pass = 0; pass < 5; ++pass) {
        auto delta = to + target.velocity() * flight - from;
        float const d2 = glm::dot(delta, delta);
        if (d2 < .001F || d2 > range * range)
            return false;
        if (lob) {
            auto const flat = glm::length(glm::vec2{delta.x, delta.z});
            float const rise = .85F * flat - delta.y;
            if (rise <= 0)
                return false;
            flight = std::sqrt(2 * rise / g);
        }
        else {
            float const b = speed * speed - g * delta.y;
            float const det = b * b - g * g * d2;
            if (det < 0 || b <= 0)
                return false;
            flight = std::sqrt(2 * d2 / (b + std::sqrt(det)));
        }
        delta.y += .5F * g * flight * flight;
        launch = delta / flight;
    }
    if (lob && glm::length(launch) > speed)
        return false;
    auto start = from;
    // Gravity changes only Y. All segments share the same XZ corridor.
    auto const candidates = characters_in(flight_bounds(from, from + launch * flight));
    int const segments = lob ? 12 : 3;
    for (int i = 1; i <= segments; ++i) {
        float const t = flight * float(i) / float(segments);
        auto const end = from + launch * t - glm::vec3{0, .5F * g * t * t, 0};
        if (collision.segment_blocked(start, end, radius))
            return false;
        for (auto const *other : candidates)
            if (other != &shooter && other != &target && intersect(*other, start, end))
                return false;
        start = end;
    }
    glm::vec2 retreat{};
    auto flat = glm::vec2{from.x - to.x, from.z - to.z};
    if (distance < 5 && glm::length(flat) > .01F) {
        flat = glm::normalize(flat);
        if (!collision.segment_blocked(from, from + glm::vec3{flat.x, 0, flat.y},
                                       shooter.half_width()))
            retreat = flat;
    }
    shooter.ai_controller()->draw_bow(glm::normalize(launch), lob ? glm::length(launch) / speed : 0,
                                      retreat);
    return true;
}

void GameWorld::update_arrows(float dt)
{
    for (auto &item : dropped_items_) {
        auto &impact = item.impact.value();
        if (!impact || !impact->attached)
            continue;
        auto it = characters_.find(impact->attached);
        if (it == characters_.end()) {
            impact->attached = 0;
            continue;
        }
        auto const &actor = *it->second;
        float const angle = glm::radians(actor.body_yaw() - impact->yaw);
        auto rotate = [&](std::array<float, 3> &v) {
            auto const x = v[0], z = v[2];
            v[0] = std::cos(angle) * x + std::sin(angle) * z;
            v[2] = std::cos(angle) * z - std::sin(angle) * x;
        };
        rotate(impact->direction);
        rotate(impact->offset);
        impact->yaw = actor.body_yaw();
        auto const pos = actor.position();
        item.position = {pos.x + impact->offset[0], pos.y + impact->offset[1] * actor.height(),
                         pos.z + impact->offset[2]};
        if (actor.dead()) {
            impact->attached = 0;
            item.position[1] = pos.y + .18F;
        }
    }

    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    glm::vec3 const gravity{0, -settings_.physics.gravity, 0};
    std::erase_if(arrows_, [&](Arrow &arrow) {
        for (float left = dt; left > 0;) {
            float const step = std::min(left, 1.F / 60);
            left -= step;
            auto const displacement = (arrow.velocity + .5F * step * gravity) * step;
            float const length = glm::length(displacement);
            auto const start = arrow.position;
            auto end =
                start + displacement * (length > arrow.remaining ? arrow.remaining / length : 1.F);
            Character *victim = nullptr;
            for (auto *other : characters_in(flight_bounds(start, end))) {
                if (other->id() == arrow.shooter)
                    continue;
                if (auto hit = intersect(*other, start, end)) {
                    end = glm::mix(start, end, *hit);
                    victim = other;
                }
            }
            bool const blocked = collision.segment_blocked(start, end, radius);
            if (blocked || victim) {
                if (blocked) {
                    victim = nullptr;
                    auto low = start;
                    for (int i = 0; i < 9; ++i) {
                        auto mid = (low + end) * .5F;
                        if (collision.segment_blocked(start, mid, radius))
                            end = mid;
                        else
                            low = mid;
                    }
                }
                auto const dir = length > 0 ? displacement / length : glm::vec3{0, -1, 0};
                ArrowImpact impact{++impact_serial_, 0, {}, {dir.x, dir.y, dir.z}, 0};
                if (victim) {
                    impact.attached = victim->id().value;
                    impact.yaw = victim->body_yaw();
                    auto offset = end - victim->position();
                    float const height = offset.y / victim->height();
                    if (victim->blocks_with_shield(start)) {
                        offset = victim->body_heading() * (victim->half_width() + .13F) -
                                 victim->right() * .12F;
                        offset.y = victim->height() * std::clamp(height, .34F, .78F);
                        end = victim->position() + offset;
                    }
                    else {
                        auto &shooter = character(arrow.shooter);
                        bool const head = height > .83F;
                        bool const limb =
                            !head && (height < .43F || std::abs(glm::dot(offset, victim->right())) >
                                                           victim->half_width() * .72F);
                        auto const slot = head            ? EquipmentType::Head
                                          : height < .43F ? EquipmentType::Foot
                                                          : EquipmentType::Body;
                        auto const gear = victim->equipment().find(slot);
                        float const armor = gear == victim->equipment().end()
                                                ? 0.F
                                                : gear->second->property().armor;
                        bool const bodkin = arrow.ammo == game::bodkin.keyid;
                        bool const broad = arrow.ammo == game::broadhead.keyid;
                        float const protection =
                            std::max(0.F, armor - arrow.penetration - (bodkin ? 3.F : 0.F));
                        float damage = arrow.damage *
                                       (head   ? 2.F
                                        : limb ? .6F
                                               : 1.F) *
                                       (bodkin  ? .9F
                                        : broad ? 1.3F
                                                : 1.F) /
                                       (1 + protection * (broad ? .75F : .3F));
                        if (damage > 0) {
                            auto const before = victim->hit_sequence();
                            resolve_hit(shooter, *victim, damage);
                            if (victim->party()->raid_zone() && victim->hit_sequence() != before &&
                                !victim->dead() && shooter.party() != victim->party() &&
                                is_hostile(*victim, shooter))
                                retaliations_[victim->id().value] = {shooter.id(),
                                                                     schedule_time_ + 10};
                            if (shooter.party() != victim->party())
                                shooter.practice_archery();
                        }
                    }
                    impact.offset = {offset.x, offset.y / victim->height(), offset.z};
                }
                dropped_items_.push_back(
                    {arrow.ammo, {end.x, end.y, end.z}, {}, std::optional{impact}});
                return true;
            }
            arrow.remaining -= length;
            if (arrow.remaining <= 0) {
                if (auto y = continent_.ground_height({end.x, end.z}))
                    dropped_items_.push_back({arrow.ammo, {end.x, *y, end.z}});
                return true;
            }
            arrow.position = end;
            arrow.velocity += gravity * step;
        }
        return false;
    });
    // Shots released at this tick boundary start flying on the next step.
    for (auto *actor : active_)
        if (auto shot = actor->take_arrow())
            arrows_.push_back(*shot);
}
} // namespace lc1
