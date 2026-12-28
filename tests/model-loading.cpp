#include "cases.hpp"
#include "lc1/scene/model-definition.hpp"
#include "lc1/scene/model-state.hpp"
#include "support/check.hpp"

#include <tiny_gltf.h>
#include <zstd.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace tests {
template <typename F> void rejects(F action)
{
    try {
        action();
    }
    catch (lc1::Error const &) {
        return;
    }
    throw std::runtime_error("expected glTF import failure");
}

class Fixture {
  public:
    Fixture()
    {
        directory_ = std::filesystem::temp_directory_path() /
                     ("lc1-model-loading-" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(directory_);
    }

    ~Fixture()
    {
        std::error_code error;
        std::filesystem::remove_all(directory_, error);
    }

    std::filesystem::path write(tinygltf::Model model, bool binary = false,
                                bool embed_buffers = true)
    {
        auto const path = directory_ / (binary ? "model.glb" : "model.gltf");
        tinygltf::TinyGLTF writer;
        writer.SetImageWriter(nullptr, nullptr); // Keep the fixture's original image URIs.
        check(
            writer.WriteGltfSceneToFile(&model, path.string(), true, embed_buffers, false, binary),
            "write fixture");
        return path;
    }

  private:
    std::filesystem::path directory_;
};

void append(std::vector<unsigned char> &data, std::uint32_t bits, int size = 4)
{
    for (int i = 0; i < size; ++i)
        data.push_back(static_cast<unsigned char>((bits >> (i * 8)) & 255));
}

void append_float(std::vector<unsigned char> &data, float value)
{
    append(data, std::bit_cast<std::uint32_t>(value));
}

tinygltf::Model triangle()
{
    tinygltf::Model source;
    source.asset.version = "2.0";
    source.buffers.emplace_back();
    auto &data = source.buffers[0].data;
    // Interleaved positions/normals; the nonzero buffer and accessor offsets are intentional.
    append_float(data, 42);
    for (auto const position : {glm::vec3{0, 0, 0}, glm::vec3{1, 0, 0}, glm::vec3{0, 1, 0}}) {
        for (int i = 0; i < 3; ++i)
            append_float(data, position[i]);
        for (float normal : {0.0F, 0.0F, 1.0F})
            append_float(data, normal);
    }
    tinygltf::BufferView view;
    view.buffer = 0;
    view.byteOffset = 4;
    view.byteLength = 72;
    view.byteStride = 24;
    source.bufferViews.push_back(view);
    tinygltf::Accessor accessor;
    accessor.bufferView = 0;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_FLOAT;
    accessor.type = TINYGLTF_TYPE_VEC3;
    accessor.count = 3;
    source.accessors.push_back(accessor);
    accessor.byteOffset = 12;
    source.accessors.push_back(accessor);
    view.byteOffset = data.size();
    view.byteLength = 6;
    view.byteStride = 0;
    source.bufferViews.push_back(view);
    for (auto index : {0U, 1U, 2U})
        append(data, index, 2);
    accessor.bufferView = 1;
    accessor.byteOffset = 0;
    accessor.count = 3;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
    accessor.type = TINYGLTF_TYPE_SCALAR;
    source.accessors.push_back(accessor);
    while (data.size() % 4)
        data.push_back(0);
    view.byteOffset = data.size();
    view.byteLength = 8;
    source.bufferViews.push_back(view);
    append_float(data, 0);
    append_float(data, 1);
    accessor.bufferView = 2;
    accessor.count = 2;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_FLOAT;
    source.accessors.push_back(accessor);
    view.byteOffset = data.size();
    view.byteLength = 24;
    source.bufferViews.push_back(view);
    for (float value : {0.0F, 0.0F, 0.0F, 2.0F, 0.0F, 0.0F})
        append_float(data, value);
    accessor.bufferView = 3;
    accessor.type = TINYGLTF_TYPE_VEC3;
    source.accessors.push_back(accessor);
    tinygltf::Primitive primitive;
    primitive.attributes = {{"POSITION", 0}, {"NORMAL", 1}};
    primitive.indices = 2;
    primitive.mode = TINYGLTF_MODE_TRIANGLES;
    tinygltf::Mesh mesh;
    mesh.primitives.push_back(primitive);
    source.meshes.push_back(mesh);
    // Child precedes parent in the file; import must reorder and remap animation targets.
    tinygltf::Node child;
    child.name = "child";
    child.mesh = 0;
    tinygltf::Node parent;
    parent.name = "parent";
    parent.children = {0};
    parent.translation = {0, 3, 0};
    source.nodes = {child, parent};
    tinygltf::Scene scene;
    scene.nodes = {1};
    source.scenes.push_back(scene);
    source.defaultScene = 0;
    tinygltf::Animation animation;
    animation.name = "Move";
    tinygltf::AnimationSampler sampler;
    sampler.input = 3;
    sampler.output = 4;
    sampler.interpolation = "LINEAR";
    animation.samplers.push_back(sampler);
    tinygltf::AnimationChannel channel;
    channel.sampler = 0;
    channel.target_node = 0;
    channel.target_path = "translation";
    animation.channels.push_back(channel);
    source.animations.push_back(animation);
    return source;
}

bool near(glm::vec3 a, glm::vec3 b)
{
    return glm::length(a - b) < 1e-5F;
}

void files_and_animation()
{
    Fixture fixture;
    for (bool binary : {false, true}) {
        auto source = triangle();
        tinygltf::Node correction;
        correction.name = "Axis and unit correction";
        correction.scale = {2, 2, 2};
        correction.children = source.scenes[0].nodes;
        source.scenes[0].nodes = {static_cast<int>(source.nodes.size())};
        source.nodes.push_back(std::move(correction));
        auto const path = fixture.write(source, binary);
        auto model = lc1::scene::ModelDefinition::load_from_file(path);
        auto const durations = lc1::scene::ModelDefinition::load_animation_durations(path);
        check(durations.at("Move") == model.definition().animations()[0].duration(),
              "simulation and presentation use the same clip duration");
        check(model.mesh_count() == 1 && model.indices(0).size() == 3, "triangle geometry");
        check(near(model.vertices(0)[1].position, {1, 0, 0}), "strided positions");
        check(near(model.vertices(0)[1].normal, {0, 0, 1}), "strided normals with accessor offset");
        auto definition = std::move(model).definition();
        lc1::scene::ModelState instance{definition};
        auto const child = definition.find_node("child");
        check(child.has_value(), "node name retained");
        instance.play_animation(0, false);
        instance.update_animation(0.5F);
        auto draws = instance.mesh_placements();
        check(draws.size() == 1, "one draw");
        check(near(glm::vec3{instance.node_world_matrix(*child)[3]}, {2, 6, 0}),
              "animation target remapping and correction order");
        source.scenes[0].nodes = {static_cast<int>(source.nodes.size())};
        source.nodes.emplace_back();
        check(!lc1::scene::ModelDefinition::load_animation_durations(fixture.write(source, binary))
                   .contains("Move"),
              "motion must ignore animation channels outside the selected scene");
    }
}

void external_glb_textures()
{
    Fixture fixture;
    auto source = triangle();
    auto uv = source.accessors.front();
    uv.type = TINYGLTF_TYPE_VEC2;
    auto &primitive = source.meshes[0].primitives[0];
    primitive.attributes["TEXCOORD_0"] = static_cast<int>(source.accessors.size());
    source.accessors.push_back(uv);
    primitive.material = 0;
    source.materials.emplace_back().pbrMetallicRoughness.baseColorTexture.index = 0;
    source.textures.emplace_back().source = 0;
    auto &image = source.images.emplace_back();
    image.uri = "textures/cloth.png";
    auto const path = fixture.write(source, true);
    auto const model = lc1::scene::ModelDefinition::load_from_file(path);
    auto const &bindings = model.embedded_materials();
    auto const &material = bindings.materials.at(bindings.mesh_materials.at(0));
    auto const &texture = bindings.images.at(material.base_color.value());
    check(std::get<std::filesystem::path>(texture) == path.parent_path() / image.uri,
          "GLB material resolves its texture beside the model before GPU upload");
    check(lc1::scene::ModelDefinition::load_animation_durations(path).contains("Move"),
          "clip extraction does not require the external texture");
    for (auto uri : {"../outside.png", "/absolute.png", "https://example.org/image.png"}) {
        image.uri = uri;
        rejects([&] { lc1::scene::ModelDefinition::load_from_file(fixture.write(source, true)); });
    }
}

void compressed_glb()
{
    Fixture fixture;
    auto const path = fixture.write(triangle(), true);
    auto packed = path;
    packed += ".zst";
    std::ifstream input{path, std::ios::binary};
    std::string const bytes{std::istreambuf_iterator<char>{input}, {}};
    input.close();
    std::vector<char> encoded(ZSTD_compressBound(bytes.size()));
    auto const size = ZSTD_compress(encoded.data(), encoded.size(), bytes.data(), bytes.size(), 1);
    check(!ZSTD_isError(size), "compress GLB fixture");
    std::ofstream{packed, std::ios::binary}.write(encoded.data(), size);
    std::filesystem::remove(path);
    auto const model = lc1::scene::ModelDefinition::load_from_file(path);
    check(near(model.vertices(0)[1].position, {1, 0, 0}),
          "the saved GLB path resolves compressed geometry");
    check(lc1::scene::ModelDefinition::load_animation_durations(packed).at("Move") == 1,
          "the packed file can be read directly for animation metadata");
    std::filesystem::resize_file(packed, size - 1);
    rejects([&] { lc1::scene::ModelDefinition::load_from_file(path); });
    std::ofstream{packed} << "version https://git-lfs.github.com/spec/v1\n";
    rejects([&] { lc1::scene::ModelDefinition::load_from_file(packed); });
}

void geometry_variants()
{
    Fixture fixture;
    auto source = triangle();
    source.meshes[0].primitives[0].attributes.erase("NORMAL");
    source.meshes[0].primitives[0].indices = -1;
    source.meshes[0].primitives.push_back(source.meshes[0].primitives[0]);
    source.nodes[1].mesh = 0;
    source.nodes[0].matrix = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 4, 0, 0, 1};
    source.animations.clear();
    auto const model = lc1::scene::ModelDefinition::load_from_file(fixture.write(source));
    check(model.mesh_count() == 2 && model.definition().draw_count() == 4,
          "shared multi-primitive meshes");
    check(near(model.vertices(0)[0].normal, {0, 0, 1}), "generated normals");
    lc1::scene::ModelState instance{model.definition()};
    check(near(glm::vec3{instance.node_world_matrix(*model.definition().find_node("child"))[3]},
               {4, 3, 0}),
          "matrix node");
    source.scenes.clear();
    source.defaultScene = -1;
    check(lc1::scene::ModelDefinition::load_from_file(fixture.write(source))
                  .definition()
                  .draw_count() == 4,
          "root inference without scenes");
}

void attribute_encodings()
{
    Fixture fixture;
    for (auto const type :
         {TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE, TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT}) {
        auto source = triangle();
        auto &data = source.buffers[0].data;
        auto &view = source.bufferViews[1];
        view.byteOffset = data.size();
        int const size = type == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ? 1 : 4;
        view.byteLength = static_cast<std::size_t>(3 * size);
        for (auto index : {0U, 1U, 2U})
            append(data, index, size);
        source.accessors[2].componentType = type;
        tinygltf::BufferView colors;
        colors.buffer = 0;
        colors.byteOffset = data.size();
        colors.byteLength = 12;
        source.bufferViews.push_back(colors);
        for (int i = 0; i < 3; ++i)
            for (auto value : {255U, 128U, 0U, 255U})
                data.push_back(static_cast<unsigned char>(value));
        tinygltf::Accessor accessor;
        accessor.bufferView = 4;
        accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
        accessor.type = TINYGLTF_TYPE_VEC4;
        accessor.normalized = true;
        accessor.count = 3;
        source.accessors.push_back(accessor);
        source.meshes[0].primitives[0].attributes["COLOR_0"] = 5;
        auto const model =
            lc1::scene::ModelDefinition::load_from_file(fixture.write(source, false, false));
        check(model.indices(0)[2] == 2, "unsigned index encodings and external buffer");
        check(near(model.vertices(0)[0].color, {1, 128.0F / 255.0F, 0}),
              "normalized vertex colors");
    }
}

void skinning()
{
    Fixture fixture;
    auto source = triangle();
    auto add_attribute = [&](int component, int type, std::size_t count,
                             std::vector<unsigned char> bytes) {
        auto &data = source.buffers[0].data;
        while (data.size() % 4)
            data.push_back(0);
        tinygltf::BufferView view;
        view.buffer = 0;
        view.byteOffset = data.size();
        view.byteLength = bytes.size();
        source.bufferViews.push_back(view);
        data.insert(data.end(), bytes.begin(), bytes.end());
        tinygltf::Accessor accessor;
        accessor.bufferView = static_cast<int>(source.bufferViews.size() - 1);
        accessor.componentType = component;
        accessor.type = type;
        accessor.count = count;
        source.accessors.push_back(accessor);
        return static_cast<int>(source.accessors.size() - 1);
    };
    auto &attributes = source.meshes[0].primitives[0].attributes;
    attributes["JOINTS_0"] =
        add_attribute(TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE, TINYGLTF_TYPE_VEC4, 3,
                      {0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0});
    // Normalized integer weights exercise the import path used by compact assets.
    auto const weights = add_attribute(TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE, TINYGLTF_TYPE_VEC4, 3,
                                       {128, 127, 0, 0, 255, 0, 0, 0, 0, 255, 0, 0});
    source.accessors[weights].normalized = true;
    attributes["WEIGHTS_0"] = weights;
    tinygltf::Node joint;
    joint.name = "joint";
    joint.translation = {0, 5, 0};
    source.nodes.push_back(joint);
    source.nodes[1].children.push_back(2);
    source.nodes[0].skin = 0;
    tinygltf::Skin skin;
    skin.joints = {1, 2};
    std::vector<unsigned char> matrices;
    for (auto const &matrix : {glm::translate(glm::mat4{1}, glm::vec3{0, -3, 0}),
                               glm::translate(glm::mat4{1}, glm::vec3{0, -8, 0})})
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                append_float(matrices, matrix[c][r]);
    skin.inverseBindMatrices =
        add_attribute(TINYGLTF_COMPONENT_TYPE_FLOAT, TINYGLTF_TYPE_MAT4, 2, matrices);
    source.skins.push_back(skin);
    auto model = lc1::scene::ModelDefinition::load_from_file(fixture.write(source, true));
    check(model.skins().size() == 1, "import skin binding");
    lc1::scene::ModelState pose{model.definition()};
    auto const &binding = model.skins().front();
    auto const rest = pose.skin_vertices(binding);
    auto const joint_node = *model.definition().find_node("joint");
    auto transform = pose.local_transforms()[joint_node];
    transform.translation.x += 2;
    pose.set_local_transform(joint_node, transform);
    auto const deformed = pose.skin_vertices(binding);
    check(std::abs(deformed[0].position.x - rest[0].position.x - 254.0F / 255.0F) < 1e-5F,
          "blended joints apply inverse bind matrices");
    check(deformed[1].position == rest[1].position, "zero influence leaves vertex unchanged");
    check(std::abs(deformed[2].position.x - rest[2].position.x - 2) < 1e-5F,
          "full influence moves vertex");
    // Two primitives share the accessor, but the second only addresses the two endpoints.
    // Its unused vertex must not enlarge the bounds or enter skinning/BLAS input.
    auto sparse = source;
    auto &primitives = sparse.meshes[0].primitives;
    auto endpoints = primitives.front();
    auto &data = sparse.buffers.front().data;
    auto view = sparse.bufferViews[1];
    view.byteOffset = data.size();
    for (auto index : {2U, 0U, 2U})
        append(data, index, 2);
    auto accessor = sparse.accessors[2];
    accessor.bufferView = static_cast<int>(sparse.bufferViews.size());
    sparse.bufferViews.push_back(view);
    endpoints.indices = static_cast<int>(sparse.accessors.size());
    sparse.accessors.push_back(accessor);
    primitives.push_back(endpoints);
    auto split = lc1::scene::ModelDefinition::load_from_file(fixture.write(sparse, true));
    check(split.vertices(0).size() == 3 && split.vertices(1).size() == 2,
          "each primitive retains only its indexed vertices");
    lc1::scene::ModelState split_pose{split.definition()};
    split_pose.set_local_transform(*split.definition().find_node("joint"), transform);
    auto const &second = split.skins()[1];
    auto const endpoints_deformed = split_pose.skin_vertices(second);
    check(endpoints_deformed.size() == 2 && second.indices.size() == 3 &&
              endpoints_deformed[second.indices[0]] == deformed[2] &&
              endpoints_deformed[second.indices[1]] == deformed[0] &&
              second.indices[2] == second.indices[0] &&
              std::ranges::equal(second.indices, split.indices(1)),
          "triangle order, repeated indices and skin weights survive remapping");
    lc1::scene::ModelState other{model.definition()};
    check(other.skin_vertices(binding)[0].position == rest[0].position,
          "skin instances are independent");

    // Both scenes share the animated hierarchy and joints. Only the garment
    // (two primitives) and the skin beneath it (one primitive) are exclusive.
    auto layers = source;
    layers.meshes.emplace_back(source.meshes.front())
        .primitives.push_back(source.meshes.front().primitives.front());
    layers.meshes.push_back(source.meshes.front());
    auto &garment = layers.nodes.emplace_back(source.nodes.front());
    garment.name = "garment";
    garment.mesh = 1;
    auto &patch = layers.nodes.emplace_back(source.nodes.front());
    patch.name = "patch";
    patch.mesh = 2;
    layers.scenes[0].nodes = {1, 3};
    layers.scenes.emplace_back().nodes = {4, 1};
    auto const ordinary = lc1::scene::ModelDefinition::load_from_file(fixture.write(layers, true));
    check(!ordinary.definition().find_node("patch"),
          "an unrelated scene must not add nodes to the default hierarchy");
    layers.scenes[0].extras =
        tinygltf::Value{tinygltf::Value::Object{{"lc1_alternate_scene", tinygltf::Value{1}}}};
    auto const layered = lc1::scene::ModelDefinition::load_from_file(fixture.write(layers, true));
    lc1::scene::ModelState first{layered.definition()}, second_pose{layered.definition()};
    auto const shows = [](lc1::scene::ModelState const &state,
                          std::initializer_list<std::size_t> expected) {
        return std::ranges::is_permutation(state.mesh_placements(), expected, {},
                                           &lc1::scene::MeshPlacement::mesh);
    };
    first.play_animation(0, false, 0.5F);
    auto const animated = first.model_matrices();
    check(shows(first, {0, 1, 2}), "the default layer shows both garment primitives");
    first.use_alternate_layer = true;
    check(shows(first, {0, 3}) && shows(second_pose, {0, 1, 2}),
          "only the selected instance replaces the garment and keeps the shared mesh");
    check(first.model_matrices() == animated, "switching layers preserves the animated pose");
    auto const patch_skin = std::ranges::find_if(
        layered.skins(), [&](auto const &mesh) { return first.mesh_index(mesh.node) == 3; });
    first.set_local_transform(*layered.definition().find_node("joint"), transform);
    check(patch_skin != layered.skins().end(), "the alternate surface has a skin binding");
    auto const patch_world = first.node_world_matrix(patch_skin->node) *
                             glm::vec4{first.skin_vertices(*patch_skin)[2].position, 1};
    check(near(glm::vec3{patch_world}, {2, 1, 0}),
          "the alternate surface deforms with the shared joint");
    first.use_alternate_layer = false;
    check(shows(first, {0, 1, 2}), "switching back hides the patch and restores the garment");

    // Mesh placement is inverted out of the palette, including animation on that node.
    auto const mesh_node = binding.node;
    transform = pose.local_transforms()[mesh_node];
    transform.translation.z = 4;
    pose.set_local_transform(mesh_node, transform);
    auto const local = pose.skin_vertices(binding);
    auto const world = pose.node_world_matrix(mesh_node) * glm::vec4{local[2].position, 1};
    check(std::abs(world.z - deformed[2].position.z) < 1e-5F,
          "mesh placement is not applied twice");
    // Compare the optimized normal direction with the inverse-transpose definition,
    // including unequal joint scales, shear from blending, and reflected handedness.
    for (float reflection : {1.0F, -1.0F}) {
        lc1::scene::ModelState scaled{model.definition()};
        auto joint_transform = scaled.local_transforms()[joint_node];
        joint_transform.scale = {reflection * 1.7F, 0.6F, 2.3F};
        joint_transform.rotation = glm::angleAxis(0.7F, glm::normalize(glm::vec3{1, 2, 3}));
        scaled.set_local_transform(joint_node, joint_transform);
        auto test_mesh = binding;
        for (auto &vertex : test_mesh.vertices) {
            vertex.normal = glm::normalize(glm::vec3{1, 2, 3});
            vertex.tangent = {glm::normalize(glm::vec3{2, -1, 0}), 1};
        }
        // Exercise all four lanes as well as the imported one/two-joint weights.
        test_mesh.influences[0] = {{0, 1, 0, 1}, {0.1F, 0.2F, 0.3F, 0.4F}};
        auto const matrices = scaled.model_matrices();
        auto const result = scaled.skin_vertices(test_mesh, matrices);
        for (std::size_t i = 0; i < result.size(); ++i) {
            glm::mat4 blended{0};
            for (int j = 0; j < 4; ++j)
                blended += glm::inverse(matrices[binding.node]) *
                           matrices[binding.skin.joints[test_mesh.influences[i].joints[j]]] *
                           binding.skin.inverse_bind_matrices[test_mesh.influences[i].joints[j]] *
                           test_mesh.influences[i].weights[j];
            auto const expected_position =
                glm::vec3{blended * glm::vec4{test_mesh.vertices[i].position, 1}};
            check(glm::length(result[i].position - expected_position) < 1e-5F,
                  "skin positions match the full weighted matrix");
            auto const linear = glm::mat3{blended};
            auto const expected =
                glm::normalize(glm::transpose(glm::inverse(linear)) * test_mesh.vertices[i].normal);
            check(glm::length(result[i].normal - expected) < 1e-5F,
                  "scaled and reflected skin normals match inverse transpose");
            check(result[i].tangent.w == (glm::determinant(linear) < 0 ? -1.0F : 1.0F) &&
                      std::abs(glm::dot(result[i].normal, glm::vec3{result[i].tangent})) < 1e-5F,
                  "skinned tangents preserve handedness and orthogonality");
        }
    }
    auto invalid = source;
    invalid.skins[0].joints = {99, 2};
    rejects([&] { lc1::scene::ModelDefinition::load_from_file(fixture.write(invalid)); });
    invalid = source;
    invalid.skins[0].joints = {1};
    invalid.skins[0].inverseBindMatrices = -1;
    rejects([&] { lc1::scene::ModelDefinition::load_from_file(fixture.write(invalid)); });
    invalid = source;
    invalid.accessors[weights].count = 2;
    rejects([&] { lc1::scene::ModelDefinition::load_from_file(fixture.write(invalid)); });
}

void mesh_variants()
{
    Fixture fixture;
    auto source = triangle();
    auto &cut = source.meshes.emplace_back(source.meshes.front());
    cut.primitives.push_back(source.meshes.front().primitives.front());
    auto &node = source.nodes.emplace_back();
    node.name = "cut";
    node.mesh = 1;
    node.extras = tinygltf::Value{tinygltf::Value::Object{
        {"lc1_variants",
         tinygltf::Value{tinygltf::Value::Array{tinygltf::Value{std::string{"cut"}},
                                                tinygltf::Value{std::string{"falling"}}}}}}};
    source.scenes.front().nodes.push_back(2);
    auto &stump = source.nodes.emplace_back();
    stump.mesh = 0;
    stump.extras = tinygltf::Value{tinygltf::Value::Object{
        {"lc1_variants",
         tinygltf::Value{tinygltf::Value::Array{tinygltf::Value{std::string{"stump"}}}}}}};
    source.scenes.front().nodes.push_back(3);
    auto const model = lc1::scene::ModelDefinition::load_from_file(fixture.write(source, true));
    lc1::scene::ModelState a{model.definition()}, b{model.definition()};
    a.play_animation(0, false, .5F);
    auto const matrices = a.model_matrices();
    a.select_mesh_variant("cut");
    b.select_mesh_variant("stump");
    check(a.mesh_placements().size() == 3 && b.mesh_placements().size() == 2,
          "instances independently select all primitives and retain shared nodes");
    a.select_mesh_variant("falling");
    check(a.model_matrices() == matrices && a.mesh_placements().size() == 3,
          "a mesh shared across variants retains its animated pose");
    rejects([&] { a.select_mesh_variant("missing"); });
    check(a.mesh_placements().size() == 3, "invalid selection preserves the current variant");
}

void invalid_files()
{
    Fixture fixture;
    auto invalid = [&](auto change) {
        auto source = triangle();
        change(source);
        rejects([&] { lc1::scene::ModelDefinition::load_from_file(fixture.write(source)); });
    };
    invalid([](auto &s) {
        s.nodes[0].extras =
            tinygltf::Value{tinygltf::Value::Object{{"lc1_variants", tinygltf::Value{1}}}};
    });
    invalid([](auto &s) { s.bufferViews[0].byteLength = 8; });
    invalid([](auto &s) { s.accessors[0].count = std::numeric_limits<std::size_t>::max(); });
    invalid([](auto &s) { s.buffers[0].data[76] = 9; });
    invalid([](auto &s) { s.nodes[0].children = {1}; });
    invalid([](auto &s) { s.scenes[0].nodes = {1, 0}; });
    invalid([](auto &s) { s.nodes[1].children = {99}; });
    invalid([](auto &s) { s.skins.emplace_back(); });
    invalid([](auto &s) { s.animations[0].samplers[0].interpolation = "CUBICSPLINE"; });
    invalid([](auto &s) { s.animations[0].channels[0].target_path = "weights"; });
    invalid([](auto &s) { s.meshes[0].primitives[0].mode = TINYGLTF_MODE_LINE; });
    invalid([](auto &s) { s.meshes[0].primitives[0].attributes["JOINTS_0"] = 0; });
    invalid([](auto &s) { s.extensionsRequired = {"KHR_draco_mesh_compression"}; });
    invalid([](auto &s) { s.nodes[0].matrix = {1, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; });
    rejects([&] { lc1::scene::ModelDefinition::load_from_file("missing-model.glb"); });
    rejects([&] { lc1::scene::ModelDefinition::load_from_file("unsupported.fbx"); });
}
} // namespace tests

int main(int argc, char **argv)
{
    if (argc != 2 || std::string_view{argv[1]}.starts_with("--"))
        return tests::run(tests::cases, argc, argv);
    if (tests::run(tests::cases, 1, argv) != EXIT_SUCCESS)
        return EXIT_FAILURE;
    return tests::run_case("external_asset", [&] {
        using tests::check;
        auto const model = lc1::scene::ModelDefinition::load_from_file(argv[1]);
        check(!model.skins().empty(), "asset has a skin");
        lc1::scene::ModelState pose{model.definition()};
        for (std::size_t clip = 0; clip < model.definition().animations().size(); ++clip) {
            pose.play_animation(clip, false);
            for (int step = 0; step < 31; ++step) {
                for (auto const &skin : model.skins()) {
                    auto const vertices = pose.skin_vertices(skin);
                    for (auto const &vertex : vertices)
                        check(std::isfinite(glm::length(vertex.position)) &&
                                  std::isfinite(glm::length(vertex.normal)),
                              "asset skinning stays finite");
                }
                pose.update_animation(model.definition().animations()[clip].duration() / 30.0F);
            }
        }
    });
}
