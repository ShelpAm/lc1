#include "lc1/scene/gpu-model.hpp"

#include "lc1/error.hpp"
#include "lc1/image.hpp"

#include <array>
#include <glm/gtx/hash.hpp>
#include <optional>
#include <unordered_set>
#include <utility>

namespace lc1::scene {
namespace {
struct InfluenceHash {
    std::size_t operator()(VertexInfluences const &value) const
    {
        return std::hash<glm::uvec4>{}(value.joints) ^ (std::hash<glm::vec4>{}(value.weights) << 1);
    }
};

std::vector<GpuMesh> upload_meshes(Device const &device, ModelDefinition::Source const &model,
                                   UploadBatch *batch)
{
    std::vector<GpuMesh> meshes;
    meshes.reserve(model.mesh_count());
    auto const record = [&](UploadBatch &upload) {
        for (std::size_t i = 0; i < model.mesh_count(); ++i)
            meshes.emplace_back(device, model.vertices(i), model.indices(i), &upload);
    };
    if (batch)
        record(*batch);
    else if (model.mesh_count()) {
        std::vector<GpuBuffer> staging;
        staging.reserve(2 * model.mesh_count());
        one_time_submit(device, [&](vk::raii::CommandBuffer const &commands) {
            UploadBatch upload{commands, staging};
            record(upload);
        });
    }
    return meshes;
}
} // namespace

MaterialTexture ModelTextures::load(Device const &device, std::filesystem::path const &path,
                                    TextureColorSpace space, UploadBatch *batch)
{
    auto const key = std::pair{path.lexically_normal(), space};
    if (auto it = lookup.find(key); it != lookup.end())
        return {.texture = it->second};
    auto texture =
        std::make_unique<GpuTexture>(device, Image::load_from_file(key.first), space, batch);
    auto const *ptr = owned.emplace_back(std::move(texture)).get();
    lookup.emplace(key, ptr);
    return {.texture = ptr};
}

GpuModel::GpuModel(Device const &device, ModelDefinition::Source model,
                   MaterialInfo const &texture_overrides, UploadBatch *batch,
                   ModelTextures *shared_textures)
    : meshes_(upload_meshes(device, model, batch)), definition_(std::move(model).definition()),
      skins_(std::move(model).skins())
{
    // The joint-local box encloses every bind vertex with nonzero weight for
    // that joint. All instances can reuse it, including across animation clips.
    using Bounds = std::array<glm::vec3, 2>;
    std::vector<std::optional<Bounds>> bounds(definition_.nodes().size());
    for (auto const &mesh : skins_) {
        std::unordered_set<VertexInfluences, InfluenceHash> unique;
        std::vector<VertexInfluences> blends;
        std::vector<std::optional<Bounds>> joint_boxes(mesh.skin.joints.size());
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            auto const &influence = mesh.influences[i];
            if (unique.insert(influence).second)
                blends.push_back(influence);
            for (int j = 0; j < 4; ++j) {
                if (influence.weights[j] == 0)
                    continue;
                auto const joint = influence.joints[j];
                auto &local = joint_boxes[joint];
                auto const position = mesh.vertices[i].position;
                if (!local)
                    local = Bounds{position, position};
                else {
                    (*local)[0] = glm::min((*local)[0], position);
                    (*local)[1] = glm::max((*local)[1], position);
                }
                auto const point = glm::vec3(mesh.skin.inverse_bind_matrices[joint] *
                                             glm::vec4{mesh.vertices[i].position, 1});
                auto &box = bounds[mesh.skin.joints[joint]];
                if (!box)
                    box = Bounds{point, point};
                else {
                    (*box)[0] = glm::min((*box)[0], point);
                    (*box)[1] = glm::max((*box)[1], point);
                }
            }
        }
        // Matches VertexInfluences in mesh_vertex.slang.
        static_assert(sizeof(VertexInfluences) == 32 && offsetof(VertexInfluences, weights) == 16);
        auto const bytes = std::as_bytes(std::span{mesh.influences});
        auto const topology = std::as_bytes(std::span{mesh.indices});
        auto &binding = skin_bindings_.emplace_back(SkinBinding{
            .influences = GpuBuffer{device, bytes.size(),
                                    vk::BufferUsageFlagBits2::eTransferDst |
                                        vk::BufferUsageFlagBits2::eStorageBuffer |
                                        vk::BufferUsageFlagBits2::eShaderDeviceAddress},
            .indices =
                GpuBuffer{
                    device, topology.size(),
                    vk::BufferUsageFlagBits2::eIndexBuffer |
                        vk::BufferUsageFlagBits2::eTransferDst |
                        vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                        vk::BufferUsageFlagBits2::eAccelerationStructureBuildInputReadOnlyKHR},
            .alternate_mesh = {},
            .bounds = {},
            .blends = std::move(blends)});
        for (std::size_t j = 0; j < joint_boxes.size(); ++j)
            if (joint_boxes[j])
                binding.bounds.push_back({j, *joint_boxes[j]});
        // Hand-built assets may bind a different topology to the same source mesh.
        // Only fetch directly from its vertex buffer when the binding matches exactly.
        auto const source_mesh = *definition_.nodes()[mesh.node].mesh_index;
        if (!std::ranges::equal(model.vertices(source_mesh), mesh.vertices) ||
            !std::ranges::equal(model.indices(source_mesh), mesh.indices))
            binding.alternate_mesh =
                std::make_unique<GpuMesh>(device, std::span<Vertex const>{mesh.vertices},
                                          std::span<std::uint32_t const>{mesh.indices}, batch);
        binding.rigid = binding.bounds.size() == 1 && binding.blends.size() == 1 &&
                        binding.blends.front().weights == glm::vec4{1, 0, 0, 0} &&
                        !binding.alternate_mesh;
        GpuBuffer staging{device, bytes.size(), vk::BufferUsageFlagBits2::eTransferSrc,
                          vma::AllocationCreateFlagBits::eHostAccessSequentialWrite};
        staging.upload(bytes);
        GpuBuffer index_staging{device, topology.size(), vk::BufferUsageFlagBits2::eTransferSrc,
                                vma::AllocationCreateFlagBits::eHostAccessSequentialWrite};
        index_staging.upload(topology);
        auto const record = [&](vk::raii::CommandBuffer const &cmd) {
            cmd.copyBuffer(*staging.raii(), *binding.influences.raii(),
                           vk::BufferCopy{.size = bytes.size()});
            cmd.copyBuffer(*index_staging.raii(), *binding.indices.raii(),
                           vk::BufferCopy{.size = topology.size()});
            vk::MemoryBarrier2 const ready{
                .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader |
                                vk::PipelineStageFlagBits2::eVertexShader |
                                vk::PipelineStageFlagBits2::eIndexInput |
                                vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                                vk::PipelineStageFlagBits2::eFragmentShader,
                .dstAccessMask =
                    vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eIndexRead};
            cmd.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(ready));
        };
        if (batch) {
            record(batch->commands);
            batch->staging.push_back(std::move(staging));
            batch->staging.push_back(std::move(index_staging));
        }
        else
            one_time_submit(device, record);
    }
    for (std::size_t node = 0; node < bounds.size(); ++node)
        if (bounds[node])
            joint_bounds_.push_back({node, *bounds[node]});

    auto source = std::move(model).embedded_materials();
    mesh_materials_ = std::move(source.mesh_materials);
    std::vector<std::array<GpuTexture const *, 2>> uploaded(source.images.size());
    auto const upload = [&](std::optional<std::size_t> image_index, TextureColorSpace space,
                            MaterialTexture override) -> MaterialTexture {
        if (override.texture)
            return override;
        if (!image_index)
            return {};
        auto const &input = source.images.at(*image_index);
        if (auto const *path = std::get_if<std::filesystem::path>(&input)) {
            auto &textures = shared_textures ? *shared_textures : material_textures_;
            return textures.load(device, *path, space, batch);
        }
        auto const &image = std::get<EmbeddedImage>(input);
        auto &texture = uploaded[*image_index][space == TextureColorSpace::Srgb ? 0 : 1];
        if (!texture) {
            material_textures_.owned.push_back(std::make_unique<GpuTexture>(
                device, vk::Extent2D{image.extent.x, image.extent.y}, image.rgba, space, batch));
            texture = material_textures_.owned.back().get();
        }
        return {.texture = texture};
    };
    materials_.reserve(source.materials.size());
    for (auto const &material : source.materials) {
        materials_.push_back({
            .parameters = material.parameters,
            .base_color =
                upload(material.base_color, TextureColorSpace::Srgb, texture_overrides.base_color),
            .metallic_roughness = upload(material.metallic_roughness, TextureColorSpace::Linear,
                                         texture_overrides.metallic_roughness),
            .normal = upload(material.normal, TextureColorSpace::Linear, texture_overrides.normal),
            .emissive =
                upload(material.emissive, TextureColorSpace::Srgb, texture_overrides.emissive),
        });
    }
}

GpuModel::GpuModel(GpuMesh mesh) : definition_(1, {{.name = "Mesh", .mesh_index = 0}})
{
    meshes_.push_back(std::move(mesh));
}

GpuModel::GpuModel(std::vector<GpuMesh> meshes, ModelDefinition definition)
    : meshes_(std::move(meshes)), definition_(std::move(definition))
{
    for (auto const &node : definition_.nodes())
        if (!node.mesh_indices_in_range(meshes_.size()))
            throw Error("GPU model mesh index is out of range");
}

ModelDefinition const &GpuModel::definition() const &
{
    return definition_;
}

std::span<GpuMesh const> GpuModel::meshes() const &
{
    return meshes_;
}

bool GpuModel::has_embedded_materials() const
{
    return !mesh_materials_.empty();
}

MaterialInfo const &GpuModel::embedded_material(std::size_t mesh_index) const
{
    return materials_[mesh_materials_[mesh_index]];
}

} // namespace lc1::scene
