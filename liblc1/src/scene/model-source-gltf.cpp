#include "lc1/error.hpp"
#include "lc1/scene/glb.hpp"
#include "lc1/scene/model-definition.hpp"
#include "lc1/utf8-path.hpp"

#include <spdlog/spdlog.h>
#include <tiny_gltf.h>
#include <zstd.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <ranges>
#include <utility>

namespace lc1::scene {
namespace {
template <typename T> T const &element(std::vector<T> const &values, int index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= values.size())
        throw Error("glTF array index is out of range: {}", index);
    return values[static_cast<std::size_t>(index)];
}

// Read little-endian components without alignment or aliasing assumptions.
class AccessorReader {
  public:
    AccessorReader(tinygltf::Model const &model, int index, int type)
        : accessor_(element(model.accessors, index))
    {
        if (accessor_.type != type || accessor_.sparse.isSparse)
            throw Error("unsupported glTF accessor shape or sparse storage");
        component_size_ = tinygltf::GetComponentSizeInBytes(accessor_.componentType);
        components_ = tinygltf::GetNumComponentsInType(type);
        if (component_size_ <= 0 || component_size_ > 4 || components_ <= 0 ||
            (accessor_.componentType == TINYGLTF_COMPONENT_TYPE_FLOAT && accessor_.normalized))
            throw Error("invalid glTF accessor component type");
        auto const &view = element(model.bufferViews, accessor_.bufferView);
        auto const &buffer = element(model.buffers, view.buffer);
        auto const packed = static_cast<std::size_t>(component_size_ * components_);
        stride_ = view.byteStride == 0 ? packed : view.byteStride;
        if (stride_ < packed || stride_ % static_cast<std::size_t>(component_size_) != 0 ||
            view.byteOffset > buffer.data.size() ||
            view.byteLength > buffer.data.size() - view.byteOffset ||
            accessor_.byteOffset > view.byteLength)
            throw Error("invalid glTF accessor buffer range or stride");
        auto const available = view.byteLength - accessor_.byteOffset;
        if (accessor_.count != 0 &&
            (available < packed || (accessor_.count - 1) > (available - packed) / stride_))
            throw Error("glTF accessor exceeds its buffer view");
        data_ = std::span{buffer.data}.subspan(view.byteOffset + accessor_.byteOffset, available);
    }

    std::size_t count() const { return accessor_.count; }

    int component_type() const { return accessor_.componentType; }

    bool normalized() const { return accessor_.normalized; }

    double read(std::size_t index, int component = 0) const
    {
        if (index >= count() || component < 0 || component >= components_)
            throw Error("glTF accessor element is out of range");
        auto const offset = index * stride_ + static_cast<std::size_t>(component * component_size_);
        std::uint32_t bits = 0;
        for (int byte = 0; byte < component_size_; ++byte)
            bits |= static_cast<std::uint32_t>(data_[offset + static_cast<std::size_t>(byte)])
                    << (8 * byte);
        double value{};
        switch (accessor_.componentType) {
        case TINYGLTF_COMPONENT_TYPE_FLOAT:
            value = std::bit_cast<float>(bits);
            break;
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
            value = normalized() ? bits / 255.0 : bits;
            break;
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
            value = normalized() ? bits / 65535.0 : bits;
            break;
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
            value = bits;
            break;
        default:
            throw Error("unsupported glTF accessor component encoding");
        }
        if (!std::isfinite(value))
            throw Error("glTF accessor contains a non-finite value");
        return value;
    }

    void require_float() const
    {
        if (component_type() != TINYGLTF_COMPONENT_TYPE_FLOAT || normalized())
            throw Error("glTF attribute requires unnormalized float components");
    }

    glm::vec3 vec3(std::size_t index) const
    {
        return {read(index, 0), read(index, 1), read(index, 2)};
    }

  private:
    tinygltf::Accessor const &accessor_;
    std::span<unsigned char const> data_;
    std::size_t stride_{};
    int component_size_{};
    int components_{};
};

NodeTransform matrix_transform(glm::mat4 const &matrix)
{
    NodeTransform result{.translation = glm::vec3{matrix[3]}};
    glm::mat3 basis{matrix};
    for (glm::length_t column = 0; column < 3; ++column) {
        result.scale[column] = glm::length(basis[column]);
        if (!std::isfinite(result.scale[column]) || result.scale[column] == 0)
            throw Error("glTF node matrix must be finite and invertible");
        basis[column] /= result.scale[column];
    }
    if (glm::determinant(basis) < 0) {
        result.scale.x = -result.scale.x;
        basis[0] = -basis[0];
    }
    result.rotation = glm::quat_cast(basis);
    auto const reconstructed = result.matrix();
    for (glm::length_t column = 0; column < 4; ++column)
        for (glm::length_t row = 0; row < 4; ++row)
            if (!std::isfinite(matrix[column][row]) ||
                std::abs(matrix[column][row] - reconstructed[column][row]) >
                    1e-5F * std::max(1.0F, std::abs(matrix[column][row])))
                throw Error("glTF node matrix contains unsupported shear or perspective");
    return result;
}

NodeTransform node_transform(tinygltf::Node const &node)
{
    if (!node.matrix.empty()) {
        if (node.matrix.size() != 16 || !node.translation.empty() || !node.rotation.empty() ||
            !node.scale.empty())
            throw Error("invalid glTF node matrix/TRS combination");
        glm::mat4 matrix{};
        for (std::size_t i = 0; i < 16; ++i)
            matrix[static_cast<glm::length_t>(i / 4)][static_cast<glm::length_t>(i % 4)] =
                static_cast<float>(node.matrix[i]);
        return matrix_transform(matrix);
    }
    NodeTransform result;
    auto assign = [](std::vector<double> const &source, glm::vec3 &target) {
        if (source.empty())
            return;
        if (source.size() != 3)
            throw Error("invalid glTF node vector");
        target = {source[0], source[1], source[2]};
    };
    assign(node.translation, result.translation);
    assign(node.scale, result.scale);
    if (!node.rotation.empty()) {
        if (node.rotation.size() != 4)
            throw Error("invalid glTF node quaternion");
        result.rotation = {
            static_cast<float>(node.rotation[3]), static_cast<float>(node.rotation[0]),
            static_cast<float>(node.rotation[1]), static_cast<float>(node.rotation[2])};
    }
    result.matrix();
    return result;
}

struct Attributes {
    std::vector<Vertex> vertices;
    std::vector<VertexInfluences> influences;
};

Attributes read_attributes(tinygltf::Model const &model, tinygltf::Primitive const &primitive)
{
    auto const position = primitive.attributes.find("POSITION");
    if (position == primitive.attributes.end())
        throw Error("glTF primitive has no POSITION");
    AccessorReader positions{model, position->second, TINYGLTF_TYPE_VEC3};
    positions.require_float();
    if (positions.count() == 0 || positions.count() > std::numeric_limits<std::uint32_t>::max())
        throw Error("invalid glTF vertex count");
    std::vector<Vertex> vertices(positions.count());
    std::vector<VertexInfluences> influences;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        vertices[i].position = positions.vec3(i);
        vertices[i].uv = {0, 0};
    }
    auto const joints = primitive.attributes.find("JOINTS_0");
    auto const weights = primitive.attributes.find("WEIGHTS_0");
    if ((joints == primitive.attributes.end()) != (weights == primitive.attributes.end()))
        throw Error("glTF joints and weights must be supplied together");
    if (joints != primitive.attributes.end()) {
        AccessorReader joint_values{model, joints->second, TINYGLTF_TYPE_VEC4};
        AccessorReader weight_values{model, weights->second, TINYGLTF_TYPE_VEC4};
        if (joint_values.count() != vertices.size() || weight_values.count() != vertices.size() ||
            joint_values.normalized() ||
            (joint_values.component_type() != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE &&
             joint_values.component_type() != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT))
            throw Error("invalid glTF skin attribute encoding or count");
        if (weight_values.component_type() != TINYGLTF_COMPONENT_TYPE_FLOAT &&
            !((weight_values.component_type() == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
               weight_values.component_type() == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) &&
              weight_values.normalized()))
            throw Error("invalid glTF skin weight encoding");
        if (weight_values.component_type() == TINYGLTF_COMPONENT_TYPE_FLOAT)
            weight_values.require_float();
        influences.resize(vertices.size());
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            float sum = 0;
            for (int j = 0; j < 4; ++j) {
                influences[i].joints[j] = static_cast<unsigned>(joint_values.read(i, j));
                auto const weight = static_cast<float>(weight_values.read(i, j));
                if (weight < 0)
                    throw Error("glTF skin weight must be nonnegative");
                influences[i].weights[j] = weight;
                sum += weight;
            }
            if (!std::isfinite(sum) || sum <= 0)
                throw Error("glTF skin weights require a positive finite sum");
            influences[i].weights /= sum;
        }
    }
    for (auto const &[name, index] : primitive.attributes) {
        if (name == "POSITION" || name == "JOINTS_0" || name == "WEIGHTS_0")
            continue;
        int type{};
        if (name == "NORMAL")
            type = TINYGLTF_TYPE_VEC3;
        else if (name == "TANGENT")
            type = TINYGLTF_TYPE_VEC4;
        else if (name == "TEXCOORD_0")
            type = TINYGLTF_TYPE_VEC2;
        else if (name == "COLOR_0")
            type = element(model.accessors, index).type;
        else
            throw Error("unsupported glTF vertex attribute: {}", name);
        if (name == "COLOR_0" && type != TINYGLTF_TYPE_VEC3 && type != TINYGLTF_TYPE_VEC4)
            throw Error("invalid glTF vertex color shape");
        AccessorReader values{model, index, type};
        if (values.count() != vertices.size())
            throw Error("glTF vertex attribute count mismatch");
        if (name == "NORMAL" || name == "TANGENT")
            values.require_float();
        else if (values.component_type() != TINYGLTF_COMPONENT_TYPE_FLOAT &&
                 !((values.component_type() == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
                    values.component_type() == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) &&
                   values.normalized()))
            throw Error("invalid glTF UV/color component encoding");
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            if (name == "NORMAL")
                vertices[i].normal = values.vec3(i);
            else if (name == "TANGENT") {
                auto const sign = values.read(i, 3);
                if (sign != -1 && sign != 1)
                    throw Error("glTF tangent handedness must be -1 or 1");
                vertices[i].tangent = {values.vec3(i), sign};
            }
            else if (name == "TEXCOORD_0")
                vertices[i].uv = {values.read(i, 0), values.read(i, 1)};
            else {
                vertices[i].color = values.vec3(i);
                if (type == TINYGLTF_TYPE_VEC4 && values.read(i, 3) != 1)
                    throw Error("glTF vertex alpha is unsupported");
            }
        }
    }
    return {std::move(vertices), std::move(influences)};
}

Mesh import_primitive(tinygltf::Model const &model, tinygltf::Primitive const &primitive,
                      Attributes &attributes, std::vector<VertexInfluences> &influences)
{
    auto &vertices = attributes.vertices;
    std::vector<std::uint32_t> indices;
    if (primitive.indices >= 0) {
        AccessorReader values{model, primitive.indices, TINYGLTF_TYPE_SCALAR};
        if (values.normalized() ||
            (values.component_type() != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE &&
             values.component_type() != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT &&
             values.component_type() != TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT))
            throw Error("invalid glTF index encoding");
        indices.reserve(values.count());
        for (std::size_t i = 0; i < values.count(); ++i) {
            auto const index = static_cast<std::uint32_t>(values.read(i));
            if (index >= vertices.size())
                throw Error("glTF index exceeds vertex count");
            indices.push_back(index);
        }
    }
    else {
        indices.resize(vertices.size());
        std::iota(indices.begin(), indices.end(), 0U);
    }
    if (indices.empty() || indices.size() % 3 != 0)
        throw Error("glTF primitive requires complete triangles");
    if (!primitive.attributes.contains("NORMAL")) {
        std::vector<Vertex> flat;
        flat.reserve(indices.size());
        if (!attributes.influences.empty())
            influences.reserve(indices.size());
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            auto const normal =
                glm::cross(vertices[indices[i + 1]].position - vertices[indices[i]].position,
                           vertices[indices[i + 2]].position - vertices[indices[i]].position);
            if (glm::length(normal) == 0 || !std::isfinite(glm::length(normal)))
                throw Error("cannot generate glTF normals for a degenerate triangle");
            for (std::size_t corner = 0; corner < 3; ++corner) {
                auto vertex = vertices[indices[i + corner]];
                vertex.normal = glm::normalize(normal);
                flat.push_back(vertex);
                if (!attributes.influences.empty())
                    influences.push_back(attributes.influences[indices[i + corner]]);
            }
        }
        std::iota(indices.begin(), indices.end(), 0U);
        return {std::move(flat), std::move(indices)};
    }
    influences = std::move(attributes.influences);
    return {std::move(vertices), std::move(indices)};
}

tinygltf::Model read_gltf(std::filesystem::path const &path, bool decode_images)
{
    auto const file = glb_file(path);
    auto const extension = file.extension();
    bool const compressed = extension == ".zst" && file.stem().extension() == ".glb";
    if (!compressed && extension != ".gltf" && extension != ".glb")
        throw Error("expected a .gltf, .glb or .glb.zst model");
    tinygltf::Model source;
    tinygltf::TinyGLTF loader;
    bool const binary = extension != ".gltf";
    if (binary)
        loader.SetURICallbacks({.encode = {},
                                .decode = [](auto const &, auto *, void *) { return false; },
                                .user_data = nullptr});
    loader.SetImageLoader(
        [binary, decode_images](tinygltf::Image *image, int index, std::string *error,
                                std::string *warning, int width, int height,
                                unsigned char const *bytes, int size, void *) {
            if (!decode_images || !binary || image->bufferView < 0)
                return true;
            return tinygltf::LoadImageData(image, index, error, warning, width, height, bytes, size,
                                           nullptr);
        },
        nullptr);
    std::string error, warning;
    auto const utf8 = file.u8string();
    std::string const filename{utf8.begin(), utf8.end()};
    bool loaded;
    if (compressed) {
        std::vector<unsigned char> packed;
        if (!tinygltf::ReadWholeFile(&packed, &error, filename, nullptr))
            throw Error("failed to read {}: {}", filename, error);
        auto const size = ZSTD_getFrameContentSize(packed.data(), packed.size());
        if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || size == 0 ||
            size > loader.GetMaxExternalFileSize())
            throw Error("invalid or missing zstd frame size in {}", filename);
        std::vector<unsigned char> bytes(size);
        auto const result =
            ZSTD_decompress(bytes.data(), bytes.size(), packed.data(), packed.size());
        if (ZSTD_isError(result))
            throw Error("failed to decompress {}: {}", filename, ZSTD_getErrorName(result));
        if (result != size)
            throw Error("incorrect decompressed GLB size in {}", filename);
        loaded = loader.LoadBinaryFromMemory(&source, &error, &warning, bytes.data(),
                                             static_cast<unsigned>(bytes.size()));
    }
    else
        loaded = binary ? loader.LoadBinaryFromFile(&source, &error, &warning, filename)
                        : loader.LoadASCIIFromFile(&source, &error, &warning, filename);
    if (!warning.empty())
        spdlog::warn("[gltf] {}", warning);
    if (!loaded)
        throw Error("failed to load glTF model {}: {}", filename, error);
    if (!source.extensionsRequired.empty())
        throw Error("required glTF extensions are unsupported");
    for (auto const &image : source.images) {
        if (!binary)
            throw Error("model textures require a GLB");
        if (image.bufferView >= 0)
            continue;
        auto const &uri = image.uri;
        if (uri.empty() || uri.starts_with('/') ||
            uri.find_first_of(":\\%?#") != std::string::npos || uri.contains('\0') ||
            std::ranges::contains(path_from_utf8(uri), ".."))
            throw Error("expected a local image path relative to the GLB: {}", uri);
    }
    return source;
}

struct AnimatedHierarchy {
    std::vector<ModelNode> nodes;
    std::vector<std::optional<std::size_t>> mapping;
    std::vector<AnimationClip> animations;
};

AnimatedHierarchy import_hierarchy(tinygltf::Model const &source,
                                   std::vector<std::vector<std::size_t>> const *mesh_indices)
{
    // Keep a common identity root outside authored hierarchy and animation targets.
    std::vector<ModelNode> nodes{{.name = "Import root"}};
    std::vector<std::optional<std::size_t>> mapping(source.nodes.size());

    struct PendingNode {
        int index;
        std::size_t parent;
        MeshLayer layer;
    };

    std::vector<PendingNode> pending;
    if (!source.scenes.empty()) {
        auto const scene_index = source.defaultScene < 0 ? 0 : source.defaultScene;
        auto const &primary = element(source.scenes, scene_index);
        // Only opted-in assets contribute a second set of roots. Each common
        // root (notably the skeleton) keeps a single set of animation targets.
        auto const *alternate = &primary;
        if (primary.extras.Has("lc1_alternate_scene")) {
            auto const &index = primary.extras.Get("lc1_alternate_scene");
            if (!index.IsInt())
                throw Error("glTF lc1_alternate_scene must be a scene index");
            alternate = &element(source.scenes, index.GetNumberAsInt());
            for (int root : std::views::reverse(alternate->nodes))
                if (!std::ranges::contains(primary.nodes, root))
                    pending.push_back({root, 0, MeshLayer::Alternate});
        }
        for (int root : std::views::reverse(primary.nodes)) {
            bool const shared =
                alternate == &primary || std::ranges::contains(alternate->nodes, root);
            pending.push_back({root, 0, shared ? MeshLayer::Shared : MeshLayer::Primary});
        }
    }
    else {
        std::vector<bool> children(source.nodes.size());
        for (auto const &node : source.nodes)
            for (auto const child : node.children) {
                element(source.nodes, child);
                children[static_cast<std::size_t>(child)] = true;
            }
        for (auto i = children.size(); i > 0; --i)
            if (!children[i - 1])
                pending.push_back({static_cast<int>(i - 1), 0, MeshLayer::Shared});
    }
    while (!pending.empty()) {
        auto const [index, parent, layer] = pending.back();
        pending.pop_back();
        auto const &node = element(source.nodes, index);
        if (mapping[static_cast<std::size_t>(index)])
            throw Error("glTF nodes contain a cycle or multiple parents");
        if (!node.weights.empty())
            throw Error("glTF morph weights are unsupported");
        auto const imported = nodes.size();
        mapping[static_cast<std::size_t>(index)] = imported;
        nodes.push_back({.name = node.name,
                         .parent_index = parent,
                         .transform = node_transform(node),
                         .layer = layer});
        if (mesh_indices && node.mesh >= 0) {
            std::vector<std::string> variants;
            if (node.extras.Has("lc1_variants")) {
                auto const &names = node.extras.Get("lc1_variants");
                if (!names.IsArray() || !names.ArrayLen())
                    throw Error("glTF lc1_variants requires a nonempty list of names");
                for (auto const &name : names.Get<tinygltf::Value::Array>()) {
                    if (!name.IsString() || name.Get<std::string>().empty())
                        throw Error("glTF mesh variant requires a nonempty name");
                    variants.push_back(name.Get<std::string>());
                }
            }
            auto const &primitives = element(*mesh_indices, node.mesh);
            if (primitives.size() == 1) {
                nodes[imported].mesh_index = primitives.front();
                nodes[imported].mesh_variants = std::move(variants);
            }
            else
                for (auto const mesh : primitives)
                    nodes.push_back({.name = node.name + "/primitive",
                                     .parent_index = imported,
                                     .mesh_index = mesh,
                                     .layer = layer,
                                     .mesh_variants = variants});
        }
        for (auto it = node.children.rbegin(); it != node.children.rend(); ++it)
            pending.push_back({*it, imported, layer});
    }
    if (source.scenes.empty() && std::ranges::any_of(mapping, [](auto const &v) { return !v; }))
        throw Error("glTF hierarchy contains an unreachable cycle");

    std::vector<AnimationClip> animations;
    animations.reserve(source.animations.size());
    for (auto const &animation : source.animations) {
        AnimationClip clip{.name = animation.name, .channels = {}};
        clip.channels.reserve(animation.channels.size());
        for (auto const &channel : animation.channels) {
            auto const &target = element(source.nodes, channel.target_node);
            auto const mapped = mapping[static_cast<std::size_t>(channel.target_node)];
            if (!mapped)
                continue;
            if (!target.matrix.empty())
                throw Error("glTF animation cannot target a matrix node");
            auto const &sampler = element(animation.samplers, channel.sampler);
            AnimationChannel imported{
                .node = *mapped, .times = {}, .values = std::vector<glm::vec3>{}};
            if (sampler.interpolation == "STEP")
                imported.interpolation = AnimationChannel::Interpolation::Step;
            else if (sampler.interpolation != "LINEAR")
                throw Error("unsupported glTF animation interpolation");
            if (channel.target_path == "translation")
                imported.path = AnimationChannel::Path::Translation;
            else if (channel.target_path == "rotation")
                imported.path = AnimationChannel::Path::Rotation;
            else if (channel.target_path == "scale")
                imported.path = AnimationChannel::Path::Scale;
            else
                throw Error("unsupported glTF animation target: {}", channel.target_path);
            AccessorReader times{source, sampler.input, TINYGLTF_TYPE_SCALAR};
            times.require_float();
            bool const rotation = imported.path == AnimationChannel::Path::Rotation;
            AccessorReader values{source, sampler.output,
                                  rotation ? TINYGLTF_TYPE_VEC4 : TINYGLTF_TYPE_VEC3};
            values.require_float();
            if (times.count() != values.count())
                throw Error("glTF animation key count mismatch");
            imported.times.reserve(times.count());
            if (rotation)
                imported.values = std::vector<glm::quat>{};
            std::visit([&](auto &keys) { keys.reserve(times.count()); }, imported.values);
            for (std::size_t i = 0; i < times.count(); ++i) {
                imported.times.push_back(static_cast<float>(times.read(i)));
                if (rotation)
                    std::get<std::vector<glm::quat>>(imported.values)
                        .emplace_back(values.read(i, 3), values.read(i, 0), values.read(i, 1),
                                      values.read(i, 2));
                else
                    std::get<std::vector<glm::vec3>>(imported.values).push_back(values.vec3(i));
            }
            clip.channels.push_back(std::move(imported));
        }
        if (!clip.channels.empty())
            animations.push_back(std::move(clip));
    }
    return {std::move(nodes), std::move(mapping), std::move(animations)};
}
} // namespace

std::map<std::string, float>
ModelDefinition::load_animation_durations(std::filesystem::path const &path)
{
    auto const source = read_gltf(path, false);
    auto const hierarchy = import_hierarchy(source, nullptr);
    std::map<std::string, float> durations;
    for (auto const &clip : hierarchy.animations) {
        clip.validate(hierarchy.nodes.size());
        durations.try_emplace(clip.name, clip.duration());
    }
    return durations;
}

ModelDefinition::Source ModelDefinition::load_from_gltf(std::filesystem::path const &path)
{
    auto source = read_gltf(path, true);
    EmbeddedMaterials imported_materials;
    if (path.extension() != ".gltf" && !source.materials.empty()) {
        std::vector<std::optional<std::size_t>> image_indices(source.images.size());
        auto const texture_image = [&](auto const &binding) -> std::optional<std::size_t> {
            if (binding.index < 0)
                return std::nullopt;
            auto const &texture = element(source.textures, binding.index);
            element(source.images, texture.source);
            auto &image = source.images[texture.source];
            if (binding.texCoord != 0 || binding.extensions.contains("KHR_texture_transform"))
                throw Error("GLB textures require untransformed TEXCOORD_0");
            auto &index = image_indices[texture.source];
            if (index)
                return index;
            index = imported_materials.images.size();
            if (image.bufferView < 0)
                imported_materials.images.emplace_back(path.parent_path() /
                                                       path_from_utf8(image.uri));
            else {
                if (image.bits != 8 || image.component != 4 || image.width <= 0 ||
                    image.height <= 0)
                    throw Error("GLB embedded textures require decoded RGBA8 images");
                imported_materials.images.emplace_back(EmbeddedImage{
                    {static_cast<unsigned>(image.width), static_cast<unsigned>(image.height)},
                    std::move(image.image)});
            }
            return index;
        };
        for (auto const &material : source.materials) {
            auto const &pbr = material.pbrMetallicRoughness;
            auto const &color = pbr.baseColorFactor;
            auto const &emissive = material.emissiveFactor;
            imported_materials.materials.push_back({
                .parameters = {.base_color_factor = {color[0], color[1], color[2], color[3]},
                               .emissive_factor = {emissive[0], emissive[1], emissive[2]},
                               .metallic_factor = static_cast<float>(pbr.metallicFactor),
                               .roughness_factor = static_cast<float>(pbr.roughnessFactor),
                               .normal_scale = static_cast<float>(material.normalTexture.scale)},
                .base_color = texture_image(pbr.baseColorTexture),
                .metallic_roughness = texture_image(pbr.metallicRoughnessTexture),
                .normal = texture_image(material.normalTexture),
                .emissive = texture_image(material.emissiveTexture),
            });
        }
        imported_materials.materials.emplace_back();
    }

    std::vector<Mesh> meshes;

    struct PrimitiveSkin {
        std::vector<VertexInfluences> influences;
        std::uint32_t highest_unused_joint = 0;
    };

    std::vector<PrimitiveSkin> primitive_skins;
    std::vector<std::vector<std::size_t>> mesh_indices(source.meshes.size());
    for (std::size_t i = 0; i < source.meshes.size(); ++i) {
        auto const &mesh = source.meshes[i];
        if (!mesh.weights.empty())
            throw Error("glTF morph weights are unsupported");
        // Material splits commonly share every accessor. Flat shading expands only indexed
        // corners, so keep the decoded input until a different stream replaces it.
        Attributes attributes;
        tinygltf::Primitive const *previous = nullptr;
        for (auto const &primitive : mesh.primitives) {
            if ((primitive.mode != -1 && primitive.mode != TINYGLTF_MODE_TRIANGLES) ||
                !primitive.targets.empty() || !primitive.extensions.empty())
                throw Error("unsupported glTF primitive mode, morph targets or extensions");
            if (!imported_materials.materials.empty()) {
                auto const material = primitive.material < 0
                                          ? source.materials.size()
                                          : static_cast<std::size_t>(primitive.material);
                if (primitive.material >= 0)
                    element(source.materials, primitive.material);
                auto const &binding = imported_materials.materials[material];
                if ((binding.base_color || binding.metallic_roughness || binding.normal ||
                     binding.emissive) &&
                    !primitive.attributes.contains("TEXCOORD_0"))
                    throw Error("GLB textured primitives require TEXCOORD_0");
                imported_materials.mesh_materials.push_back(material);
            }
            mesh_indices[i].push_back(meshes.size());
            auto &binding = primitive_skins.emplace_back();
            if (!previous || primitive.attributes != previous->attributes)
                attributes = read_attributes(source, primitive);
            meshes.push_back(import_primitive(source, primitive, attributes, binding.influences));
            previous = primitive.attributes.contains("NORMAL") ? nullptr : &primitive;
            if (previous || primitive.indices < 0)
                continue;

            // Validate the full accessor in Mesh first. Only the referenced subset belongs to
            // this primitive's bounds, deformation and GPU buffers. Preserve triangle order.
            auto &geometry = meshes.back();
            auto &vertices = geometry.vertices_;
            auto &weights = binding.influences;
            std::vector<std::uint32_t> remap(vertices.size());
            for (auto index : geometry.indices_)
                remap[index] = 1;
            std::uint32_t count = 0;
            for (std::size_t v = 0; v < vertices.size(); ++v) {
                if (!remap[v]) {
                    if (!weights.empty())
                        for (int j = 0; j < 4; ++j)
                            binding.highest_unused_joint =
                                std::max(binding.highest_unused_joint, weights[v].joints[j]);
                    continue;
                }
                remap[v] = count;
                if (v != count) {
                    vertices[count] = vertices[v];
                    if (!weights.empty())
                        weights[count] = weights[v];
                }
                ++count;
            }
            if (count != vertices.size()) {
                for (auto &index : geometry.indices_)
                    index = remap[index];
                vertices.resize(count);
                vertices.shrink_to_fit();
                if (!weights.empty()) {
                    weights.resize(count);
                    weights.shrink_to_fit();
                }
            }
        }
    }
    auto [nodes, mapping, animations] = import_hierarchy(source, &mesh_indices);
    // Validate even unused skin records at the file boundary.
    std::vector<Skin> skins;
    for (auto const &skin : source.skins) {
        if (skin.joints.empty())
            throw Error("glTF skin requires joints");
        Skin imported;
        for (auto const joint : skin.joints) {
            element(source.nodes, joint);
            auto const mapped = mapping[static_cast<std::size_t>(joint)];
            if (!mapped)
                throw Error("glTF skin joint is outside the selected scene");
            imported.joints.push_back(*mapped);
        }
        imported.inverse_bind_matrices.resize(skin.joints.size(), glm::mat4{1});
        if (skin.inverseBindMatrices >= 0) {
            AccessorReader values{source, skin.inverseBindMatrices, TINYGLTF_TYPE_MAT4};
            values.require_float();
            if (values.count() != skin.joints.size())
                throw Error("glTF inverse bind matrix count mismatch");
            for (std::size_t i = 0; i < values.count(); ++i)
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                        imported.inverse_bind_matrices[i][c][r] =
                            static_cast<float>(values.read(i, c * 4 + r));
        }
        skins.push_back(std::move(imported));
    }
    // The ModelDefinition::Source constructor owns the final validation of palette indices and
    // transforms.
    std::vector<SkinnedMesh> bindings;
    for (std::size_t i = 0; i < source.nodes.size(); ++i) {
        auto const &node = source.nodes[i];
        if (!mapping[i] || node.skin < 0)
            continue;
        auto const &skin = element(skins, node.skin);
        if (node.mesh < 0)
            throw Error("glTF skin requires a mesh");
        auto const &primitives = element(mesh_indices, node.mesh);
        for (std::size_t p = 0; p < primitives.size(); ++p) {
            auto const mesh = primitives[p];
            auto const &binding = primitive_skins[mesh];
            if (binding.influences.empty())
                throw Error("glTF skinned mesh requires vertex influences");
            if (binding.highest_unused_joint >= skin.joints.size())
                throw Error("invalid skin vertex influence");
            auto const target = primitives.size() == 1 ? *mapping[i] : *mapping[i] + 1 + p;
            bindings.push_back({.node = target,
                                .skin = skin,
                                .vertices = meshes[mesh].vertices_,
                                .indices = meshes[mesh].indices_,
                                .influences = binding.influences});
        }
    }
    return ModelDefinition::Source{std::move(meshes), std::move(nodes), std::move(animations),
                                   std::move(bindings), std::move(imported_materials)};
}
} // namespace lc1::scene
