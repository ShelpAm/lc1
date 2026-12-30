#include "lc1/game/world/game-world.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/resources/catalog.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <random>
#include <utility>

namespace lc1 {
void GameWorld::populate_demo()
{
    constexpr std::size_t population = 100000;
    if (continent_.identity().id != "present" || !parties_.contains(4) ||
        characters_.size() >= population)
        return;

    auto const origin = continent_.spawn();
    std::vector<Character const *> residents;
    for (auto const *person : character_roster_)
        if (person->model_config().path.value().starts_with("builtin:resident/"))
            residents.push_back(person);
    if (residents.empty())
        throw Error("population preview requires resident models");
    std::mt19937 rng{417};
    auto const bounds = continent_.bounds();
    std::uniform_real_distribution<float> x(bounds.min.x, bounds.max.x),
        z(bounds.min.y, bounds.max.y), offset(-1, 1);
    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
    std::uint32_t id = 500000;
    auto const initial = characters_.size();
    for (unsigned attempt = 0; characters_.size() < population && attempt < 2000000; ++attempt) {
        auto const n = characters_.size() - initial;
        bool const nearby = n < 96;
        glm::vec2 const point =
            nearby ? glm::vec2{origin.x + offset(rng) * 23, origin.z + offset(rng) * 22 - 5}
                   : glm::vec2{x(rng), z(rng)};
        auto y = continent_.ground_height(point);
        if (!y || continent_.geography(point).y > .1F)
            continue;
        glm::vec3 const at{point.x, *y, point.y};
        if (!collision.can_stand(at, .3F, 1.8F))
            continue;
        if (nearby && (glm::distance(origin, at) < 4 ||
                       std::ranges::any_of(character_roster_, [&](auto const *p) {
                           return glm::distance(at, p->position()) < 1.6F;
                       })))
            continue;
        auto const &sample = *residents[rng() % residents.size()];
        while (characters_.contains(id))
            ++id;
        // A small sample travels between two real inventories. Keep
        // the seed population, party IDs and saved games independent.
        if (!nearby && n % 1000 == 0 && characters_.size() + 4 <= population) {
            auto stand = [&](float dx, float dz) -> std::optional<glm::vec3> {
                auto const p = point + glm::vec2{dx, dz};
                auto const h = continent_.ground_height(p);
                if (!h || std::abs(*h - *y) > .25F ||
                    !collision.can_stand({p.x, *h, p.y}, .3F, 1.8F))
                    return {};
                return glm::vec3{p.x, *h, p.y};
            };
            auto const end = stand(12, 0), escort = stand(0, -2), source = stand(12, 2),
                       sink = stand(0, 2);
            if (end && escort && source && sink) {
                auto key = id;
                while (parties_.contains(key))
                    ++key;
                auto &party =
                    parties_.try_emplace(key, key, parties_.at(4).faction()).first->second;
                auto spawn = [&](glm::vec3 position, std::string name) -> Character & {
                    while (characters_.contains(id))
                        ++id;
                    return spawn_npc(key,
                                     {.keyid = id++,
                                      .name = std::move(name),
                                      .gender = sample.gender(),
                                      .age = sample.age(),
                                      .level = 1,
                                      .model = sample.model_config(),
                                      .base_walk_speed = 1.5F},
                                     {.position = position});
                };
                auto &seller = spawn(*source, "Grain seller");
                auto &buyer = spawn(*sink, "Grain buyer");
                auto &guard = spawn(*escort, "Caravan guard");
                auto &trader = spawn(at, "Grain trader");
                party.restore_roster(&trader, {&guard, &seller, &buyer}, {});
                seller.bag().add(game::grain, 20);
                trader.bag().add(game::moneta, 10);
                buyer.bag().add(game::moneta, 80);
                std::vector<Waypoint> route{{at, 2, false, buyer.id().value, true},
                                            {*end, 2, false, seller.id().value, false}};
                auto patrol =
                    std::make_unique<PatrolAiCharacterController>(ai_, std::move(route), .5F);
                trader.set_controller(patrol.get());
                controllers_.back() = std::move(patrol);
                traders_.push_back(trader.id());
                party.command(trader, guard, CompanionOrder::Follow);
                continue;
            }
        }
        auto &npc = spawn_npc(4,
                              {.keyid = id++,
                               .name = std::format("Resident {}", n + 1),
                               .gender = sample.gender(),
                               .age = sample.age(),
                               .level = 1,
                               .model = sample.model_config(),
                               .base_walk_speed = 1.45F + .25F * offset(rng)},
                              {.position = at, .rotation = {0, 180.F * offset(rng), 0}});
        if (nearby || n % 10 == 0) {
            auto const end = point + glm::vec2{offset(rng), offset(rng)} * (nearby ? 8.F : 14.F);
            auto const h = continent_.ground_height(end);
            if (!h || !collision.can_stand({end.x, *h, end.y}, .3F, 1.8F))
                continue;
            std::vector<Waypoint> route{{.position = at, .wait_seconds = 1},
                                        {.position = {end.x, *h, end.y}, .wait_seconds = 2}};
            auto patrol = std::make_unique<PatrolAiCharacterController>(ai_, std::move(route), .5F);
            npc.set_controller(patrol.get());
            controllers_.back() = std::move(patrol);
        }
    }
}
} // namespace lc1
