#include "lc1/game/debug/world-setup.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/patrol-house.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include <cmath>

#include <map>
#include <utility>

namespace lc1::demo {
glm::vec3 showcase_offset(ContinentIdentity const &identity)
{
    return identity.id == "present" ? glm::vec3{-120, 0, 0} : glm::vec3{0};
}

std::vector<ContinentBlock> showcase_blocks()
{
    // Leave x in [-5.5, 5.5] and the original city/village road completely open.
    // Low display plinths have walkable tops; the tall back walls and dividers do not.
    auto block = [](glm::vec3 min, glm::vec3 max, bool walkable_top) {
        return ContinentBlock{min, max, ContinentSurface::Stone, true, walkable_top};
    };
    std::vector<ContinentBlock> blocks{block({-21, 0, -18}, {-5.5F, 0.8F, -14}, true),
                                       block({-21, 0, -19}, {-5.5F, 7.1F, -18.5F}, false),
                                       block({6, 0, -18}, {21, 0.8F, -14}, true),
                                       block({6, 0, -19}, {21, 4.4F, -18.5F}, false),
                                       block({6, 0, -11}, {21, 0.8F, -7}, true),
                                       block({-21, 0, -11}, {-5.5F, 0.8F, -7}, true)};
    for (float const x : {-13.0F, 13.0F}) {
        blocks.push_back(block({x - 6, 0, -4}, {x + 6, 0.75F, 6}, true));
        blocks.push_back(block({x - 7.5F, 0, 12}, {x + 7.5F, 0.8F, 18}, true));
        blocks.push_back(block({x - 7.5F, 0, 11.4F}, {x + 7.5F, 5.9F, 11.8F}, false));
    }
    return blocks;
}

std::vector<ContinentBlock> showcase_blocks(ContinentIdentity const &identity)
{
    auto blocks = showcase_blocks();
    auto const offset = showcase_offset(identity);
    for (auto &block : blocks) {
        block.min += offset;
        block.max += offset;
    }
    return blocks;
}

Continent make_continent(ContinentIdentity const &identity,
                         std::filesystem::path const &server_root)
{
    return Continent::load(identity, server_root, showcase_blocks(identity));
}

std::unique_ptr<AiCharacterController> make_example_controller(Continent const &continent,
                                                               DialogSystem const &dialogs,
                                                               CharacterLookup characters,
                                                               std::span<Character *const> targets,
                                                               glm::vec3 position)
{
    std::vector<Waypoint> route;
    if (continent.identity().id == "prototype") {
        for (auto const point : patrol_house_route())
            route.push_back({.position = point,
                             .wait_seconds = point == glm::vec3{36, 7.8F, 23} ? 2.0F : 0.0F});
        return std::make_unique<DemoAiCharacterController>(dialogs, std::move(characters), targets,
                                                           std::move(route), 0.4F, position);
    }
    auto const spawn = continent.spawn();
    route = {{.position = spawn + glm::vec3{3.27F, 0, -1.84F}, .wait_seconds = 1.83F},
             {.position = spawn + glm::vec3{-4.12F, 0, 2.65F}, .wait_seconds = 2.47F},
             {.position = spawn + glm::vec3{1.58F, 0, 4.03F}, .wait_seconds = 2.92F},
             {.position = spawn + glm::vec3{-2.96F, 0, -3.41F}, .wait_seconds = 1.61F}};
    return std::make_unique<DemoAiCharacterController>(dialogs, std::move(characters), targets,
                                                       std::move(route), 0.5F);
}

std::vector<Waypoint> ambient_route(Continent const &continent, std::string_view name)
{
    // Out-and-back paths follow the authored road bends; staggered stops keep
    // villagers from moving as one synchronized group.
    static std::map<std::string_view, std::vector<Waypoint>> const routes{
        {"south_bay_caravan",
         {{{0, 0, 212}, 35},
          {{-5, 0, 239}, 2},
          {{-12, 0, 269}, 2},
          {{-23, 0, 302}, 15},
          {{-12, 0, 269}, 0},
          {{-5, 0, 239}, 0}}},
        {"east_ambush", {{{34, 0, 30}, 4}, {{34, 0, 42}, 3}, {{43, 0, 42}, 1}, {{43, 0, 30}, 1}}},
        {"south_ambush",
         {{{-20, 0, 277}, 4}, {{-20, 0, 288}, 4}, {{-11, 0, 288}, 2}, {{-11, 0, 277}, 3}}},
        {"village_square",
         {{{-3, 0, 34}, 2}, {{-3, 0, 41}, 1.5F}, {{4, 0, 48}, 2, true}, {{4, 0, 34}, 1.5F}}},
        {"resident_6", {{{0, 0, 112}, 3}, {{5, 0, 119}, 0}, {{10, 0, 125}, 8}, {{5, 0, 119}, 0}}},
        {"resident_7",
         {{{-13, 0, 110}, 6}, {{-5, 0, 115}, 2}, {{0, 0, 112}, 4}, {{-5, 0, 115}, 0}}},
        {"resident_8", {{{10, 0, 125}, 5}, {{12, 0, 145}, 2}, {{6, 0, 161}, 7}, {{12, 0, 145}, 0}}},
        {"resident_9", {{{-8, 0, 183}, 9}, {{-8, 0, 174}, 0}, {{6, 0, 161}, 4}, {{-8, 0, 174}, 0}}},
    };
    auto const found = routes.find(name);
    if (continent.identity().id != "present" || found == routes.end())
        throw Error("unknown ambient patrol '{}' on continent '{}'", name, continent.identity().id);
    auto route = found->second;
    for (auto &point : route)
        point.position.y = *continent.ground_height({point.position.x, point.position.z});
    return route;
}

namespace {
// Routes are authored in open courtyards. Conversation and party orders still
// take priority in AiCharacterController.
class ResidentController final : public AiCharacterController {
  public:
    ResidentController(DialogSystem const &dialogs, CharacterLookup characters,
                       DailyRoutine const &routine, double const &hour,
                       std::function<bool(glm::vec3)> near_player, VillagerSettings settings)
        : AiCharacterController(dialogs, std::move(characters)), routine_(routine), hour_(&hour),
          near_player_(std::move(near_player)), settings_(settings)
    {
    }

    bool patrolling() const override { return autonomous(); }

  private:
    bool allows_coarse_update() const override
    {
        return autonomous() && !engaged() && !in_formation();
    }

    bool waiting_for_event() const override { return *hour_ >= rest_begin_ && *hour_ < rest_end_; }

    CharacterIntent decide_behavior(float delta_seconds) override
    {
        // Only autonomous routine decisions are sampled more coarsely. Character
        // still applies movement, collision and reactions at every fixed step.
        pending_ += delta_seconds;
        bool const near = near_player_(character().position());
        if (pending_ < interval_ && !near) {
            intent_.nod = false; // A nod is a pulse, not a held pose.
            return intent_;
        }
        delta_seconds = std::exchange(pending_, 0.F);
        interval_ = near ? 0.F : settings_.far_update_seconds;
        auto &intent = intent_;
        intent = {};
        auto const &r = routine_;
        auto const since_dawn = std::fmod(*hour_ - r.start + 24., 24.);
        bool const home = since_dawn >= settings_.return_home;
        bool const meal = since_dawn >= settings_.meal_start && since_dawn < settings_.meal_end;
        bool const market = r.task != DailyTask::Patrol && since_dawn >= settings_.market_start;
        rest_end_ = rest_begin_ = 0;
        auto const target = home                    ? r.home
                            : meal                  ? r.rest
                            : market || delivering_ ? r.exchange
                                                    : r.work;
        auto const pos = character().position();
        auto const offset = target - glm::vec2{pos.x, pos.z};
        float const distance = glm::length(offset);
        if (distance > settings_.arrival_radius) {
            // Resume per-tick steering on the final approach.
            if (distance - settings_.arrival_radius < interval_ * character().walk_speed())
                interval_ = 0;
            intent.move = glm::normalize(offset);
            intent.face_movement = true;
            elapsed_ = 0;
            return intent;
        }
        if (home || meal) {
            // Calendar time can advance independently while a player sleeps.
            rest_begin_ = *hour_;
            rest_end_ = *hour_ + (home ? 24. : settings_.meal_end) - since_dawn;
            delivering_ = false;
            intent.crouch = meal;
            return intent;
        }
        elapsed_ += delta_seconds;
        if (r.task == DailyTask::Patrol) {
            intent.body_direction = glm::vec3{std::sin(elapsed_), 0, std::cos(elapsed_)};
            if (elapsed_ >= settings_.patrol_seconds) {
                delivering_ = !delivering_;
                elapsed_ = 0;
            }
            return intent;
        }
        bool const trading = market || delivering_ || r.task == DailyTask::Trade;
        auto const facing = trading ? r.rest - r.exchange : r.work - r.exchange;
        intent.body_direction = glm::vec3{facing.x, 0, facing.y};
        float const phase = std::fmod(elapsed_, settings_.action_cycle_seconds);
        intent.crouch = !trading && phase < settings_.crouch_seconds;
        intent.point = trading && phase > settings_.point_start_seconds;
        intent.point_direction = *intent.body_direction;
        intent.nod = trading && phase < delta_seconds;
        if (!market && elapsed_ >= (delivering_ ? settings_.delivery_seconds
                                    : trading   ? settings_.trade_seconds
                                                : settings_.work_seconds)) {
            delivering_ = !delivering_;
            elapsed_ = 0;
        }
        return intent;
    }

    double rest_begin_{}, rest_end_{};
    DailyRoutine routine_;
    double const *hour_; // Non-null, owned by GameWorld for the controller's lifetime.
    std::function<bool(glm::vec3)> near_player_;
    VillagerSettings settings_;
    float pending_ = 0, interval_ = 0;
    CharacterIntent intent_;
    float elapsed_ = 0;
    bool delivering_ = false;
};
} // namespace

std::unique_ptr<AiCharacterController>
make_ambient_controller(Continent const &continent, std::string_view route,
                        DialogSystem const &dialogs, CharacterLookup characters, glm::vec3 position,
                        double const &local_hour, std::function<bool(glm::vec3)> near_player,
                        VillagerSettings settings)
{
    auto const &routines = continent.routines();
    if (auto it = routines.find(route); it != routines.end())
        return std::make_unique<ResidentController>(dialogs, std::move(characters), it->second,
                                                    local_hour, std::move(near_player), settings);
    return std::make_unique<PatrolAiCharacterController>(
        dialogs, std::move(characters), ambient_route(continent, route),
        route == "village_square" ? 0.55F : 0.35F, position);
}
} // namespace lc1::demo
