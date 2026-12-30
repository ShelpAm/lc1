find_package(asio CONFIG REQUIRED)
find_package(zstd CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(stb CONFIG REQUIRED)
find_package(reflectcpp CONFIG REQUIRED)
find_package(Threads REQUIRED)

if(LC1_SERVER_ONLY)
    return()
endif()

# Download VMA-Hpp release
include(FetchContent)

string(CONCAT vmahpp_url
    "https://github.com/YaaZ/VulkanMemoryAllocator-Hpp/releases/download/"
    "v3.4.0%2B2/VulkanMemoryAllocator-Hpp-3.4.0.tar.gz"
)
FetchContent_Declare(
    vmahpp
    URL "${vmahpp_url}"
    # SHA256 from the asset list on the release page.
    URL_HASH
        SHA256=588e4aa20898dedca99e72d1bfa428303d3076102108884b8b6a178195404bc9
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)

# All dependencies but VMA-Hpp come from conan, so the build
# is identical on Linux and Windows. GLFW must NOT be built with a static Vulkan
# loader -- see the comment at the bottom of conanfile.py for why nothing here
# links a loader at all.
find_package(glfw3 CONFIG REQUIRED)
find_package(VulkanHeaders CONFIG REQUIRED)
FetchContent_MakeAvailable(vmahpp)
find_package(tinyobjloader CONFIG REQUIRED)
find_package(TinyGLTF CONFIG REQUIRED)
find_package(Ktx CONFIG REQUIRED)
find_package(mikktspace CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(freetype CONFIG REQUIRED)
find_package(OpenAL CONFIG REQUIRED)
find_package(drmp3 CONFIG REQUIRED)
find_package(drwav CONFIG REQUIRED)

include("${CMAKE_CURRENT_LIST_DIR}/ImGuiBackends.cmake")
