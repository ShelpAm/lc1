cmake_minimum_required(VERSION 3.30)
project(lc1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# clangd reads a compilation database, and .clangd points at this tree's;
# without this the file is only produced when someone remembers to pass
# -DCMAKE_EXPORT_COMPILE_COMMANDS, which is exactly the kind of thing that
# silently rots. Every build tree gets its own.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/CompilerOptions.cmake)


#################################### Options ##########
option(LC1_SERVER_ONLY "Build the dedicated server without client dependencies" OFF)
option(BUILD_TESTING "Build tests" OFF)
#######################################################

include(third-party/Dependencies.cmake)

if(NOT LC1_SERVER_ONLY)
    add_subdirectory(shaders)
endif()
add_subdirectory(liblc1)

if(NOT LC1_SERVER_ONLY)
    add_executable(lc1_export_animation EXCLUDE_FROM_ALL tools/export-animation.cpp)
    target_link_libraries(lc1_export_animation PRIVATE lc1_engine)
endif()
add_subdirectory(lc1 app)

# The build tree shares the checkout's entire runtime directory.
if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
    set(runtime_source "${CMAKE_CURRENT_SOURCE_DIR}/runtime")
    set(runtime_link "${CMAKE_CURRENT_BINARY_DIR}/runtime")
    if(IS_SYMLINK "${runtime_link}")
        file(READ_SYMLINK "${runtime_link}" runtime_target)
    elseif(EXISTS "${runtime_link}")
        # Preserve local saves and settings when upgrading a build tree.
        set(runtime_backup "${CMAKE_CURRENT_BINARY_DIR}.runtime-backup")
        if(EXISTS "${runtime_backup}" OR IS_SYMLINK "${runtime_backup}")
            message(FATAL_ERROR
                "Move '${runtime_link}' aside before configuring. "
                "Backup already exists at '${runtime_backup}'.")
        endif()
        file(RENAME "${runtime_link}" "${runtime_backup}")
    endif()
    if(NOT "${runtime_target}" STREQUAL "${runtime_source}")
        file(CREATE_LINK "${runtime_source}" "${runtime_link}" SYMBOLIC)
    endif()
endif()

if(NOT LC1_SERVER_ONLY)
    include(CTest)
    add_subdirectory(tests)
endif()
