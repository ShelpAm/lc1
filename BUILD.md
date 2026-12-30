# Build guide

English | [简体中文](BUILD.zh-cn.md)

The project uses C++23, CMake, and Conan 2. Linux is the primary development platform;
the repository also provides MinGW-w64 cross-compilation from Linux and native MSVC
builds on Windows. Run commands from the repository root unless stated otherwise.

## Dedicated Server

Run `make build-server` to compile only the Server or `make server` to build and start it.
The Linux Release binary is `build/linux-x86_64-server/Release/lc1-server`.
This build uses Conan's `server_only=True` option and the `LC1_SERVER_ONLY` CMake setting.
It skips Vulkan, VMA, Slang, shaders, windowing, UI and audio dependencies.
The Server reads `runtime/server/` relative to its working directory, including the configured save,
map and dialogue files. For a manual launch from the checkout root, use the following command.

```sh
./build/linux-x86_64-server/Release/lc1-server --listen 127.0.0.1:24680
```

## Prerequisites

| Tool | Requirement or repository configuration |
|---|---|
| CMake | 3.30 or newer |
| Conan | 2.x; CI pins 2.33.0, whose settings support GCC 16 |
| Python | 3.10 or newer, for shader interface generation and tests |
| Ninja | Used by all repository Conan profiles |
| GNU Make | Linux build shortcut; Conan and CMake can also be invoked directly |
| C++ compiler and standard library | Must support the C++23 features used by the project; see below |
| Slang | Complete installation; CI uses 2026.18.3. Put `slangc` on `PATH` or specify its path |

| Build | Host profile | Compiler |
|---|---|---|
| Default Linux build | `profiles/linux` | Clang 22 with libstdc++ |
| Linux GCC build | `profiles/linux-gcc` | GCC 16 |
| Linux → Windows | `profiles/mingw64` | MinGW-w64 GCC 16 with `x86_64-w64-mingw32-*` tools |
| Native Windows build | Local detected profile + `profiles/windows` | Installed MSVC with C++23 support, x64 developer environment |

The installed toolchain must match the version declared in its profile. Native
Windows builds detect the local compiler version. See the [CI matrix](docs/technical-design/development/ci.md#构建检查)
for the pinned MSVC versions. The Clang
profile uses the system libstdc++, so its development files must also provide the
required C++23 support. Building dependencies from source may require system
development packages, Autoconf, Automake, Libtool, and pkg-config. See the
[CI workflow](.github/workflows/ci.yml) for its package installation list.

Compilation and CPU tests do not create a Vulkan device. Running the game or GPU
tests requires the system Vulkan loader, a driver, and a GPU meeting the device
selection requirements, including Vulkan 1.4, shader objects, native descriptor
heaps, and ray queries. Vulkan 1.4 support alone does not guarantee all required
extensions. Linux defaults to Wayland and requires a working Wayland desktop.

## Linux quick start

After installing the tools, create a local Conan build profile if you do not already
have a `default` profile:

```sh
conan profile detect
```

Active files under `runtime/client/assets/` and documentation images are versioned with Git LFS. Install
Git LFS before cloning, then initialize it and download resources in an existing checkout:

```sh
git lfs install
git lfs pull
make
```

A checkout made with LFS smudging disabled contains text pointers instead of usable
resources; run `git lfs pull` before building or running the game. See
[resource versioning](docs/technical-design/resources.md#资源版本管理git-lfs) for the tracking policy.
Runtime resources are grouped under `models/`, `textures/`, and `fonts/`.
Unreferenced local resources live under `runtime/client/assets/unused/`, which Git ignores.
Runtime GLBs are stored as `.glb.zst`. The client decompresses them in memory using Conan's zstd library.
[Offline model generation and editing](docs/technical-design/resources.md#glb-压缩与编辑) require the `zstd` CLI.
After editing a character GLB, [regenerate and check its animation metadata](docs/technical-design/resources.md#模型资源与实例)
and commit the updated `.glb.clips` file with the model.

`make` defaults to `PLATFORM=linux-x86_64`, `BUILD_TYPE=Release`, and `JOBS=8`.
It installs dependencies and configures CMake when preparing a build tree, then
builds the project incrementally. The first run
requires network access and can take a while because it downloads dependencies and
builds packages missing from the cache.

```sh
make build-server               # Build only the Server in a separate tree
make build-client               # Build only the Client in the full tree
make cs                         # Launch separate Server and Client processes
make server                     # Start only the headless Server
make client                     # Connect to a running Server
make run-gdb                    # Debug the Client against a running Server on Linux
make BUILD_TYPE=Debug           # Build Debug
make cs BUILD_TYPE=Debug        # Run both processes in Debug
make JOBS=4                     # Limit dependency and project build parallelism
```

`make deps` explicitly refreshes dependencies (also use it after changing Conan
configuration outside the tracked profile files). `make configure` explicitly
refreshes CMake configuration. Supplying `SLANGC=...` also explicitly configures
CMake so the override reaches an existing cache. Changing `JOBS` alone does not
rerun Conan; the project build still uses the requested parallelism.

Make defaults to eight parallel jobs to control local memory use. Adjust this to
suit your machine.

## Build process and output

1. `make deps` runs `conan install` with the target platform's host profile and the
   local `default` build profile. Conan installs dependencies and generates the
   CMake toolchain, presets, and runtime environment scripts.
2. `make configure` prepares dependencies if needed, then explicitly runs
   `cmake --preset <platform>-<build_type>`.
3. `make build`, also the default `make` target, prepares missing dependencies and
   configuration, then invokes the CMake build preset. Subsequent builds skip Conan
   unless `conanfile.py`, the selected host profile, the default build profile, or
   an existing `conan.lock` changes. CMake automatically reconfigures when its inputs
   change; unchanged builds do not explicitly rerun configuration. The full build produces `lc1-server`
   and `lc1-client`. Only the Client requires Slang to generate SPIR-V.
4. CMake configuration links the entire build-tree `runtime/` to the checkout's
   `runtime/`. Builds from the same checkout share assets, configuration, saves, and
   user settings. CMake moves any existing build-tree runtime directory to
   `<build-dir>.runtime-backup` so old saves can be recovered.

[conanfile.py](conanfile.py) manages the main dependencies, including Vulkan-Headers,
GLFW, GLM, ImGui, model/texture loading, fonts, audio, and YAML support. CMake
FetchContent downloads VMA-Hpp using a pinned URL and SHA256; it includes VMA.
Slang and the system Vulkan loader are supplied by the external environment.

Each target platform and build type has a separate directory, for example:

```text
build/linux-x86_64/Debug/
├── generators/          # Conan toolchain, presets, conanrun.sh, etc.
├── shaders/             # Generated shader interfaces and .spv files
├── runtime -> <checkout>/runtime  # Shared checkout runtime
├── compile_commands.json
├── lc1-server
└── lc1-client
```

Conan generates `CMakeUserPresets.json` at the repository root; it is not tracked
in version control. Presets have names such as `linux-x86_64-debug`, rather than
the generic `conan-debug`. Linux Clang and GCC share the same platform directory
name: move the previous build tree aside before switching compilers, then reinstall
dependencies and configure again. Likewise, do not reuse a CMake cache between
MSVC and MinGW.

## Invoking Conan and CMake directly

To build Linux Debug manually, run these commands.

```sh
conan install . -pr:h profiles/linux -pr:b default --build=missing -s build_type=Debug -c tools.build:jobs=8
cmake --preset linux-x86_64-debug
cmake --build --preset linux-x86_64-debug -j 8
```

For Release, change Conan's `build_type` to `Release` and use
`linux-x86_64-release` in both CMake commands. Profile defaults differ, so always
specify the build type explicitly when installing dependencies manually.

For Linux GCC, replace the host profile with `profiles/linux-gcc` and use a separate,
clean build tree. `-pr:h` describes the target program's environment; `-pr:b`
describes the environment where build tools run. These differ during cross-compilation.

## Runtime environment and data

Use `make cs` to build and enter the appropriate build directory. On Linux, it
also loads `generators/conanrun.sh`, which supplies dependency library paths,
`VK_LAYER_PATH` for Debug validation layers, and the XKB environment.
To run an existing build manually:

```sh
cd build/linux-x86_64/Release
. ./generators/conanrun.sh
python3 ../../../tools/run-cs.py 127.0.0.1:24680 ./lc1-server ./lc1-client --
```

### Startup configuration

Edit [runtime/client/config.yaml](runtime/client/config.yaml) to change startup settings for build trees
linked to this checkout. Use `make cs ARGS='--config-file /absolute/path/custom.yaml'`
to select a different Client configuration. The local Server still reads [runtime/server/config.yaml](runtime/server/config.yaml). `make run-gdb` accepts the same argument.
Relative paths, including the config file path, resolve from the process working
directory. `make cs` uses the build directory, including for Release.

- `enable_validation: auto` enables Vulkan validation in Debug and disables it in Release.
  Set `true` or `false` to override. Conan's `with_validation_layers` controls layer installation.
- `device_filter` matches a substring of the GPU name. An empty string allows all usable devices.
- `game_config` sets the asset root, [presentation root](runtime/client/presentation) (`presentation_root`) and UI settings file.
- Server configuration selects the dialogue root, [save root and initial slot](docs/technical-design/save-data.md).
  [simulation.yaml](runtime/server/simulation.yaml) controls scheduling and [gameplay.yaml](runtime/server/gameplay.yaml) defines world rules.

### Playing over TCP

`make cs` uses Python 3 to start the Server, wait for it to listen, and launch the Client.
Closing the Client stops that Server. `ARGS` goes to the Client. To keep the Server running
across Client restarts, use `make server` and `make client` in separate terminals.
All three targets accept `ADDR=127.0.0.1:24680` (the default).

To launch manually from a build directory containing both executables,
load the runtime environment in each terminal and run one command in each.

```sh
./lc1-server --listen 127.0.0.1:24680
./lc1-client --connect 127.0.0.1:24680
```

On a trusted LAN, set `ADDR` to the Server's LAN IP and port on both ends. Both processes
need matching builds, maps and dialogue content. The headless Server loads the configured
save at startup and does not autosave on exit. Clients select an available character after
connecting. To request a specific character, run `make client ARGS='--character 3'`.
If the character is occupied, the selection screen stays open.
The protocol does not expose save/load, time controls or debug terrain editing.
See [network synchronization](docs/technical-design/simulation/network-sync.md) for multiplayer
setup and limitations. The protocol has no authentication or encryption.

### Graphics quality

Open Settings from the main menu (Esc during play), then use the Graphics window. Select a preset
or adjust individual values and choose Apply & save. Presets live in `runtime/client/graphics-presets.yaml`;
user graphics settings are stored next to `game_config.ui_settings_file` as `graphics-settings.yaml`.
High preserves the previous rendering budgets. Low disables ray-query shadows, DDGI, clouds and
Bloom, uses 1x MSAA and 75% render scale. Output/UI resolution stays unchanged. See
[the settings contract](docs/technical-design/render-graph.md#graphics-settings) for runtime application and limitations.

## Windows builds

### Cross-compiling on Linux

Install MinGW-w64 GCC 16, including the C, C++, and `windres` tools with the
`x86_64-w64-mingw32-` prefix:

```sh
make build PLATFORM=windows-x86_64 BUILD_TYPE=Release
```

The full build produces `lc1-client.exe` and `lc1-server.exe` under
`build/windows-x86_64/Release/`. Slang still runs on the
Linux build machine. With Wine installed, run it using:

```sh
make cs PLATFORM=windows-x86_64 BUILD_TYPE=Release
```

Make uses a separate `build/wine-prefix` instead of your personal `~/.wine`.
The MinGW profile omits validation layers by default. For Wine Debug without layers,
copy `runtime/client/config.yaml` to a separate file and set `enable_validation: false`.

```sh
make cs PLATFORM=windows-x86_64 BUILD_TYPE=Debug ARGS='--config-file Z:/absolute/path/wine.yaml'
```

### Native Windows with MSVC

Run these commands in the x64 developer command prompt for your installed Visual
Studio or Build Tools, with Python, Conan, CMake, Ninja, and Windows Slang on `PATH`.
Reuse your existing `default` Conan profile. If it does not exist, run
`conan profile detect` in this developer prompt first. Review it with
`conan profile show -pr:a default`.
The detected compiler must be MSVC and provide the C++23 features used by the project;
other versions have not been validated by the Windows CI configuration. If you change
toolchains, update your profile to match the active toolchain and move the old
build tree aside before reinstalling dependencies.
Install Git LFS and retrieve the versioned assets before configuring.

```bat
git lfs install
git lfs pull
conan install . -pr:a default -pr:a ./profiles/windows --build=missing -s:h build_type=Debug -s:b build_type=Release
cmake --preset windows-x86_64-debug
cmake --build --preset windows-x86_64-debug
cd build\windows-x86_64\Debug
call generators\conanrun.bat
start "" lc1-server.exe --listen 127.0.0.1:24680
lc1-client.exe --connect 127.0.0.1:24680
```

## Runtime logs

Configure logging in `runtime/client/config.yaml` (or the complete file selected by
`--config-file`). Changes take effect after restart:

```yaml
logging:
  level: info
  file: ""
  performance: false
```

`level` accepts `trace`, `debug`, `info`, `warn`, `error`, `critical`, or `off`.
It controls both console and file output. `SPDLOG_LEVEL` is no longer read.
The default disables file output and performance diagnostics. To collect a
performance reproduction, set `level: debug`, `file: logs/lc1.log`, and
`performance: true`. A debug level alone does not enable performance collection.

A nonempty file path enables append-only file output alongside the console.
Relative paths resolve from the process working directory (the build directory
with `make cs`). Files rotate at 10 MiB with three backup files. Logs flush once
per second and immediately for warnings or higher levels. Startup configuration
errors before logging is configured are printed only to the console.

Detailed GPU/pass timings and frame `PROBE` summaries use Debug and require
`performance: true`; slow fence warnings remain Warn regardless of that switch.
Trace includes per-draw diagnostics and can be very noisy. Timestamp, level and
thread ID appear on every log line. See [Runtime logging](docs/technical-design/code-layout.md#runtime-logging)
for event ownership and [Frame timing diagnostics](docs/technical-design/vulkan-minimal.md#frame-timing-diagnostics)
for interpreting timings.

## Tests and optional configuration

`BUILD_TESTING` defaults to `OFF`. CMake caches the setting per build tree. To build and run tests on Linux:

```sh
cmake --preset linux-x86_64-debug -DBUILD_TESTING=ON
cmake --build --preset linux-x86_64-debug
. ./build/linux-x86_64/Debug/generators/conanrun.sh
ctest --test-dir build/linux-x86_64/Debug --output-on-failure --no-tests=error
```

Use `-L '^unit$'`, `-L '^integration$'` or `-L '^runtime$'` to select a test
category. Runtime checks load the game's scripts, saves or assets. Select a
suite by label or a single case by its full name.

```sh
ctest --test-dir build/linux-x86_64/Debug -L '^game_world$' --output-on-failure --no-tests=error
ctest --test-dir build/linux-x86_64/Debug -R '^character[.]blacksmith_forging$' --output-on-failure --no-tests=error
```

For suites declared with `lc1_add_suite` in [tests/CMakeLists.txt](tests/CMakeLists.txt),
list the function once under `UNIT`, `INTEGRATION` or `RUNTIME`. CMake generates
the executable's case table and registers each case with CTest. The executable
runs the suite by default. Append `--case NAME` after any fixture path to run
one case, for example `./lc1_character_tests --case blacksmith_forging`.

CTest covers world data, input, collision, characters, view controls, saves, and
other CPU tests, along with shader interface checks. It does not create a window
or Vulkan device. Build and run GPU tests separately, for example:

```sh
cmake --build --preset linux-x86_64-debug --target lc1_pbr_tests -j 8
cd build/linux-x86_64/Debug
. ./generators/conanrun.sh
./lc1_pbr_tests
```

`./lc1_pbr_tests --inventory` checks every catalog item for visible 3D geometry and transparent background, then renders
the character/item preview through the real ImGui Vulkan backend
and writes English and Simplified Chinese captures under `artifacts/` for layout review
(`inventory.ppm`, `inventory-zh-CN.ppm`, `hud.ppm`, `hud-zh-CN.ppm`). It requires the normal validation-enabled GPU environment.

`./lc1_pbr_tests --materials` checks material mutation, texture sampling and normal maps at 1x and 4x MSAA.

`./lc1_pbr_tests --trees` checks axe rendering and captures oak cut stages, felling and dragging in `artifacts/tree-stage-*.ppm`.

`./lc1_pbr_tests --horizon` captures the village, distant city and forest at 1200 × 800 under `artifacts/horizon-*.ppm`. It reports median GPU time over nine captures after four warm-up frames per view and checks that a distant skyline follows collapse and restoration without moving the camera.

Other explicit GPU targets are `lc1_temporal_shadow_tests`, `lc1_shadow_path_tests`,
`lc1_descriptor_heap_tests`, and `lc1_descriptor_heap_bulk_tests`. See the
[descriptor heap test guide](docs/technical-design/descriptor-heap-test.md) (Chinese) for its procedures.
GPU checks require a suitable runtime environment and clean validation output.
Successful compilation and CPU tests do not replace GPU execution.

For a fixed-step offscreen comparison, install Release dependencies and use
the same clean `runtime/server/saves/01`, assets, driver and preset on both revisions.
The runtime link points into the checkout. The benchmark reads the save without writing it.

```sh
cmake --preset linux-x86_64-release -DBUILD_TESTING=ON
cmake --build --preset linux-x86_64-release --target lc1_frame_benchmark
cd build/linux-x86_64/Release
. ./generators/conanrun.sh
./lc1_frame_benchmark --view player --preset "Native Performance" --width 1920 --height 1080 --warmup 60 --frames 300 --capture native.ppm
```

Use `--view aerial` for the oblique camera 2.5 km above its target. To compare graphics
presets, repeat with `--preset High` and a different capture path. Use the same benchmark source on
both revisions, build each revision's own shaders and alternate run order. Check that the
settled and final draw counts agree across runs. The benchmark polls terrain streaming with
zero simulation time before warm-up. A 30-second timeout or renewed streaming during measurement
fails the run. If the scene outgrows either frame slot, both slots finish before resizing.

Throughput includes simulation and the final queue drain, excluding startup, warm-up, screen
presentation and image readback. `frame` covers simulation through submission, including the
slot wait. `render cpu` starts after that wait. Percentiles use nearest rank. VMA reports live
and reserved bytes per heap. Set `LC1_VALIDATION=1` for a separate validation run and unset it
for timings.

### Performance regression tests

On Linux x86_64, use the same machine and power mode, close other heavy workloads and
unset `LC1_VALIDATION`. Both targets enable `BUILD_TESTING` in the full Release tree and
build the four benchmarks. Neither the default build nor CTest runs the timed suite.

```sh
make perf-baseline
# After reviewing the three runs in test-results/performance/latest.json
cp test-results/performance/{proposed,baseline}.json
make perf
```

Calibration proposes the median of three runs per metric. Only the explicit copy accepts
a baseline. Keep the local baseline across revisions. Recalibrate on a known good version
when changing CPU, GPU, driver, benchmark commands or sources, maps, save 01, simulation
settings or graphics presets. Keep other assets comparable.

The four offscreen views (`player`, `street`, `aerial`, `pan`) use High at 1920 × 1080,
60 warm-up frames and 300 measured frames. They track mean, P95 and P99 for frame,
render CPU, simulation and GPU. Server workloads cover 200, 1,000 and 2,000 combatants,
100,000 characters with 10% of added NPCs walking, 600 seconds of regional hydrology
and 30 days of economy events. The latter skips travel and excludes daily output.
These benchmarks do not measure network latency or presentation.

If a metric exceeds both margins in [performance.py](scripts/performance.py), only that
scenario runs twice more. A per-metric median still above the limit gives `FAIL`.
Incompatible inputs, invalid samples and execution failures give `ERROR`. Both make the
command fail. The local `test-results/performance/` directory keeps `latest.json` and
timestamped reports with all attempts and confirmed regressions. Timings are in ms.
`other_cpu_cores` estimates how many logical cores other workloads used during each
attempt. Use it to spot contention before accepting a baseline. It is not a pass criterion.

### Optional configuration

After installing dependencies, configure CMake to disable test builds or enable
AddressSanitizer:

```sh
cmake --preset linux-x86_64-debug -DBUILD_TESTING=OFF
# Alternatively, enable ASan if supported by the compiler and runtime; default is OFF:
cmake --preset linux-x86_64-debug -Dlc1_enable_asan=ON
```

These options persist in the build tree's CMake cache. Set the opposite value
explicitly to restore the previous behavior.

## Troubleshooting

- **Release cannot find `spirv-opt` or `slang-glslang`:** the Slang installation is
  incomplete. Some Fedora `shader-slang` packages omit downstream compiler
  components; Debug's `-O0` can hide this issue. Use a complete distribution and
  select it with `make SLANGC=/path/to/slangc BUILD_TYPE=Release`, or configure
  manually with `-DSLANGC_EXECUTABLE=/path/to/slangc`. The path is cached per build tree.
- **Debug cannot find validation layers:** confirm that the Conan runtime
  environment was loaded from the build directory, then check that the layer
  dependency was installed.
- **Missing assets:** check that the build tree's `runtime` symlink resolves
  and that the checkout contains the required files. `game_config.asset_root`
  selects the asset path at runtime.
- **Symlink creation fails on Windows:** configure from a terminal with permission
  to create symlinks.
- **Duplicate presets or missing preset includes:** inspect the generated
  `CMakeUserPresets.json`. After changing preset generation, rerun Conan installation
  for every included platform and build type.
- **Cleaning:** `make clean` deletes all of `build/`, including every platform's
  output and the Wine prefix. Active saves live in the checkout's `runtime/server/saves/`.

See the [CI documentation](docs/technical-design/development/ci.md) (Chinese) for platform coverage, dependency
installation policies, and validation scope; consult the
[workflow](.github/workflows/ci.yml) for the actual commands. CI builds and CPU tests
do not include launching the game or validating GPU rendering.

## CMake conventions

See the [CMake conventions](docs/technical-design/development/cmake-conventions.md) for the shared
rules. Toolchain checks and compiler options are in
[cmake/CompilerOptions.cmake](cmake/CompilerOptions.cmake).

- The root [CMakeLists.txt](CMakeLists.txt) adds the
  [library](liblc1/CMakeLists.txt) and [application](lc1/CMakeLists.txt)
  directories and configures the runtime link. List sources explicitly on
  their owning target.
  Shader generation lives in [shaders/](shaders/), and third-party integration
  lives in [third-party/](third-party/).
- Link dependencies through CMake targets supplied by `find_package` or
  `FetchContent`. Declare includes, definitions, and flags with `target_*` commands.
  Use `PRIVATE` for implementation requirements, `PUBLIC` for requirements shared
  with consumers, and `INTERFACE` for consumer-only requirements. Directory-wide
  settings cover shared toolchain requirements such as UTF-8, large COFF objects,
  and ASan instrumentation.
- Declare generated files as custom command outputs and connect their producers
  to the targets that consume them. A named executable build prepares its own
  generated inputs, including shaders.
- The root adds [tests/](tests/CMakeLists.txt) with `add_subdirectory(tests)`
  under `BUILD_TESTING`. Test executables go next to the application by default.
  Run `unit` and `integration` cases from the tests build directory, which has
  no `runtime/` link. Use `tests::fixtures` for fixed inputs. Only `runtime`
  cases use the application build directory. GPU integration executables
  are explicit build targets with `EXCLUDE_FROM_ALL`.

## Dependency maintenance constraints

- Keep `conanfile.py::layout()` platform/build-type isolation, `presets_prefix` and
  `build_folder_vars`. Regenerate every included build type after preset changes.
- Dependency defaults belong in `conanfile.py::default_options`; profiles describe
  toolchains and environment. Do not inherit unrelated default host options or use
  `*:shared=False`: Wayland and XKB must remain shared because GLFW dlopens them.
- Linux is Wayland-only by default: GLFW `with_wayland=True`, GLFW/XKB `with_x11=False`,
  validation layers `with_wsi_xcb/xlib=False`. X11 requires enabling all four X11 options
  and installing system development packages.
- VMA-Hpp bundles `vk_mem_alloc.h`; do not add a second Conan VMA dependency.
- Preserve MinGW's prefixed C/C++/`rc` tools and CMake link fixes: `stdc++exp` for
  `<print>`, executable `-static`, and KTX 4.4.2's missing `astcenc-avx2-static`
  companion archive from the same package. Link flags belong in CMake; profile
  `*_FLAGS_INIT` changes do not update an existing cache. TinyGLTF filenames use UTF-8.
- MSVC and clang-cl C++ targets use `/utf-8` for both source and execution
  character sets. UTF-8 UI literals must not depend on the Windows code page.
- Windows project C++ targets use large COFF objects: `/bigobj` for MSVC and
  clang-cl, `-Wa,-mbig-obj` for MinGW. CMake probes and applies the appropriate
  option before declaring targets, including libraries, the application, and tests.
  This avoids C1128 / section-limit failures in template-heavy Debug objects such
  as `save.cpp`. The separate MinGW reflect-cpp dependency receives its option
  through `profiles/mingw64`.
