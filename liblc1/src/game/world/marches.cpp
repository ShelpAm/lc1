#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>
#include <cmath>

namespace lc1 {
std::size_t GameWorld::marching_columns() const
{
    return std::ranges::count_if(columns_,
                                 [&](auto const &item) { return schedule_[item.first].marching; });
}

// A column owns no characters. Its deadline is the earliest of a route end,
// a prospective encounter and the next L3 review. Contact checks still see
// the individual bodies, including when an outsider changes course.
void GameWorld::schedule_marches(float dt)
{
    for (auto &[_, column] : columns_)
        column.members.clear();
    for (auto i : escorts_) {
        auto const &entry = schedule_[i];
        auto &column = columns_[entry.guide];
        if (column.members.empty())
            column.members.push_back(entry.guide);
        column.members.push_back(i);
    }
    std::erase_if(columns_, [&](auto const &item) {
        if (!item.second.members.empty())
            return false;
        march_events_.erase({item.second.deadline, item.first});
        return true;
    });
    if (columns_.empty())
        return;
    // One event per leader, ordered by world time then stable roster order.
    // Events only wake the group. Combat and trade recheck the live situation.
    while (!march_events_.empty() && march_events_.begin()->first <= schedule_time_ + dt) {
        auto &column = columns_.at(march_events_.begin()->second);
        march_events_.erase(march_events_.begin());
        column.deadline = 0;
        if (column.contact || column.arriving) {
            for (auto j : column.members) {
                schedule_[j].due = true;
                if (column.contact)
                    schedule_[j].local = true;
            }
        }
    }
    CharacterGrid const empty{{}, geometry_revision_};
    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_, {}, &empty, true};
    for (auto &[i, column] : columns_) {
        auto const &leader = *character_roster_[i];
        auto const &origin = schedule_[i];
        auto const *route = dynamic_cast<PatrolAiCharacterController const *>(leader.controller());
        if (route && route->wait_remaining() > 0 && route->wait_remaining() <= origin.pending + dt)
            for (auto j : column.members)
                schedule_[j].due = true;
        if (!route || origin.guide != i || route->wait_remaining() > 0 ||
            route->path().size() < 2 || std::ranges::any_of(column.members, [&](auto j) {
                auto const &e = schedule_[j];
                auto const &c = *character_roster_[j];
                return e.local || e.outside || c.crouch_amount() != 0 || c.prone_amount() != 0 ||
                       c.stamina() < 1 || c.attack_recovery() > 0 ||
                       c.walk_speed() < leader.walk_speed();
            })) {
            march_events_.erase({column.deadline, i});
            column.deadline = 0;
            continue;
        }
        auto const &stop = route->path()[route->target()];
        auto const offset = glm::vec2{stop.position.x, stop.position.z} - origin.position;
        float const distance = glm::length(offset), speed = leader.walk_speed();
        if (stop.sprint || speed <= 0 || distance <= route->arrival_radius()) {
            if (distance <= route->arrival_radius())
                for (auto j : column.members)
                    schedule_[j].due = true;
            march_events_.erase({column.deadline, i});
            column.deadline = 0;
            continue;
        }
        bool const changed =
            column.geometry != geometry_revision_ || column.target != route->target() ||
            column.positions.size() != column.members.size() ||
            !std::ranges::equal(column.members, column.positions, {},
                                [&](auto j) { return character_roster_[j]->position(); }) ||
            (column.velocity != glm::vec2{} &&
             std::abs(glm::length(column.velocity) - speed) > .001F);
        if (changed || column.deadline == 0) {
            march_events_.erase({column.deadline, i});
            column.geometry = geometry_revision_;
            column.target = route->target();
            column.velocity = offset * (speed / distance);
            column.radius = 0;
            column.positions.clear();
            for (auto j : column.members) {
                column.radius =
                    std::max(column.radius, glm::distance(origin.position, schedule_[j].position) +
                                                schedule_[j].half_width);
                column.positions.push_back(character_roster_[j]->position());
            }
            float horizon = distance / speed;
            for (auto const &[_, player] : players_) {
                auto const pos = player.character->position();
                if (glm::distance(origin.position, glm::vec2{pos.x, pos.z}) <= 3000 + column.radius)
                    horizon = std::min(horizon, 5.F);
            }
            // Bound terrain certification to one grid width per segment.
            horizon = std::min({horizon, cell_size_ / speed, 24.F});
            auto const review = horizon;
            auto const end = origin.position + column.velocity * horizon;
            float const pad = column.radius + cell_size_ + 2 * horizon;
            for (auto const *other : characters_in({glm::min(origin.position, end) - pad,
                                                    glm::max(origin.position, end) + pad})) {
                auto const j = static_cast<std::size_t>(
                    std::ranges::lower_bound(character_roster_, other->id(), {}, &Character::id) -
                    character_roster_.begin());
                if (schedule_[j].guide == i || other->dead() ||
                    (other->party() == leader.party() && schedule_[j].asleep))
                    continue;
                auto const &other_guide = *character_roster_[schedule_[j].guide];
                auto v = other_guide.velocity();
                glm::vec2 velocity{v.x, v.z};
                if (auto const *patrol =
                        dynamic_cast<PatrolAiCharacterController const *>(other_guide.controller());
                    patrol && patrol->wait_remaining() == 0) {
                    auto const goal =
                        patrol->path()[patrol->target()].position - other_guide.position();
                    if (glm::length(glm::vec2{goal.x, goal.z}) > .001F)
                        velocity =
                            glm::normalize(glm::vec2{goal.x, goal.z}) * other_guide.walk_speed();
                }
                // First root of |relative position + relative velocity*t| = range.
                auto const p = schedule_[j].position - origin.position;
                auto const dv = velocity - column.velocity;
                float const radius = column.radius + other->half_width() +
                                     (other->party() == leader.party() ? 8.F : cell_size_);
                float const a = glm::dot(dv, dv), b = glm::dot(p, dv),
                            c = glm::dot(p, p) - radius * radius;
                float const disc = b * b - a * c;
                if (c <= 0)
                    horizon = 0;
                else if (b < 0 && disc >= 0)
                    horizon = std::min(horizon, std::max(0.F, c / (-b + std::sqrt(disc)) - dt));
            }
            column.contact = horizon < review;
            column.arriving = horizon == distance / speed;
            column.deadline = schedule_time_ + horizon;
            // Rigid translation preserves separation. Certify the complete
            // swept footprint on the same ground solver as independent travel.
            bool clear = horizon >= dt;
            for (std::size_t k = 0; k < column.positions.size(); ++k) {
                auto feet = column.positions[k];
                if (!clear)
                    break;
                TravelCorridor corridor{};
                auto const &actor = *character_roster_[column.members[k]];
                for (float t = 0; t < horizon; t += 1.F) {
                    if (!collision.travel(corridor, feet,
                                          column.velocity * std::min(1.F, horizon - t),
                                          actor.half_width(), actor.height())) {
                        clear = false;
                        break;
                    }
                }
            }
            if (!clear) {
                column.velocity = {};
                column.deadline = schedule_time_ + 1.;
                column.contact = column.arriving = false;
            }
            march_events_.emplace(column.deadline, i);
        }
        if (column.velocity == glm::vec2{} || column.deadline < schedule_time_ + dt)
            continue;
        for (auto j : column.members)
            schedule_[j].marching = true;
    }
}

} // namespace lc1
