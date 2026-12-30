#include "lc1/scene/model-definition.hpp"
#include "lc1/scene/model-state.hpp"
#include "support/check.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>

static_assert(!std::is_constructible_v<lc1::scene::ModelState, lc1::scene::ModelDefinition &&>);
static_assert(
    !std::is_constructible_v<lc1::scene::ModelState, lc1::scene::ModelDefinition const &&>);

namespace tests {
template <typename F> void rejects(F &&action)
{
    try {
        action();
    }
    catch (lc1::Error const &) {
        return;
    }
    throw std::runtime_error("expected model validation failure");
}

bool near(glm::vec3 a, glm::vec3 b)
{
    return glm::length(a - b) < 1e-5F;
}

void hierarchy_and_instances()
{
    lc1::scene::ModelDefinition::Source const model{
        std::vector<lc1::scene::Mesh>{lc1::scene::Mesh{{}, {}}},
        {{.name = "body", .transform = {.translation = {1, 0, 0}}, .mesh_index = 0},
         {.name = "hand",
          .parent_index = 0,
          .transform = {.translation = {0, 2, 0}},
          .mesh_index = 0},
         {.name = "attachment", .parent_index = 1, .transform = {.translation = {0, 0, 3}}},
         {.name = "other root", .transform = {.translation = {-1, 0, 0}}}}};
    lc1::scene::ModelState first{model.definition()};
    lc1::scene::ModelState second{model.definition()};
    auto matrices = first.model_matrices();
    check(near(glm::vec3{matrices[2][3]}, {1, 2, 3}), "three-level translation composition");
    check(near(glm::vec3{matrices[3][3]}, {-1, 0, 0}), "multiple independent roots");
    first.set_local_transform(
        0,
        {.rotation = glm::angleAxis(glm::radians(90.0F), glm::vec3{0, 0, 1}), .scale = {2, 2, 2}});
    matrices = first.model_matrices();
    check(near(glm::vec3{matrices[2][3]}, {-4, 0, 6}),
          "parent rotation and scale affect descendants");
    check(near(glm::vec3{second.model_matrices()[2][3]}, {1, 2, 3}),
          "instances have independent poses");
    check(near(model.definition().nodes()[0].transform.translation, {1, 0, 0}),
          "shared default pose is unchanged");
    first.world_transform[3].x = 10;
    check(first.node_world_matrix(2) == first.world_transform * matrices[2] &&
              first.node_world_matrix(3) == first.world_transform * matrices[3],
          "single mount queries preserve root-to-child composition and independent roots");
    first.set_local_transform(0,
                              {.translation = {1, 2, 3},
                               .rotation = glm::angleAxis(glm::radians(90.F), glm::vec3{0, 0, 1}),
                               .scale = {2, -3, 4}});
    auto const meshes = first.mesh_placements();
    check(near(glm::vec3{meshes[1].model_matrix[3]}, {17, 2, 3}) &&
              meshes[1].model_matrix == first.node_world_matrix(1),
          "a reflected non-uniform scale acts before rotation and leaves translation unchanged");
    rejects([&] { first.node_world_matrix(4); });
    first.visible = false;
    first.reset_pose();
    check(near(glm::vec3{first.node_world_matrix(2)[3]}, {11, 2, 3}) && !first.visible &&
              near(glm::vec3{second.node_world_matrix(2)[3]}, {1, 2, 3}) && second.visible,
          "resetting a pose preserves placement and visibility without affecting other models");
    check(near(glm::vec3{first.model_matrices()[2][3]}, {1, 2, 3}),
          "reset restores the default pose");
    rejects([&] { first.set_local_transform(4, {}); });
    rejects([&] { first.set_local_transform(0, {.scale = {0, 1, 1}}); });
    check(near(glm::vec3{first.model_matrices()[2][3]}, {1, 2, 3}), "failed edit preserves pose");
}

void invalid_models()
{
    rejects([] {
        lc1::scene::ModelDefinition::Source model{std::vector<lc1::scene::Mesh>{},
                                                  {{.parent_index = 0}}};
    });
    rejects([] {
        lc1::scene::ModelDefinition::Source model{std::vector<lc1::scene::Mesh>{},
                                                  {{.parent_index = 1}, {.parent_index = 0}}};
    });
    rejects([] {
        lc1::scene::ModelDefinition::Source model{std::vector<lc1::scene::Mesh>{},
                                                  {{.mesh_index = 0}}};
    });
    rejects([] {
        lc1::scene::ModelDefinition::Source model{std::vector<lc1::scene::Mesh>{},
                                                  {{.transform = {.rotation = {0, 0, 0, 0}}}}};
    });
    rejects([] {
        lc1::scene::ModelDefinition::Source model{
            std::vector<lc1::scene::Mesh>{},
            {{.transform = {.translation = {std::numeric_limits<float>::infinity(), 0, 0}}}}};
    });
    rejects([] {
        lc1::scene::ModelDefinition::Source model{
            std::vector<lc1::scene::Mesh>{lc1::scene::Mesh{{}, {0, 1, 2}}}, {{.mesh_index = 0}}};
    });
    lc1::scene::ModelDefinition::Source const empty{std::vector<lc1::scene::Mesh>{},
                                                    std::vector<lc1::scene::ModelNode>{}};
    check(lc1::scene::ModelState{empty.definition()}.model_matrices().empty(),
          "empty model has an empty pose");
    rejects([&] { empty.vertices(0); });
}

void shared_meshes()
{
    std::vector<lc1::scene::Mesh> meshes;
    meshes.emplace_back(std::vector<lc1::Vertex>{{.position = {1, 0, 0}, .uv = {0, 0}}},
                        std::vector<std::uint32_t>{});
    meshes.emplace_back(std::vector<lc1::Vertex>{{.position = {2, 0, 0}, .uv = {0, 0}}},
                        std::vector<std::uint32_t>{});
    lc1::scene::ModelDefinition::Source const model{
        std::move(meshes), {{.mesh_index = 1}, {.mesh_index = 0}, {.mesh_index = 1}}};
    check(model.mesh_count() == 2 &&
              model.definition().nodes()[0].mesh_index == model.definition().nodes()[2].mesh_index,
          "multiple nodes can reference one mesh without duplicating its geometry");
    check(near(model.vertices(0)[0].position, {1, 0, 0}) &&
              near(model.vertices(1)[0].position, {2, 0, 0}),
          "mesh index selects the correct geometry");
    rejects([&] { model.indices(2); });
}

void single_mesh_compatibility()
{
    lc1::scene::ModelDefinition::Source const model{
        std::vector<lc1::Vertex>{{.position = {1, 0, 0}, .uv = {0, 0}}},
        std::vector<std::uint32_t>{}};
    check(model.mesh_count() == 1 && model.definition().nodes().size() == 1 &&
              model.definition().nodes()[0].mesh_index == 0,
          "legacy geometry creates one mesh and an identity root");
    lc1::scene::ModelState const instance{model.definition()};
    auto const point = instance.model_matrices()[0] * glm::vec4{model.vertices(0)[0].position, 1};
    check(near(glm::vec3{point}, {1, 0, 0}),
          "single-mesh construction preserves geometry under its identity root");
}
} // namespace tests
