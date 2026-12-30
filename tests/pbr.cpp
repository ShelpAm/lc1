#include "pbr/tests.hpp"
#include "render-device.hpp"
#include "support/runner.hpp"

#include "lc1/platform/window.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/presentation/surface.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace tests::pbr {
namespace {
constexpr auto samples = std::array{vk::SampleCountFlagBits::e1, vk::SampleCountFlagBits::e4};

void materials(lc1::Device const &device)
{
    mutable_material_tests(device);
    for (auto count : samples)
        material_tests(device, count);
    for (auto count : samples)
        normal_map_tests(device, count);
}

void particles(lc1::Device const &device)
{
    for (auto count : samples)
        particle_render_test(device, count);
}

void fog(lc1::Device const &device)
{
    for (auto count : samples) {
        fog_test(device, count);
        particle_render_test(device, count);
    }
}

void torch(lc1::Device const &device)
{
    particles(device);
    torch_test(device);
}

void default_suite(lc1::Device const &device)
{
    particles(device);
    for (auto count : samples)
        fog_test(device, count);
    ddgi_tests(device);
    materials(device);
    world_text_test(device);
    model_animation_test(device);
    showcase_test(device);
}

struct Group {
    std::string_view option;
    void (*run)(lc1::Device const &);
};

constexpr Group groups[]{
    {"--clusters", cluster_test},
    {"--materials", materials},
    {"--campfire", campfire_test},
    {"--construction", construction_test},
    {"--city-wall", city_wall_test},
    {"--shovel", shovel_test},
    {"--trees", tree_test},
    {"--model-animation", model_animation_test},
    {"--player-models", player_models_test},
    {"--showcase", showcase_test},
    {"--torch", torch},
    {"--particles", particles},
    {"--first-person", first_person_test},
    {"--village", village_test},
    {"--shop-signs", shop_signs_test},
    {"--world-text", world_text_test},
    {"--horizon", horizon_test},
    {"--fog", fog},
    {"--ddgi", ddgi_tests},
};
} // namespace
} // namespace tests::pbr

int main(int argc, char **argv)
{
    using namespace tests::pbr;
    auto const option = argc > 1 ? std::string_view{argv[1]} : std::string_view{};
    auto const group = std::ranges::find(groups, option, &Group::option);
    if (argc > 2 || (argc == 2 && group == std::end(groups) && option != "--inventory")) {
        std::cerr << "usage: lc1_pbr_tests [--inventory";
        for (auto const &entry : groups)
            std::cerr << '|' << entry.option;
        std::cerr << "]\n";
        return EXIT_FAILURE;
    }

    return tests::run_case(argc == 1 ? "PBR" : option, [&] {
        lc1::VulkanLoader loader;
        lc1::Window window{64, 64, "PBR GPU tests"};
        glfwHideWindow(window.handle());
        auto extensions = window.required_instance_extensions();
        extensions.push_back(vk::EXTDebugUtilsExtensionName);
        auto const *timing = std::getenv("LC1_FIRE_BENCHMARK");
        bool const benchmark = option == "--campfire" && timing && std::string_view{timing} == "1";
        auto const *validation = std::getenv("LC1_VALIDATION");
        std::vector<char const *> layers{"VK_LAYER_KHRONOS_validation"};
        if (benchmark && validation && std::string_view{validation} == "0") {
            layers.clear();
            std::cout << "Campfire benchmark: Vulkan validation disabled\n";
        }
        lc1::Instance instance{loader, std::move(extensions), std::move(layers)};
        instance.setup_debug_messenger();
        lc1::Surface surface{instance, window};
        auto device = lc1::test::make_render_device(instance, *surface.raii());
        if (argc == 1)
            default_suite(device);
        else if (benchmark)
            campfire_benchmark(device);
        else if (option == "--inventory")
            inventory_preview_test(device, loader, instance, window);
        else
            group->run(device);
        device.wait_idle();
    });
}
