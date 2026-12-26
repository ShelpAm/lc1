#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-presentation.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace lc1 {
void WorldPresentation::update_construction(glm::vec3 position)
{
    for (auto &[id, models] : site_models_)
        models.active = false;
    for (auto const &site : world_->sites) {
        if (glm::distance(site.position(), position) > 500)
            continue;
        auto [it, created] = site_models_.try_emplace(site.id);
        auto &models = it->second;
        models.active = true;
        if (created) {
            auto origin = glm::rotate(glm::translate(glm::mat4{1}, site.position()),
                                      glm::half_pi<float>() * site.turns, glm::vec3{0, 1, 0});
            auto piece = [&](std::string_view material, glm::vec3 center, glm::vec3 size,
                             float angle = 0.F, glm::vec3 axis = {0, 1, 0}) {
                ModelAssetConfig config{};
                config.path = std::string{"builtin:construction/"} + std::string{material};
                config.first_person_hidden_nodes.clear();
                auto model = resources_.instantiate(config, {});
                model.state.world_transform =
                    glm::scale(glm::rotate(glm::translate(origin, center), angle, axis), size);
                models.parts.push_back(scene_.add_model(std::move(model)));
            };
            auto extent = (site.bounds().max - site.bounds().min) * .5F;
            if (site.turns % 2)
                std::swap(extent.x, extent.z);
            for (float sign : {-1.F, 1.F}) {
                for (float end : {-1.F, 1.F})
                    piece("beam", {sign * extent.x, .19F, end * extent.z}, {.065F, .6F, .065F});
                piece("cord", {0, .29F, sign * extent.z}, {2 * extent.x, .022F, .022F});
                piece("cord", {sign * extent.x, .29F, 0}, {.022F, .022F, 2 * extent.z});
            }
            models.markers.swap(models.parts);
            switch (site.kind) {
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
                for (int i = 0; i < 10; ++i) {
                    float a = glm::two_pi<float>() * i / 10.F;
                    piece("rock", {.41F * std::sin(a), .072F, .41F * std::cos(a)},
                          {.238F, .15F + float(i % 3) * .03F, .175F}, a);
                }
                for (int i = 0; i < 4; ++i)
                    piece(i % 2 ? "timber" : "beam", {0, .095F + .073F * i, 0}, {.76F, .114F, .13F},
                          .92F * i);
                models.light = scene_.add_light({});
                break;
            case BuildKind::Wall:
            case BuildKind::Fence: {
                bool const wall = site.kind == BuildKind::Wall;
                float height = 2 * extent.y;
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
            for (int i = 0; i < 4; ++i) {
                auto timber = items_.model(game::wood.keyid);
                auto size = items_.extent(game::wood.keyid);
                timber.state.world_transform =
                    glm::scale(glm::translate(origin, glm::vec3{-.25F + .16F * i, .05F, 0}),
                               glm::vec3{.135F, .14F, .62F} / size);
                models.supplies.push_back(scene_.add_model(std::move(timber)));
            }
        }
        for (auto marker : models.markers)
            marker->state.visible = !site.complete();
        auto built = site.work / site.cost.seconds;
        for (std::size_t i = 0; i < models.parts.size(); ++i)
            models.parts[i]->state.visible = built * models.parts.size() >= i + 1;
        for (std::size_t i = 0; i < models.supplies.size(); ++i)
            models.supplies[i]->state.visible = site.delivered > built * site.cost.wood + i;
        if (models.light) {
            models.light->enabled = false;
            if (site.complete() && glm::distance(position, site.position()) < 100) {
                auto &light = models.light->parameters;
                light = particles_.emit_torch(models.emitter, site.id,
                                              glm::translate(glm::mat4{1}, site.position()), .065F);
                light.range = 9;
                models.light->enabled = lighting_mode_ == 0 || lighting_mode_ == light.type + 1;
            }
            else
                models.emitter = {};
        }
    }
    std::erase_if(site_models_, [&](auto const &entry) {
        auto const &models = entry.second;
        if (models.active)
            return false;
        for (auto part : models.parts)
            scene_.remove_model(part);
        for (auto marker : models.markers)
            scene_.remove_model(marker);
        for (auto log : models.supplies)
            scene_.remove_model(log);
        if (models.light)
            scene_.remove_light(models.light);
        return true;
    });
}
} // namespace lc1
