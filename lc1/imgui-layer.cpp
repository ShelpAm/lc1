#include "imgui-layer.hpp"
#include "lc1/error.hpp"
#include "lc1/platform/window.hpp"
#include "lc1/vk/core/device.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/resources/command-buffer.hpp"
#include <bit>
#include <imgui.h>
#include <imgui_freetype.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

namespace lc1::app {
namespace {
// The imgui Vulkan backend is compiled with IMGUI_IMPL_VULKAN_NO_PROTOTYPES (see
// third-party/ImGuiBackends.cmake): every vk* it calls goes through a function-pointer
// table it asks us to fill in. Fill it from the same dlopened loader the raii
// dispatchers come from -- the loader's trampolines answer for device-level
// commands too, so one instance-level lookup covers the backend's whole map.
struct ImGuiVulkanFunctions {
    PFN_vkGetInstanceProcAddr get_instance_proc_addr;
    VkInstance instance;
};

PFN_vkVoidFunction load_imgui_vulkan_function(char const *name, void *user_data)
{
    auto const *functions = static_cast<ImGuiVulkanFunctions *>(user_data);
    return functions->get_instance_proc_addr(functions->instance, name);
}

} // namespace

ImGuiLayer::ImGuiLayer(Window const &window, VulkanLoader const &loader, Instance const &instance,
                       Device const &device, std::filesystem::path const &asset_root)
    : loader_(&loader), instance_(&instance), device_(&device),
      context_(nullptr, &ImGui::DestroyContext)
{
    IMGUI_CHECKVERSION();
    context_.reset(ImGui::CreateContext());
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->SetFontLoader(ImGuiFreeType::GetFontLoader());
    auto const font_path = (asset_root / "fonts/SourceHanSansCN-Regular.otf").string();
    // ImGui 1.92 loads glyphs on demand, including Chinese characters from save data.
    if (io.Fonts->AddFontFromFileTTF(font_path.c_str(), 13.0F) == nullptr) {
        throw Error("cannot load ImGui font {}", font_path);
    }
    // The game owns the keyboard; ImGui takes it only while one of its widgets is active
    // (WantCaptureKeyboard). Keyboard navigation is off for two reasons: it consumes the
    // arrows and Space the character uses, and a merely focused window -- the always-open
    // debug panel included -- then reports WantCaptureKeyboard on every frame, which the
    // session reads as "the game gets no keys". Gamepad navigation cannot capture the
    // keyboard and stays available; ConfigNavCaptureKeyboard stays false so re-enabling
    // keyboard navigation later cannot mute gameplay again by focus alone.
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigNavCaptureKeyboard = false;
    if (!ImGui_ImplGlfw_InitForVulkan(window.handle(), true)) {
        throw Error("the imgui GLFW backend could not initialize");
    }
}

ImGuiLayer::~ImGuiLayer()
{
    // Initialization may never run (for example, while the window is minimized).
    // Check backend ownership too, so a partially failed Init is cleaned up.
    if (ImGui::GetIO().BackendRendererUserData)
        ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
}

bool ImGuiLayer::prepare_swapchain(vk::Format format, std::uint32_t min_image_count,
                                   std::uint32_t image_count)
{
    if (min_image_count < 2)
        throw Error("the imgui Vulkan backend requires at least two swapchain images");
    // SetMinImageCount does not update the backend's actual ImageCount.
    if (image_count_ != 0 && image_count_ == image_count) {
        ImGui_ImplVulkan_SetMinImageCount(min_image_count);
        return false;
    }
    if (image_count_ != 0) {
        ImGui_ImplVulkan_Shutdown();
        image_count_ = 0;
    }
    auto const ui_format = static_cast<VkFormat>(format);
    ImGuiVulkanFunctions imgui_functions{
        .get_instance_proc_addr = loader_->raii().getDispatcher()->vkGetInstanceProcAddr,
        .instance = instance_->handle(),
    };
    if (!ImGui_ImplVulkan_LoadFunctions(vk::ApiVersion14, &load_imgui_vulkan_function,
                                        &imgui_functions))
        throw Error("the imgui Vulkan backend could not load a required Vulkan function");
    ImGui_ImplVulkan_InitInfo init_info{};
    init_info.ApiVersion = vk::ApiVersion14;
    init_info.Instance = instance_->handle();
    init_info.PhysicalDevice = *device_->raii_physical();
    init_info.Device = *device_->raii();
    init_info.QueueFamily = device_->queue_family();
    init_info.Queue = *device_->raii_queue();
    // Leave DescriptorPool null: the backend owns the automatically created pool.
    init_info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
    init_info.MinImageCount = min_image_count;
    init_info.ImageCount = static_cast<std::uint32_t>(image_count);
    init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    auto &rendering = init_info.PipelineInfoMain.PipelineRenderingCreateInfo;
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &ui_format;
    init_info.UseDynamicRendering = true;
    init_info.CheckVkResultFn = [](VkResult result) {
        if (result < 0)
            throw Error("imgui Vulkan operation failed: {}", static_cast<int>(result));
    };
    if (!ImGui_ImplVulkan_Init(&init_info))
        throw Error("the imgui Vulkan backend could not initialize");

    image_count_ = static_cast<std::uint32_t>(image_count);
    return true;
}

std::uint64_t ImGuiLayer::register_texture(vk::ImageView image)
{
    // ImGui stores an opaque Vulkan descriptor handle in its 64-bit texture identifier.
    return std::bit_cast<std::uint64_t>(
        ImGui_ImplVulkan_AddTexture(image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
}

void ImGuiLayer::begin_frame()
{
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void ImGuiLayer::end_frame()
{
    ImGui::Render();
}

void ImGuiLayer::add_pass(RenderGraph &graph, RenderTarget const &target)
{
    graph.add_in_place_pass(
        "ImGui overlay", {"output.ui_text"}, "output.ui_text", "output.ui",
        [target](CommandBuffer &commands) {
            // Make the UI text's writes visible to this attachment load and blending.
            vk::MemoryBarrier2 const barrier{
                .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead |
                                 vk::AccessFlagBits2::eColorAttachmentWrite,
            };
            commands.raii().pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(barrier));
            draw(commands, target, vk::AttachmentLoadOp::eLoad);
        });
}

void ImGuiLayer::draw(CommandBuffer &commands, RenderTarget const &target,
                      vk::AttachmentLoadOp load)
{
    vk::RenderingAttachmentInfo const color{
        .imageView = **target.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = load,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = vk::ClearColorValue{std::array{.009F, .014F, .023F, 1.F}},
    };
    vk::RenderingInfo rendering{
        .renderArea = {.offset = {.x = 0, .y = 0}, .extent = target.extent},
        .layerCount = 1,
    };
    rendering.setColorAttachments(color);
    commands.raii().beginRendering(rendering);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), *commands.raii());
    commands.raii().endRendering();
}
} // namespace lc1::app
