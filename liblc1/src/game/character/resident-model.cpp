#include "lc1/error.hpp"
#include "lc1/game/character/character-model.hpp"

#include <algorithm>
#include <glm/gtx/quaternion.hpp>

namespace lc1 {
scene::ModelDefinition::Source make_resident_model(std::string_view role)
{
    using V = glm::vec3;
    enum class Hat { Cap, Hood, Straw, Bun, Turban, Bare, Helmet };

    struct Outfit {
        std::string_view name;
        V cloth, trim, hair, skin;
        Hat hat;
        bool robe, beard, pack;
    };

    constexpr V chestnut{0.13F, 0.047F, 0.022F}, ash{0.47F, 0.42F, 0.35F},
        black{0.034F, 0.02F, 0.017F};
    constexpr V tan{0.63F, 0.31F, 0.155F}, brown{0.37F, 0.158F, 0.08F}, pale{0.81F, 0.46F, 0.29F};
    constexpr V leather{0.16F, 0.066F, 0.031F}, linen{0.82F, 0.72F, 0.49F},
        brass{0.76F, 0.42F, 0.08F};
    constexpr V indigo{0.06F, 0.12F, 0.32F}, rust{0.46F, 0.09F, 0.046F}, pine{0.05F, 0.21F, 0.13F};
    constexpr Outfit styles[]{
        {"merchant", rust, brass, black, tan, Hat::Turban, true, true, false},
        {"dyer", {0.31F, 0.075F, 0.25F}, linen, black, brown, Hat::Bun, true, false, false},
        {"porter", {0.48F, 0.27F, 0.09F}, leather, chestnut, tan, Hat::Cap, false, false, true},
        {"baker", indigo, linen, chestnut, pale, Hat::Cap, true, false, false},
        {"hunter", pine, leather, chestnut, brown, Hat::Hood, false, false, true},
        {"herbalist", {0.11F, 0.36F, 0.28F}, linen, black, tan, Hat::Bun, true, false, true},
        {"farmer", {0.29F, 0.31F, 0.11F}, linen, ash, tan, Hat::Straw, false, true, false},
        {"scribe", indigo, brass, black, pale, Hat::Cap, true, false, false},
        {"elder", {0.21F, 0.13F, 0.12F}, linen, ash, brown, Hat::Bare, true, true, false},
        {"sailor", {0.09F, 0.29F, 0.40F}, rust, black, tan, Hat::Turban, false, false, false},
        {"miner", {0.28F, 0.22F, 0.19F}, brass, black, brown, Hat::Helmet, false, true, true},
        {"shepherd", linen, rust, chestnut, pale, Hat::Hood, false, false, false},
        {"smith", {0.20F, 0.22F, 0.25F}, leather, chestnut, tan, Hat::Bare, false, true, false},
        {"courier", {0.60F, 0.25F, 0.045F}, indigo, black, pale, Hat::Cap, false, false, true}};
    std::vector<scene::Mesh> meshes;
    std::vector<scene::ModelNode> nodes;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    // Each pair of elliptical rings forms one tailored section in bone space.
    auto section = [&](V center, V radii, float taper, V color) {
        constexpr int sides = 12;
        for (int i = 0; i < sides; ++i) {
            auto const base = static_cast<std::uint32_t>(vertices.size());
            for (int j : {i, i + 1}) {
                float const a = glm::two_pi<float>() * (j % sides) / sides;
                V const radial{std::cos(a) * radii.x, 0, std::sin(a) * radii.z};
                auto const normal = glm::normalize(
                    V{std::cos(a) / radii.x, (1 - taper) / (2 * radii.y), std::sin(a) / radii.z});
                for (float y : {-1.F, 1.F})
                    vertices.push_back(
                        {.position = center + radial * (y < 0 ? 1.F : taper) + V{0, y * radii.y, 0},
                         .normal = normal,
                         .color = color,
                         .uv = {0.5F, 0.5F}});
            }
            for (auto k : {0U, 1U, 2U, 2U, 1U, 3U})
                indices.push_back(base + k);
        }
    };
    auto oval = [&](V center, V radius, V color) {
        if (role == "horse") {
            for (int i = 0; i < 8; ++i) {
                auto const a = glm::pi<float>() * (float(i) / 8.F - .5F);
                auto const b = a + glm::pi<float>() / 8;
                float const bottom = std::max(.01F, std::cos(a)), top = std::max(.01F, std::cos(b));
                section(center + V{0, radius.y * (std::sin(a) + std::sin(b)) * .5F, 0},
                        {radius.x * bottom, radius.y * (std::sin(b) - std::sin(a)) * .5F,
                         radius.z * bottom},
                        top / bottom, color);
            }
            return;
        }
        section(center - V{0, radius.y * 0.5F, 0},
                {radius.x * 0.01F, radius.y * 0.5F, radius.z * 0.01F}, 100.F, color);
        section(center + V{0, radius.y * 0.5F, 0}, {radius.x, radius.y * 0.5F, radius.z}, 0.01F,
                color);
    };
    auto part = [&](std::string name, V offset, std::optional<std::size_t> parent) {
        auto const id = nodes.size();
        nodes.push_back({.name = std::move(name),
                         .parent_index = parent,
                         .transform = {.translation = offset},
                         .mesh_index = meshes.size()});
        meshes.emplace_back(std::move(vertices), std::move(indices));
        vertices.clear();
        indices.clear();
        return id;
    };
    if (role == "horse") {
        // The saddle lies above the origin. Forward is local -Z.
        oval({0, 1.09F, 0}, {.34F, .38F, .99F}, chestnut);
        for (float side : {-1.F, 1.F}) {
            oval({0, 1.07F, .53F * side}, {.35F, .39F, .42F}, chestnut);
            oval({.12F * side, 2.03F, -.98F}, {.05F, .155F, .055F}, chestnut);
            oval({.158F * side, 1.84F, -1.08F}, {.033F, .035F, .036F}, black);
        }
        oval({0, 1.4F, -.72F}, {.25F, .5F, .32F}, chestnut);
        oval({0, 1.66F, -.88F}, {.2F, .33F, .28F}, chestnut);
        oval({0, 1.82F, -1.06F}, {.18F, .22F, .32F}, chestnut);
        oval({0, 1.67F, -1.29F}, {.145F, .15F, .22F}, brown);
        oval({0, 1.64F, -1.43F}, {.14F, .11F, .115F}, black);
        for (int i = 0; i < 7; ++i) {
            float t = float(i) / 6;
            oval({0, 1.44F + .47F * t, -.5F - .39F * t}, {.088F, .14F, .12F}, black);
            oval({0, 1.21F - .73F * t, .88F + .23F * t}, {.079F, .23F, .11F}, black);
        }
        oval({0, 1.36F, 0}, {.38F, .15F, .46F}, leather);
        oval({0, 1.44F, .26F}, {.33F, .12F, .15F}, brown);
        auto trunk = part("Horse", {}, {});
        scene::AnimationClip trot{.name = "Trot", .channels = {}};
        for (float side : {-1.F, 1.F})
            for (float end : {-1.F, 1.F}) {
                oval({0, -.13F, 0}, {.133F, .34F, .16F}, chestnut);
                section({0, -.62F, 0}, {.059F, .29F, .066F}, 1.5F, brown);
                oval({0, -.53F, 0}, {.086F, .093F, .09F}, chestnut);
                section({0, -.94F, -.022F}, {.09F, .06F, .118F}, .8F, black);
                auto leg =
                    part(std::string{side < 0 ? "Left" : "Right"} + (end < 0 ? "Fore" : "Hind"),
                         {side * .205F, 1, end * .57F}, trunk);
                auto rotation = glm::angleAxis(side * end * .39F, V{1, 0, 0});
                trot.channels.push_back(
                    {.node = leg,
                     .path = scene::AnimationChannel::Path::Rotation,
                     .times = {0, .5F, 1},
                     .values = std::vector{rotation, glm::inverse(rotation), rotation}});
            }
        return {std::move(meshes), std::move(nodes), {std::move(trot)}};
    }
    auto const it = std::ranges::find(styles, role, &Outfit::name);
    if (it == std::end(styles))
        throw Error("unknown resident outfit {}", role);
    auto const &o = *it;
    float const hem = o.robe ? -0.56F : -0.18F;
    section({0, hem * 0.5F + 0.07F, 0},
            {o.robe ? 0.30F : 0.23F, (0.14F - hem) * 0.5F, o.robe ? 0.235F : 0.17F},
            o.robe ? 0.56F : 0.76F, o.cloth);
    section({0, hem + 0.023F, 0}, {o.robe ? 0.30F : 0.23F, 0.025F, o.robe ? 0.237F : 0.173F}, 0.98F,
            o.trim);
    section({0, 0.32F, 0}, {0.175F, 0.19F, 0.134F}, 1.25F, o.cloth);
    section({0, 0.56F, 0}, {0.22F, 0.05F, 0.17F}, 0.42F, o.cloth);
    section({0, 0.13F, 0}, {0.19F, 0.042F, 0.15F}, 1, leather);
    oval({0, 0.13F, -0.15F}, {0.049F, 0.043F, 0.021F}, brass);
    section({0, 0.558F, 0}, {0.178F, 0.054F, 0.154F}, 0.62F, o.trim);
    section({0, 0.625F, 0}, {0.084F, 0.06F, 0.085F}, 1, o.skin);
    if (role == "baker" || role == "smith")
        section({0, 0.095F, -0.146F}, {0.155F, 0.35F, 0.052F}, 0.75F, o.trim);
    if (o.pack) {
        section({0, 0.31F, 0.213F}, {0.183F, 0.213F, 0.114F}, 1.18F, leather);
        oval({0, 0.526F, 0.213F}, {0.217F, 0.073F, 0.141F}, linen);
        for (float y : {0.21F, 0.42F})
            section({0, y, 0.213F}, {0.21F, 0.018F, 0.139F}, 1, brass);
    }
    auto const torso = part("Torso", {0, 0.91F, 0}, {});
    section({0, 0.01F, 0}, {0.098F, 0.116F, 0.107F}, 1.22F, o.skin);
    oval({0, -0.10F, 0}, {0.10F, 0.048F, 0.108F}, o.skin);
    oval({0, -0.013F, -0.115F}, {0.024F, 0.046F, 0.035F}, o.skin);
    for (float side : {-1.F, 1.F}) {
        oval({side * 0.048F, 0.022F, -0.103F}, {0.016F, 0.013F, 0.012F}, black);
        oval({side * 0.05F, 0.049F, -0.105F}, {0.032F, 0.009F, 0.011F}, o.hair);
        oval({side * 0.109F, 0, 0.015F}, {0.028F, 0.052F, 0.028F}, o.skin);
    }
    oval({0, -0.066F, -0.112F}, {0.033F, 0.009F, 0.009F}, chestnut);
    section({0, 0.106F, 0}, {0.128F, 0.04F, 0.132F}, 0.94F, o.hair);
    oval({0, 0.146F, 0}, {0.122F, 0.056F, 0.124F}, o.hair);
    if (o.beard)
        section({0, -0.116F, -0.068F}, {0.03F, 0.095F, 0.04F}, 3.F, o.hair);
    if (o.hat == Hat::Straw) {
        section({0, 0.165F, 0}, {0.325F, 0.071F, 0.316F}, 0.24F, brass);
        section({0, 0.102F, 0}, {0.319F, 0.009F, 0.313F}, 0.01F, linen);
    }
    else if (o.hat == Hat::Hood || o.hat == Hat::Bun) {
        auto const color = o.hat == Hat::Bun ? o.hair : o.cloth;
        section({0, 0, 0.064F}, {0.172F, 0.163F, 0.129F}, 0.83F, color);
        oval({0, 0.149F, 0.028F}, {0.16F, 0.09F, 0.17F}, color);
        if (o.hat == Hat::Bun)
            oval({0, 0.209F, 0.128F}, {0.089F, 0.108F, 0.097F}, o.hair);
    }
    else if (o.hat != Hat::Bare) {
        auto const fabric = o.hat == Hat::Helmet ? V{0.31F, 0.34F, 0.37F} : o.trim;
        float const r = o.hat == Hat::Turban ? 0.192F : 0.145F;
        section({0, 0.139F, 0}, {r, 0.052F, r}, 0.95F, fabric);
        oval({0, 0.184F, 0}, {r, 0.068F, r}, fabric);
        section({0, 0.103F, 0}, {r + 0.009F, 0.016F, r + 0.009F}, 1, o.cloth);
    }
    auto const head = part("Head", {0, 0.74F, 0}, torso);
    nodes.push_back(
        {.name = "Eyes", .parent_index = head, .transform = {.translation = {0, 0.022F, -0.126F}}});
    scene::AnimationClip walk{.name = "Walk", .channels = {}};
    auto const pitch = [](float a) { return glm::angleAxis(a, V{1, 0, 0}); };
    scene::AnimationClip work{.name = "Work",
                              .channels = {{.node = torso,
                                            .path = scene::AnimationChannel::Path::Rotation,
                                            .times = {0, 0.45F},
                                            .values = std::vector{pitch(0), pitch(-0.84F)}}}};
    std::size_t right_arm = 0;
    for (float side : {-1.F, 1.F}) {
        section({0, -0.17F, 0}, {0.073F, 0.21F, 0.077F}, 1.27F, o.cloth);
        oval({0, 0.044F, 0}, {0.095F, 0.081F, 0.10F}, o.cloth);
        section({0, -0.46F, 0}, {0.053F, 0.12F, 0.055F}, 1.54F, o.trim);
        oval({0, -0.606F, 0}, {0.064F, 0.10F, 0.068F}, o.skin);
        auto const arm = part(side > 0 ? "RightArm" : "LeftArm", {0.228F * side, 0.469F, 0}, torso);
        if (side > 0) {
            right_arm = arm;
            nodes.push_back({.name = "RightHandGrip",
                             .parent_index = arm,
                             .transform = {.translation = {0, -0.61F, 0}}});
        }
        section({0, -0.28F, 0}, {0.078F, 0.285F, 0.088F}, 1.29F, black);
        section({0, -0.65F, 0}, {0.079F, 0.193F, 0.087F}, 1.2F, leather);
        section({0, -0.83F, -0.055F}, {0.091F, 0.08F, 0.161F}, 0.87F, leather);
        auto const leg = part(side > 0 ? "RightLeg" : "LeftLeg", {0.103F * side, 0.91F, 0}, {});
        for (auto node : {arm, leg}) {
            float const a = side * (node == arm ? -0.49F : 0.39F);
            walk.channels.push_back({.node = node,
                                     .path = scene::AnimationChannel::Path::Rotation,
                                     .times = {0, 0.5F, 1},
                                     .values = std::vector{pitch(a), pitch(-a), pitch(a)}});
        }
        work.channels.push_back({.node = arm,
                                 .path = scene::AnimationChannel::Path::Rotation,
                                 .times = {0, 0.45F},
                                 .values = std::vector{pitch(0), pitch(1.15F)}});
    }
    scene::AnimationClip idle{
        .name = "Idle",
        .channels = {{.node = head,
                      .path = scene::AnimationChannel::Path::Rotation,
                      .times = {0, 2, 4},
                      .values = std::vector{pitch(-0.07F), pitch(0.04F), pitch(-0.07F)}}}};
    scene::AnimationClip greet{
        .name = "Greet",
        .channels = {{.node = right_arm,
                      .path = scene::AnimationChannel::Path::Rotation,
                      .times = {0, 0.38F, 1.35F, 1.8F},
                      .values = std::vector{pitch(0), pitch(1.31F), pitch(1.12F), pitch(0)}}}};
    return {std::move(meshes),
            std::move(nodes),
            {std::move(idle), std::move(walk), std::move(work), std::move(greet)}};
}
} // namespace lc1
