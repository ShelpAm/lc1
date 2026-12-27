#include "lc1/game/world/world-presentation.hpp"
#include "lc1/scene/fire.hpp"
#include "lc1/scene/lights/sphere-light.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <span>

namespace lc1 {
void WorldPresentation::update_construction(glm::vec3 position, glm::vec3 focus)
{
    auto remove = [&](std::span<scene::Model *const> group) {
        for (auto *model : group)
            scene_.remove_model(model);
    };
    for (auto &[id, models] : site_models_)
        models.active = false;
    for (auto const &site : world_->sites) {
        using enum BuildKind;
        bool const complete = site.complete();
        bool const landmark = site.kind == StoneWall || site.kind == Gate || site.kind == Keep ||
                              site.kind == ArrowTower || site.kind == Beacon ||
                              site.kind == WallStairs;
        if (landmark && complete) {
            if (glm::distance(glm::vec2{site.x, site.z}, glm::vec2{focus.x, focus.z}) >
                landmark_range)
                continue;
        }
        else if (glm::distance(site.position(), position) > 500)
            continue;
        auto [it, created] = site_models_.try_emplace(site.id);
        auto &models = it->second;
        models.active = true;
        float const built = site.work / site.cost.seconds;
        if (created || (!complete && models.markers.empty())) {
            auto origin = glm::rotate(glm::translate(glm::mat4{1}, site.position()),
                                      glm::half_pi<float>() * site.turns, glm::vec3{0, 1, 0});
            auto *parts = &models.markers;
            auto piece = [&](std::string_view material, glm::vec3 center, glm::vec3 size,
                             float angle = 0.F, glm::vec3 axis = {0, 1, 0}) {
                ModelAssetConfig config{};
                config.path = std::string{"builtin:construction/"} + std::string{material};
                config.first_person_hidden_nodes.clear();
                auto model = resources_.instantiate(config, {});
                model.state.world_transform =
                    glm::scale(glm::rotate(glm::translate(origin, center), angle, axis), size);
                parts->push_back(scene_.add_model(std::move(model)));
            };
            if (!complete) {
                auto extent = (site.bounds().max - site.bounds().min) * .5F;
                if (site.turns % 2)
                    std::swap(extent.x, extent.z);
                for (float sign : {-1.F, 1.F}) {
                    for (float end : {-1.F, 1.F})
                        piece("beam", {sign * extent.x, .19F, end * extent.z}, {.065F, .6F, .065F});
                    piece("cord", {0, .29F, sign * extent.z}, {2 * extent.x, .022F, .022F});
                    piece("cord", {sign * extent.x, .29F, 0}, {.022F, .022F, 2 * extent.z});
                }
                auto const material = site.material_id();
                auto const size = items_.extent(material);
                for (int i = 0; i < 4; ++i) {
                    auto supply = items_.model(material);
                    auto const offset = site.stone()
                                            ? glm::vec3{-.9F + .6F * i, .19F, extent.z + .6F}
                                            : glm::vec3{-.25F + .16F * i, .05F, 0};
                    auto const scale =
                        site.stone() ? glm::vec3{.55F, .38F, .48F} : glm::vec3{.135F, .14F, .62F};
                    supply.state.world_transform =
                        glm::scale(glm::translate(origin, offset), scale / size);
                    models.supplies.push_back(scene_.add_model(std::move(supply)));
                }
            }
            parts = &models.parts;
            auto place = [&](char const *name) -> scene::ModelState & {
                auto model = buildings_.instantiate(name, resources_);
                model.state.local_bounds = model_bounds(model);
                model.state.world_transform = origin;
                models.parts.push_back(scene_.add_model(std::move(model)));
                return models.parts.back()->state;
            };
            if (created)
                switch (site.kind) {
                case StoneWall: {
                    auto &wall = place("curtain_wall");
                    auto const &bounds = *wall.local_bounds;
                    auto const width = bounds[1].x - bounds[0].x;
                    wall.world_transform = glm::scale(origin, {site.length() / width, 1, 1});
                    for (auto const &box : site.merlons()) {
                        auto &merlon = place("merlon");
                        auto const &local = *merlon.local_bounds;
                        auto extent = box.max - box.min;
                        if (site.turns % 2)
                            std::swap(extent.x, extent.z);
                        auto center = (box.min + box.max) * .5F;
                        center.y = box.min.y;
                        merlon.world_transform = glm::scale(origin, extent / (local[1] - local[0]));
                        merlon.world_transform[3] = glm::vec4{center, 1};
                    }
                    break;
                }
                case Gate:
                    if (!site.town.value())
                        place("field_gate");
                    place("portcullis");
                    break;
                case WatchPost:
                    place("watch_post");
                    break;
                case Beacon:
                    place("beacon");
                    models.light = scene_.add_light({});
                    break;
                case Barricade:
                    place("barricade");
                    break;
                case Ditch:
                    place("ditch");
                    break;
                case ArrowTower:
                    place("wall_tower");
                    break;
                case WallStairs:
                    place("wall_stairs");
                    break;
                case Barracks:
                    place("barracks");
                    break;
                case Stable:
                    place("stable");
                    break;
                case TrainingGround:
                    place("training_ground");
                    break;
                case Armory:
                    place("armory");
                    break;
                case Granary:
                    place("granary");
                    break;
                case Keep:
                    place("keep");
                    break;
                case Bell:
                    place("bell_frame");
                    place("bronze_bell");
                    break;
                case BuildKind::Chest:
                    piece("beam", {0, .11F, 0}, {1.18F, .2F, .77F});
                    for (int i = 0; i < 4; ++i)
                        piece(i % 2 ? "board" : "timber", {0, .28F + i * .115F, 0},
                              {1.16F, .108F, .77F});
                    piece("beam", {0, .71F, 0}, {1.2F, .09F, .8F});
                    piece("board", {0, .78F, 0}, {1.17F, .066F, .76F});
                    for (float side : {-.43F, .43F})
                        piece("iron", {side, .43F, 0}, {.078F, .78F, .812F});
                    piece("iron", {0, .64F, .41F}, {.15F, .24F, .046F});
                    piece("cord", {0, .62F, .44F}, {.075F, .09F, .024F});
                    break;
                case BuildKind::Tent:
                    for (float s : {-1.F, 1.F}) {
                        piece("beam", {s * 1.18F, .045F, 0}, {.105F, .11F, 3});
                        for (float z : {-1.42F, 1.42F})
                            piece("timber", {s * .635F, 1.04F, z}, {.082F, 2.55F, .08F}, s * .55F,
                                  {0, 0, 1});
                    }
                    piece("beam", {0, 2.1F, 0}, {.11F, .105F, 3.26F});
                    for (float s : {-1.F, 1.F}) {
                        piece("canvas", {s * .66F, 1.07F, 0}, {.054F, 2.53F, 3.04F}, s * .55F,
                              {0, 0, 1});
                        for (float z : {-1.43F, 1.43F})
                            piece("trim", {s * .68F, 1.085F, z}, {.025F, 2.51F, .12F}, s * .55F,
                                  {0, 0, 1});
                    }
                    piece("trim", {0, 2.16F, 0}, {.19F, .085F, 3.12F});
                    piece("canvas", {0, .05F, 0}, {1.35F, .064F, 2.42F});
                    break;
                case BuildKind::Campfire:
                    for (int i = 0; i < 14; ++i) {
                        float const a = glm::two_pi<float>() * i / 14.F;
                        float const r = .427F + .012F * std::sin(5 * a);
                        piece(
                            "rock", {r * std::sin(a), .045F, r * std::cos(a)},
                            {.22F + .024F * std::cos(3 * a), .18F + .053F * std::sin(4 * a), .17F},
                            a + .36F * std::sin(3 * a));
                    }
                    for (auto const &log : scene::fire_logs)
                        piece("firewood", log.center, {log.radius, log.half_length, log.radius},
                              std::acos(log.axis.y), {log.axis.z, 0, -log.axis.x});
                    models.light = scene_.add_light({});
                    break;
                case BuildKind::Wall:
                case BuildKind::Fence: {
                    bool const wall = site.kind == BuildKind::Wall;
                    auto const box = site.bounds();
                    float const height = box.max.y - box.min.y;
                    for (float x : {-.91F, .91F})
                        piece("beam", {x, height * .5F - .08F, 0}, {.16F, height + .16F, .19F});
                    for (float f : {.25F, .78F})
                        piece("timber", {0, height * f, -.045F}, {2, .15F, .093F});
                    if (wall) {
                        for (int i = 0; i < 12; ++i) {
                            float top = height - .04F * (i % 3);
                            piece(i % 2 ? "board" : "timber",
                                  {-.77F + .14F * i, top * .5F - .04F, .057F},
                                  {.139F, top + .08F, .11F});
                        }
                        for (float f : {.25F, .78F})
                            piece("beam", {0, height * f, .13F}, {2, .098F, .046F});
                    }
                    else
                        piece("board", {0, .6F, .04F}, {1.81F, .102F, .061F}, .35F, {0, 0, 1});
                    break;
                }
                }
        }
        if (complete && !models.markers.empty()) {
            remove(models.markers);
            remove(models.supplies);
            models.markers.clear();
            models.supplies.clear();
        }
        if (site.kind >= StoneWall) {
            // The main mesh grows from its footing. Battlements and moving
            // components appear only after the structure is operational.
            auto &body = models.parts.front()->state;
            constexpr float courses = 8;
            body.visible = built > 0;
            body.world_transform[1].y = std::max(1.F, std::floor(built * courses)) / courses;
            for (auto *part : std::span{models.parts}.subspan(1))
                part->state.visible = complete;
            if (site.kind == Gate) {
                // Once raised the entire grille sits inside the lintel.
                models.parts.back()->state.visible = complete && !site.open.value();
            }
            if (site.kind == Bell && complete) {
                auto const swing = site.lit.value()
                                       ? .52F * float(std::sin(6.4 * world_->simulation_seconds))
                                       : 0.F;
                auto const axle = glm::translate(body.world_transform, glm::vec3{0, 2.14F, 0});
                models.parts.back()->state.world_transform =
                    glm::rotate(axle, swing, glm::vec3{1, 0, 0});
            }
        }
        else {
            for (std::size_t i = 0; i < models.parts.size(); ++i)
                models.parts[i]->state.visible = built * models.parts.size() >= i + 1;
        }
        for (std::size_t i = 0; i < models.supplies.size(); ++i)
            models.supplies[i]->state.visible = site.delivered > built * site.cost.quantity() + i;
        if (site.kind == BuildKind::Campfire) {
            // Only finished sites use the charred wood's embedded emissive map.
            static constexpr MaterialInfo unlit{
                .parameters = {.metallic_factor = 0, .roughness_factor = .8F}};
            for (auto *log : std::span{models.parts}.last(scene::fire_logs.size()))
                log->material = site.complete() ? nullptr : &unlit;
        }
        if (models.light) {
            models.light->enabled = false;
            bool const beacon = site.kind == Beacon;
            auto const distance = glm::distance(position, site.position());
            if (complete && (beacon ? site.lit.value() : distance < 100)) {
                auto const source = site.position() + glm::vec3{0, beacon ? 3.3F : 0.F, 0};
                auto const scale = beacon ? glm::vec3{2.2F, 3.8F, 2.2F} : glm::vec3{1};
                particles_.add_fire({.position = source,
                                     .yaw = glm::half_pi<float>() * site.turns,
                                     .scale = scale});
                if (distance >= 100)
                    continue;
                auto &light = models.light->parameters;
                double const t = world_->simulation_seconds;
                float const flicker = 1.F + .085F * std::sin(t * 11.3) + .05F * std::sin(t * 22.71);
                light = to_light(
                    scene::SphereLight{.base = {.color = {1, .31F, .063F},
                                                .intensity = (beacon ? 32.F : 3.5F) * flicker},
                                       .position = source + glm::vec3{0, .45F * scale.y, 0},
                                       .radius = .19F * scale.x,
                                       .shadow_sample_count = 2,
                                       .range = beacon ? 23.F : 9.F});
                models.light->enabled = lighting_mode_ == 0 || lighting_mode_ == light.type + 1;
            }
        }
    }
    std::erase_if(site_models_, [&](auto const &entry) {
        auto const &models = entry.second;
        if (models.active)
            return false;
        remove(models.parts);
        remove(models.markers);
        remove(models.supplies);
        if (models.light)
            scene_.remove_light(models.light);
        return true;
    });
}
} // namespace lc1
