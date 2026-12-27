#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"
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
    return actor.hitbox().intersect(from, to, radius);
}

// The offset and shaft direction are expressed at the recorded body yaw.
// Only the vertical offset is relative to the target's collision height.
void follow_target(DroppedItem &item, glm::vec3 pos, float yaw, float height)
{
    auto &impact = *item.impact.value();
    float const angle = glm::radians(yaw - impact.yaw);
    auto rotate = [&](std::array<float, 3> &v) {
        auto const x = v[0], z = v[2];
        v[0] = std::cos(angle) * x + std::sin(angle) * z;
        v[2] = std::cos(angle) * z - std::sin(angle) * x;
    };
    rotate(impact.direction);
    rotate(impact.offset);
    impact.yaw = yaw;
    item.position = {pos.x + impact.offset[0], pos.y + impact.offset[1] * height,
                     pos.z + impact.offset[2]};
}
} // namespace

bool AiContext::clear_shot(Character const &shooter, Character const &target, glm::vec3 launch,
                           float flight, bool lob) const
{
    auto const from = shooter.eye_position();
    auto const g = gravity;
    auto start = from;
    // Gravity changes only Y. All segments share the same XZ corridor.
    auto const candidates = world_->characters_in(flight_bounds(from, from + launch * flight));
    int const segments = lob ? 12 : 3;
    for (int i = 1; i <= segments; ++i) {
        float const t = flight * float(i) / float(segments);
        auto const end = from + launch * t - glm::vec3{0, .5F * g * t * t, 0};
        if (collision_->segment_blocked(start, end, radius))
            return false;
        if (world_->campaign_)
            for (auto const &horse : world_->campaign_->horses) {
                if (horse.rider != shooter.id().value && horse.rider != target.id().value &&
                    horse.intersect(start, end, radius))
                    return false;
            }
        for (auto const *other : candidates)
            if (other != &shooter && other != &target && intersect(*other, start, end))
                return false;
        start = end;
    }
    return true;
}

DroppedItem WorldSnapshot::placed_arrow(DroppedItem arrow) const
{
    auto const &impact = *arrow.impact.value();
    auto target = impact.attached;
    auto const horse_id = impact.horse.value();
    if (horse_id) {
        if (!campaign)
            return arrow;
        auto const horse = std::ranges::find(campaign->horses, horse_id, &Horse::keyid);
        if (horse == campaign->horses.end())
            return arrow;
        if (!horse->rider) {
            follow_target(arrow, horse->position(), horse->yaw, Horse::body.height);
            return arrow;
        }
        // A ridden horse is drawn at the rider's interpolated or predicted transform.
        target = horse->rider;
    }
    if (target) {
        // At the AOI boundary the impact can arrive without the target's detailed pose.
        auto const actor =
            std::ranges::lower_bound(characters, target, {}, &CharacterSnapshot::keyid);
        if (actor != characters.end() && actor->keyid == target) {
            auto const &pose = actor->pose;
            follow_target(arrow, pose.position(), pose.body_yaw(),
                          horse_id ? Horse::body.height : pose.body.height);
        }
    }
    return arrow;
}

void GameWorld::update_arrows(float dt)
{
    // Arrows resolve against post-movement positions, including cell crossings.
    if (!arrows_.empty()) {
        for (auto i : scheduled_) {
            if (schedule_[i].pending > 0)
                continue;
            auto const p = character_roster_[i]->position();
            schedule_[i].position = {p.x, p.z};
        }
        index_characters(false);
    }
    for (auto &item : dropped_items_) {
        auto &impact = item.impact.value();
        if (!impact || (!impact->attached && !impact->horse.value()))
            continue;
        float yaw, height;
        glm::vec3 pos;
        bool dead;
        if (impact->horse.value()) {
            auto horse = std::ranges::find(campaign_->horses, impact->horse.value(), &Horse::keyid);
            yaw = horse->yaw;
            height = Horse::body.height;
            pos = horse->position();
            dead = horse->dead();
        }
        else {
            auto it = characters_.find(impact->attached);
            if (it == characters_.end()) {
                impact->attached = 0;
                continue;
            }
            auto &actor = *it->second;
            yaw = actor.body_yaw();
            height = actor.height();
            pos = actor.position();
            dead = actor.dead();
        }
        follow_target(item, pos, yaw, height);
        if (dead) {
            impact->horse = 0;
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
            Horse *mount = nullptr;
            if (campaign_)
                for (auto &horse : campaign_->horses) {
                    if (horse.rider == arrow.shooter.value)
                        continue;
                    if (auto hit = horse.intersect(start, end, radius)) {
                        end = glm::mix(start, end, *hit);
                        victim = nullptr;
                        mount = &horse;
                    }
                }
            bool const blocked = collision.segment_blocked(start, end, radius);
            if (blocked || victim || mount) {
                if (blocked) {
                    mount = nullptr;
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
                if (mount) {
                    auto offset = end - mount->position();
                    impact.horse = mount->keyid;
                    impact.yaw = mount->yaw;
                    impact.offset = {offset.x, offset.y / Horse::body.height, offset.z};
                    hit_horse(character(arrow.shooter), *mount, arrow.damage);
                }
                else if (victim) {
                    impact.attached = victim->id().value;
                    impact.yaw = victim->body_yaw();
                    auto offset = end - victim->position();
                    float const height = offset.y / victim->height();
                    if (victim->blocks_arrow(start)) {
                        impact.shield = true;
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
                        auto const gear = victim->loadout().slots().find(slot);
                        float const armor = gear == victim->loadout().slots().end()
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
