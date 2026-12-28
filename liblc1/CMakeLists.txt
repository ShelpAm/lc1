# CPU data shared by the simulation and the rendering engine. Terrain maps use stb.
add_library(lc1_core STATIC
    src/error.cpp
    src/platform/input.cpp
    src/image.cpp
    src/stb-image.cpp
    src/scene/animation.cpp
    src/scene/model-definition.cpp
    src/scene/model-node.cpp
    src/scene/transform.cpp
    src/stop-watch.cpp
    src/scene/pbr-material.cpp
)
target_include_directories(lc1_core PUBLIC include PRIVATE src)
if(LC1_REFLECTCPP_INCLUDE_DIR)
    target_include_directories(lc1_core SYSTEM PUBLIC "${LC1_REFLECTCPP_INCLUDE_DIR}")
endif()
target_link_libraries(lc1_core PUBLIC glm::glm spdlog::spdlog stb::stb reflectcpp::reflectcpp)
target_compile_definitions(lc1_core PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_ENABLE_EXPERIMENTAL)
lc1_enable_warnings(lc1_core)

# Shared world types, rules, serialization and wire protocol.
add_library(lc1_world STATIC
    src/game/actions.cpp
    src/game/character/model-config.cpp
    src/game/character/character-pose.cpp
    src/game/character/character.cpp
    src/game/character/animation-motion.cpp
    src/game/character/character-level.cpp
    src/game/character/health.cpp
    src/game/character/condition.cpp
    src/game/character/loadout.cpp
    src/game/character/archery.cpp
    src/game/character/melee-attack.cpp
    src/game/physics/character-motion.cpp
    src/game/physics/world-collision.cpp
    src/game/character/bag.cpp
    src/game/character/equipment.cpp
    src/game/character/weapon.cpp
    src/game/character/character-controller.cpp
    src/game/character/ai-character-controller.cpp
    src/game/ai/combat.cpp
    src/game/ai/melee.cpp
    src/game/ai/archery.cpp
    src/game/world/perception.cpp
    src/game/character/idle-ai-character-controller.cpp
    src/game/character/patrol-ai-character-controller.cpp
    src/game/character/scripted-ai-character-controller.cpp
    src/game/debug/demo-ai-character-controller.cpp
    src/game/player/player-character-controller.cpp
    src/game/terrain/terrain.cpp
    src/game/terrain/hydrology.cpp
    src/game/terrain/surface.cpp
    src/game/continent/continent.cpp
    src/game/continent/prototype.cpp
    src/game/continent/present.cpp
    src/game/continent/patrol-house.cpp
    src/game/continent/layout.cpp
    src/game/continent/mill-walk.cpp
    src/game/party/party.cpp
    src/game/party/formation.cpp
    src/game/world/formations.cpp
    src/game/world/archery.cpp
    src/game/world/melee.cpp
    src/game/party/faction.cpp
    src/game/resources/crafting.cpp
    src/game/resources/recipe.cpp
    src/game/resources/resource.cpp
    src/game/dialog/dialog.cpp
    src/game/world/southfield.cpp
    src/game/world/world-save.cpp
    src/game/world/world-snapshot.cpp
    src/game/world/tree.cpp
    src/game/world/construction.cpp
    src/game/world/defense.cpp
    src/game/world/game-world.cpp
    src/game/world/marches.cpp
    src/game/world/relations.cpp
    src/game/world/campaign.cpp
    src/game/world/caravan.cpp
    src/game/world/economy.cpp
    src/game/world/horse.cpp
    src/game/world/interactable.cpp
    src/game/session/network.cpp
    src/game/session/protocol.cpp
    src/game/session/simulation-settings.cpp
    src/game/session/save.cpp
    src/game/debug/population-demo.cpp
    src/game/debug/world-setup.cpp
)
target_link_libraries(lc1_world PUBLIC lc1_core Threads::Threads PRIVATE asio::asio zstd::libzstd)
lc1_enable_warnings(lc1_world)

add_library(lc1_server STATIC
    src/game/session/game-simulation.cpp
    src/game/session/game-server.cpp
)
target_link_libraries(lc1_server PUBLIC lc1_world PRIVATE asio::asio)
lc1_enable_warnings(lc1_server)

if(LC1_SERVER_ONLY)
    return()
endif()

# lc1_engine: the reusable library. Public headers live under include/lc1/
# and are included as "lc1/..."; src/ holds sources and private headers
# (e.g. vk/render/vertex-input.hpp) that the app cannot see.
add_library(lc1_engine STATIC
    src/platform/window.cpp
    src/vertex.cpp
    src/tangent-space.cpp
    src/cloud-noise.cpp

    # Scene data, model loading and per-instance poses.
    src/scene/camera.cpp
    src/scene/gpu-model.cpp
    src/scene/lights/directional-light.cpp
    src/scene/lights/point-light.cpp
    src/scene/lights/sphere-light.cpp
    src/scene/lights/spot-light.cpp
    src/scene/mesh.cpp
    src/scene/model-state.cpp
    src/scene/model.cpp
    src/scene/model-source.cpp
    src/scene/model-source-gltf.cpp
    src/scene/object.cpp
    src/scene/scene.cpp

    # Text rasterization and layout; FreeType only, no Vulkan.
    src/text/glyph-atlas.cpp
    src/text/text-layout.cpp
    src/text/utf8.cpp

    # Audio
    src/audio/audio.cpp

    # Vulkan setup and dispatch.
    src/vk/core/common.cpp
    src/vk/core/device.cpp
    src/vk/core/instance.cpp
    src/vk/core/loader.cpp
    src/vk/core/memory.cpp
    src/vk/core/physical-device.cpp

    # GPU storage, uploads and binding primitives.
    src/vk/resources/acceleration-structure.cpp
    src/vk/resources/command-buffer.cpp
    src/vk/resources/descriptor-heap.cpp
    src/vk/resources/descriptor-heap-cache.cpp
    src/vk/resources/gpu-buffer.cpp
    src/vk/resources/gpu-font.cpp
    src/vk/resources/gpu-image.cpp
    src/vk/resources/gpu-mesh.cpp
    src/vk/resources/gpu-texture.cpp
    src/vk/resources/image-barrier.cpp
    src/vk/resources/shader-object.cpp
    src/vk/resources/sampler.cpp

    # Window surfaces, swapchains and presentation policy.
    src/vk/presentation/surface.cpp
    src/vk/presentation/swapchain-policy.cpp
    src/vk/presentation/swapchain.cpp

    # Concrete lighting, shadow and output passes.
    src/vk/render/ddgi.cpp
    src/vk/render/draw-validation.cpp
    src/vk/render/frame-resources.cpp
    src/vk/render/render-graph.cpp
    src/vk/render/graphics-shaders.cpp
    src/vk/render/graphics-state.cpp
    src/vk/render/material.cpp
    src/vk/render/ray-query-scene.cpp
    src/vk/render/ray-query-shadows.cpp
    src/vk/render/particles.cpp
    src/vk/render/volumetric-fire.cpp
    src/vk/render/bloom.cpp
    src/vk/render/descriptor-heap-capacity.cpp
    src/vk/render/renderer.cpp
    src/vk/render/skinning.cpp
    src/vk/render/temporal-shadows.cpp
    src/vk/render/text-pass.cpp
    src/vk/render/tone-mapping.cpp
    src/vk/render/volumetric-clouds.cpp

    src/tiny-gltf.cpp
)

target_include_directories(lc1_engine PRIVATE src)

target_link_libraries(lc1_engine
    PUBLIC
        lc1_core
        glfw
        vulkan-headers::vulkan-headers
        VulkanMemoryAllocator-Hpp::VulkanMemoryAllocator-Hpp # VMA-Hpp
        tinyobjloader::tinyobjloader
        TinyGLTF::TinyGLTF
        KTX::ktx
        Freetype::Freetype
        OpenAL::OpenAL
        drmp3::drmp3
        drwav::drwav
    PRIVATE
        mikktspace::mikktspace
        zstd::libzstd
)

# Conan's MinGW KTX package installs its ASTC encoder as a separate archive,
# but KTX::ktx omits it from the link interface. Its package lib directory is
# already propagated by that target; keep the companion archive after KTX.
if(MINGW)
    target_link_libraries(lc1_engine PRIVATE astcenc-avx2-static)
endif()

# GCC puts the non-inline half of <print> in its own library, libstdc++exp --
# including the terminal helpers vprint_unicode calls, std::__open_terminal and
# std::__write_to_terminal. Linux needs none of this spelled out because
# libstdc++.so.6 exports them already, which is why the native build links
# without it; MinGW's libstdc++.dll.a does not, and the Windows link then fails
# with
#   undefined reference to `std::__open_terminal(_iobuf*)'
#
# after every object has compiled cleanly -- a linker error that looks like a
# missing implementation of a standard function and is really a missing -l.
# std::println is used by the library (window.cpp, device.cpp, instance.cpp,
# swapchain.cpp), not only by the app, so the requirement belongs to lc1_engine
# and travels with it.
if(MINGW)
    target_link_libraries(lc1_engine INTERFACE stdc++exp)
endif()

# Client networking, presentation, input and UI.
add_library(lc1_game STATIC
    src/game/character/model-asset.cpp
    src/game/character/character-model.cpp
    src/game/character/foot-placement.cpp
    src/game/character/resident-model.cpp
    src/game/player/player-view.cpp
    src/game/camera/first-person-camera-controller.cpp
    src/game/camera/oblique-camera-controller.cpp
    src/game/camera/third-person-camera-controller.cpp
    src/game/continent/terrain-lod.cpp
    src/game/continent/view.cpp
    src/game/ui/formation-ui.cpp
    src/game/ui/construction-ui.cpp
    src/game/world/construction-presentation.cpp
    src/game/world/building-models.cpp
    src/game/world/world-presentation.cpp
    src/game/world/tree-presentation.cpp
    src/game/world/ore-presentation.cpp
    src/game/world/environment.cpp
    src/game/world/environment-definition.cpp
    src/game/world/model-resources.cpp
    src/game/world/character-presentation.cpp
    src/game/world/item-presentation.cpp
    src/game/world/particle-system.cpp
    src/game/world/soundscape.cpp
    src/game/world/audio-presentation.cpp
    src/game/session/game-client.cpp
    src/game/session/player-prediction.cpp
    src/game/session/game-session.cpp
    src/game/ui/dialog-presentation.cpp
    src/game/ui/game-ui.cpp
    src/game/ui/hud.cpp
    src/game/ui/inventory-ui.cpp
    src/game/ui/campaign-ui.cpp
    src/game/ui/journal.cpp
    src/game/ui/travel-map.cpp
    src/game/ui/music-browser.cpp
)
target_link_libraries(lc1_game PUBLIC lc1_world lc1_engine imgui::imgui PRIVATE asio::asio)

lc1_enable_warnings(lc1_engine)
lc1_enable_warnings(lc1_game)
