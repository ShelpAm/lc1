#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <cmath>

namespace lc1 {
std::optional<float> Horse::intersect(glm::vec3 from, glm::vec3 to, float padding) const
{
    if (dead())
        return {};
    auto const p = position();
    auto const reach = 1.6F + padding;
    if (std::abs(from.x - p.x) > reach + std::abs(to.x - from.x) ||
        std::abs(from.z - p.z) > reach + std::abs(to.z - from.z))
        return {};
    float const angle = glm::radians(yaw);
    glm::vec3 const forward{-std::sin(angle), 0, -std::cos(angle)};
    auto box = [&](float z, float y, glm::vec3 extent) {
        return Hitbox{p + forward * z + glm::vec3{0, y, 0}, extent, yaw};
    };
    std::optional<float> nearest;
    for (auto const &part : {box(0, 1.06F, {.35F, .37F, .93F}), box(.78F, 1.49F, {.21F, .4F, .24F}),
                             box(1.17F, 1.8F, {.17F, .2F, .33F}), box(.57F, .4F, {.29F, .4F, .12F}),
                             box(-.57F, .4F, {.29F, .4F, .12F})}) {
        if (auto hit = part.intersect(from, to, padding); hit && (!nearest || *hit < *nearest))
            nearest = hit;
    }
    return nearest;
}

glm::vec3 HorseAi::decide(glm::vec3 position, float dt)
{
    if (flee_seconds <= 0)
        return {};
    flee_seconds = std::max(0.F, flee_seconds - dt);
    auto away = glm::vec3{position.x - danger_x, 0, position.z - danger_z};
    float distance = glm::length(away);
    if (distance > 16) {
        flee_seconds = 0;
        return {};
    }
    return distance > .01F ? away / distance : glm::vec3{0, 0, -1};
}

MountMotion &GameWorld::add_mount_motion(Horse const &horse)
{
    return mount_motion_
        .try_emplace(
            horse.id(), horse.position(), WorldCollision{continent_, trees_, ore_nodes_, &terrain_},
            Horse::body,
            CharacterMotionSettings{.gravity = settings_.physics.gravity,
                                    .max_step_seconds = settings_.physics.max_step_seconds})
        .first->second;
}

void GameWorld::decide_horses(float dt, WorldCollision const &collision)
{
    horse_moves_.clear();
    for (auto &horse : campaign_->horses) {
        if (horse.dead() || horse.rider)
            continue;
        auto const &drive = mount_motion_.at(horse.id());
        auto &brain = horse.ai.value();
        // Idle mounts stay parked. Nearby combat or a hit drives a short flight.
        if (brain.flee_seconds <= 0) {
            glm::vec2 center{drive.position.x, drive.position.z};
            for (auto *actor : characters_in({center - 4.F, center + 4.F})) {
                if (actor->dead() || !actor->melee().active() ||
                    glm::distance(actor->position(), drive.position) > 4.F)
                    continue;
                if (!collision.segment_blocked(actor->eye_position(),
                                               drive.position + glm::vec3{0, 1, 0}, 0)) {
                    brain = {2.F, actor->position().x, actor->position().z};
                    break;
                }
            }
        }
        horse_moves_.push_back(brain.decide(drive.position, dt));
    }
}

void GameWorld::update_horses(float dt, CharacterGrid &grid, std::span<CharacterObstacle> bodies)
{
    std::size_t slot = active_.size();
    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_, {}, &grid};
    for (auto &horse : campaign_->horses) {
        auto &reaction = horse.reaction.value();
        reaction = std::max(0.F, reaction - dt);
        if (horse.dead())
            continue;
        auto &drive = mount_motion_.at(horse.id());
        auto const fitness = .55F + .45F * horse.hp() / Horse::max_health;
        drive.pace = 2.4F * fitness;
        if (horse.rider)
            continue;
        auto const direction = horse_moves_[slot - active_.size()];
        drive.position =
            collision.lift_above_obstacles(drive.position, Horse::radius, Horse::body.height);
        auto const from = drive.position;
        bodies[slot].height = 0;
        drive.motion.update(dt, collision, Horse::body, drive.position,
                            direction * (5.5F * fitness));
        auto delta = drive.position - from;
        float distance = std::hypot(delta.x, delta.z);
        horse.speed = dt > 0 ? distance / dt : 0;
        horse.place(drive.position,
                    distance > .001F ? glm::degrees(std::atan2(-delta.x, -delta.z)) : horse.yaw);
        grid.publish(slot++, {drive.position, Horse::radius, Horse::body.height});
    }
}

void GameWorld::unseat(Horse &horse, Character &rider, bool thrown)
{
    auto const beside = beside_horse(rider, false);
    horse.rider = 0;
    horse.speed = 0.F;
    rider.mounted_ = nullptr;
    if (beside)
        rider.transform_.position = *beside;
    if (thrown) {
        dialogs_.interrupt(rider);
        auto const velocity = rider.velocity();
        rider.set_fall({Fall::duration, velocity.x, velocity.z});
    }
}

void GameWorld::hit_horse(Character &attacker, Horse &horse, float damage)
{
    if (!horse.health.value().damage(damage, Horse::max_health))
        return;
    horse.reaction = horse.dead() ? Horse::collapse_seconds : .25F;
    if (horse.dead()) {
        if (horse.rider)
            unseat(horse, character({horse.rider}), true);
        horse.speed = 0.F;
        horse.ai = HorseAi{};
        mount_motion_.erase(horse.id());
    }
    else if (!horse.rider) {
        horse.ai = HorseAi{3.F, attacker.position().x, attacker.position().z};
    }
}
} // namespace lc1
