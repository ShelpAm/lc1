# 构建指南

[English](BUILD.md) | 简体中文

项目使用 C++23、CMake 和 Conan 2。Linux 是主要开发平台，另提供 Linux 上的
MinGW-w64 交叉编译和 Windows 原生 MSVC 配置。以下命令除特别说明外，均在仓库根目录执行。

## 单独构建 Server

`make build-server` 只编译 Server，`make server` 编译后启动。
默认 Linux Release 产物是 `build/linux-x86_64-server/Release/lc1-server`。
独立构建在 Conan 里启用 `server_only=True`，由生成的 preset 设置 `LC1_SERVER_ONLY`。
这个配置跳过 Vulkan、VMA、Slang、shader、窗口、UI 和音频依赖。
运行时从当前工作目录读取 `runtime/server/`，包括配置指定的存档、地图和对话。
在仓库根目录可以直接执行以下命令。

```sh
./build/linux-x86_64-server/Release/lc1-server --listen 127.0.0.1:24680
```

## 工具与环境

| 工具 | 要求或仓库配置 |
|---|---|
| CMake | 3.30 或更新版本 |
| Conan | 2.x；CI 固定使用 2.33.0，支持 GCC 16 的设置值 |
| Python | 3.10 或更新版本，用于着色器接口生成和测试 |
| Ninja | 仓库中的 Conan profiles 均使用 Ninja |
| GNU Make | Linux 快捷构建入口；也可直接调用 Conan 和 CMake |
| C++ 编译器和标准库 | 支持项目使用的 C++23 功能，具体工具链见下表 |
| Slang | 完整安装；CI 使用 2026.18.3，`slangc` 需在 `PATH` 中或显式指定 |

| 场景 | Host profile | 编译器 |
|---|---|---|
| Linux 默认构建 | `profiles/linux` | Clang 22，libstdc++ |
| Linux GCC 构建 | `profiles/linux-gcc` | GCC 16 |
| Linux → Windows | `profiles/mingw64` | MinGW-w64 GCC 16，`x86_64-w64-mingw32-*` 工具 |
| Windows 原生构建 | 本机检测 profile + `profiles/windows` | 已安装且支持所需 C++23 功能的 MSVC，x64 开发环境 |

Profile 中声明的版本必须与实际工具链一致。Windows 原生构建检测本机编译器版本，
CI 使用[构建矩阵](docs/technical-design/development/ci.md#构建检查)中固定的 MSVC 版本。Clang 配置使用系统 libstdc++，因此也需要
提供 C++23 支持的标准库开发文件。首次构建依赖还可能需要系统开发包及 Autoconf、Automake、
Libtool、pkg-config 等工具；具体安装列表可参考 [CI 配置](.github/workflows/ci.yml)。

编译和 CPU 测试不需要创建 Vulkan 设备。运行游戏或 GPU 测试需要系统 Vulkan loader、
驱动和满足设备选择要求的 GPU，包括 Vulkan 1.4、shader object、原生 descriptor heap
及 ray query 等功能；仅支持 Vulkan 1.4 并不保证具备全部所需扩展。Linux 默认使用 Wayland，
需要可用的 Wayland 桌面环境。

## Linux 快速开始

安装上述工具后，首次使用 Conan 时创建本机 build profile；已有 `default` profile 时可跳过：

```sh
conan profile detect
```

`runtime/client/assets/` 中启用的资源和文档图片通过 Git LFS 随仓库版本管理。克隆前先安装 Git LFS；
已有工作区可执行以下命令初始化并下载完整资源：

```sh
git lfs install
git lfs pull
make
```

禁用 LFS 自动下载的工作区只有文本指针，构建或运行前需要执行 `git lfs pull`。
具体跟踪范围见[资源版本管理](docs/technical-design/resources.md#资源版本管理git-lfs)。
模型、贴图和字体分别放在 `models/`、`textures/`、`fonts/`。未使用的本地资源放在
`unused/`，Git 会忽略该目录。
运行时模型以 `.glb.zst` 保存，Client 用 Conan 提供的 zstd 库在内存中解压。
[离线生成和编辑模型](docs/technical-design/resources.md#glb-压缩与编辑)需要安装 `zstd` 命令行工具。

`make` 默认使用 `PLATFORM=linux-x86_64`、`BUILD_TYPE=Release`、`JOBS=8`，依次执行
首次构建所需的依赖安装、CMake 配置和增量构建。后续不会无条件重复安装和配置。
首次运行会下载依赖，并编译缓存中缺失的包，需要联网且耗时较长。

```sh
make build-server               # 只编译 Server，使用独立构建目录
make build-client               # 只编译 Client，使用完整构建目录
make cs                         # 分进程启动 Server 和 Client
make server                     # 只启动无窗口的 Server
make client                     # 连接已启动的 Server
make run-gdb                    # 用 GDB 调试 Client，需先启动 Server，仅 Linux
make BUILD_TYPE=Debug           # Debug 构建
make cs BUILD_TYPE=Debug        # 用 Debug 启动两个进程
make JOBS=4                     # 限制依赖和项目构建的并行度
```

`make deps` 可强制刷新依赖；修改上述 profile 文件以外的 Conan 配置后也应执行它。
`make configure` 可强制刷新 CMake 配置。显式传入 `SLANGC=...` 时同样会执行配置，
确保已有缓存采用指定路径。仅修改 `JOBS` 不会重跑 Conan，项目构建仍使用指定的并行度。

Make 默认的 8 个并行任务用于控制本地内存占用，可按机器资源调整。

## 构建流程与输出

1. `make deps` 调用 `conan install`，使用目标平台的 host profile 和本机的 `default`
   build profile。Conan 安装依赖并生成 CMake toolchain、presets 和运行环境脚本。
2. `make configure` 按需准备依赖，再显式执行 `cmake --preset <platform>-<build_type>`。
3. `make build`（也是 `make` 的默认目标）补齐缺失的依赖和配置，再调用 CMake build preset。
   后续仅在 `conanfile.py`、所选 host profile、默认 build profile 或已有的 `conan.lock`
   变化时重新执行 Conan。CMake 输入变化时由构建系统自动重新配置，无变化时不重复显式配置。
   完整构建生成 `lc1-server` 和 `lc1-client`，只有 Client 需要 Slang 生成 SPIR-V。
4. CMake 配置时会用一个 symlink 把构建目录的整个 `runtime/` 链接到源码树。
   同一个 checkout 的各个构建目录共用资源、配置、存档和用户设置。
   升级已有构建目录时，CMake 会把旧的 runtime 目录移到 `<构建目录>.runtime-backup`，以便取回旧存档。

主要依赖由 [conanfile.py](conanfile.py) 管理，包括 Vulkan-Headers、GLFW、GLM、ImGui、
模型/纹理加载、字体、音频和 YAML 支持。VMA-Hpp 由 CMake FetchContent 按固定 URL 和
SHA256 下载，内含 VMA；Slang 和系统 Vulkan loader 由外部环境提供。

每种平台和构建类型使用独立目录，例如：

```text
build/linux-x86_64/Debug/
├── generators/          # Conan toolchain、presets、conanrun.sh 等
├── shaders/             # 生成的着色器接口和 .spv
├── runtime -> <源码树>/runtime  # 包含存档和用户设置
├── compile_commands.json
├── lc1-server
└── lc1-client
```

根目录的 `CMakeUserPresets.json` 由 Conan 自动生成，未纳入版本控制。
Preset 使用 `linux-x86_64-debug` 等名称，不使用通用的 `conan-debug`。
Linux Clang 和 GCC 共享平台目录命名，因此切换编译器时应先移走原构建树，并重新安装依赖和配置；
同理，不要在 MSVC 和 MinGW 之间复用同一 CMake 缓存。

## 手动调用 Conan 和 CMake

手动构建 Linux Debug 时，依次执行以下命令。

```sh
conan install . -pr:h profiles/linux -pr:b default --build=missing -s build_type=Debug -c tools.build:jobs=8
cmake --preset linux-x86_64-debug
cmake --build --preset linux-x86_64-debug -j 8
```

构建 Release 时，将 Conan 的 `build_type` 改为 `Release`，两条 CMake 命令的 preset
改为 `linux-x86_64-release`。Profile 的默认构建类型不完全相同，手动安装时应始终显式指定。

使用 Linux GCC 时将 host profile 替换为 `profiles/linux-gcc`，并使用独立、干净的构建树。
`-pr:h` 描述目标程序的环境，`-pr:b` 描述运行构建工具的环境；交叉编译时二者不同。

## 运行环境与数据

推荐使用 `make cs`：它先构建，再进入对应构建目录；Linux 下还会加载
`generators/conanrun.sh`，提供依赖库路径、Debug 验证层的 `VK_LAYER_PATH` 和 XKB 环境。
手动运行已有构建时使用：

```sh
cd build/linux-x86_64/Release
. ./generators/conanrun.sh
python3 ../../../tools/run-cs.py 127.0.0.1:24680 ./lc1-server ./lc1-client --
```

### 启动配置

修改 [runtime/client/config.yaml](runtime/client/config.yaml) 后，指向这个源码树的构建目录都会读取更新后的启动设置。
用 `make cs ARGS='--config-file /绝对路径/custom.yaml'` 可指定另一份 Client 配置，`make run-gdb`
也接受同样的参数。配置文件路径及其中的相对路径都以进程工作目录为基准。`make cs` 在构建目录启动，包括 Release。

- `enable_validation: auto` 在 Debug 开启 Vulkan 验证，在 Release 关闭。设置为 `true` 或 `false`
  可显式覆盖。Conan 的 `with_validation_layers` 控制验证层的安装。
- `device_filter` 按名称子串筛选 GPU，空字符串匹配所有可用设备。
- `game_config` 设置资源根目录、[表现配置目录](runtime/client/presentation)（`presentation_root`）和 UI 设置文件。
- [Server 配置](runtime/server/config.yaml) 选择对话目录、[存档根目录和启动槽位名](docs/technical-design/save-data.md)。[simulation.yaml](runtime/server/simulation.yaml) 设置模拟频率和倍速，[gameplay.yaml](runtime/server/gameplay.yaml) 设置世界规则。

### TCP 联机

`make cs` 通过 Python 3 启动 Server，等它开始监听后再启动 Client。关闭 Client 时会一并停止这次启动的 Server。`ARGS` 只传给 Client。
如果要在 Client 退出后保留 Server，在两个终端分别执行 `make server` 和 `make client`。
三个命令都接受 `ADDR`，默认值为 `127.0.0.1:24680`。

手动启动时，在两个终端进入同时包含两个可执行文件的构建目录，加载运行环境后分别执行以下命令。

```sh
./lc1-server --listen 127.0.0.1:24680
./lc1-client --connect 127.0.0.1:24680
```

在可信局域网测试时，两端的 `ADDR` 都填 Server 的局域网 IP 和端口。两端需使用同一版本的程序、地图和对话数据。
Server 不创建窗口或初始化 GPU，启动时读取配置指定的存档，退出时不会自动保存。
Client 连接后选择现有的空闲角色，也可以用 `make client ARGS='--character 3'` 请求角色 3。角色被占用时会显示选角界面。当前协议不提供存读档、调速和调试地形编辑，也没有认证和加密。详见[网络同步](docs/technical-design/simulation/network-sync.md)。

## Windows 构建

### Linux 上交叉编译

安装 MinGW-w64 GCC 16，包括带 `x86_64-w64-mingw32-` 前缀的 C、C++ 和 `windres` 工具：

```sh
make build PLATFORM=windows-x86_64 BUILD_TYPE=Release
```

完整构建在 `build/windows-x86_64/Release/` 下生成 `lc1-client.exe` 和 `lc1-server.exe`。Slang 仍在 Linux 构建机上执行。
可安装 Wine 后运行：

```sh
make cs PLATFORM=windows-x86_64 BUILD_TYPE=Release
```

Make 使用独立的 `build/wine-prefix`，不使用个人的 `~/.wine`。MinGW profile 默认不安装验证层；
在没有验证层的 Wine 环境中运行 Debug 时，可复制 `runtime/client/config.yaml`，将副本中的
`enable_validation` 设为 `false`，再用 Wine 中的路径指定该文件。

```sh
make cs PLATFORM=windows-x86_64 BUILD_TYPE=Debug ARGS='--config-file Z:/绝对路径/wine.yaml'
```

### Windows 原生 MSVC

在已安装的 Visual Studio 或 Build Tools 对应的 x64 开发者命令提示符中执行，
确保 Python、Conan、CMake、Ninja 和 Windows 版 Slang 在 `PATH` 中。
复用已有的 Conan `default` profile；仅在没有该 profile 时，先在此开发者命令提示符中
执行 `conan profile detect`。通过 `conan profile show -pr:a default` 核对结果。
检测到的编译器应为 MSVC，且必须支持项目使用的 C++23 功能；其他版本尚未由 Windows CI 验证。
切换工具链后，更新 profile 以匹配当前工具链，并先移走旧构建树再安装依赖。
先安装 Git LFS，并下载仓库中的实际资源。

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

## 测试与可选配置

`BUILD_TESTING` 默认关闭，CMake 会在各自的 build 目录缓存该设置。Linux 下按以下步骤构建并运行测试。

```sh
cmake --preset linux-x86_64-debug -DBUILD_TESTING=ON
cmake --build --preset linux-x86_64-debug
. ./build/linux-x86_64/Debug/generators/conanrun.sh
ctest --test-dir build/linux-x86_64/Debug --output-on-failure --no-tests=error
```

用 `-L '^unit$'`、`-L '^integration$'` 或 `-L '^runtime$'` 选择测试类别。
`runtime` 会加载游戏实际使用的脚本、存档或资源。也可以按 label 运行整组测试，或按完整名称运行单个 case。

```sh
ctest --test-dir build/linux-x86_64/Debug -L '^game_world$' --output-on-failure --no-tests=error
ctest --test-dir build/linux-x86_64/Debug -R '^character[.]blacksmith_forging$' --output-on-failure --no-tests=error
```

在 [tests/CMakeLists.txt](tests/CMakeLists.txt) 中使用 `lc1_add_suite` 时，
把测试函数名写到 `UNIT`、`INTEGRATION` 或 `RUNTIME` 下。CMake 会据此生成 executable
使用的列表，并把每个 case 单独注册到 CTest。直接启动 executable 默认运行整组测试。
要单跑一个 case，可以在原有参数后加 `--case NAME`，例如 `./lc1_character_tests --case blacksmith_forging`。

CTest 覆盖世界数据、输入、碰撞、角色、视角、存档等 CPU 测试及着色器接口检查，
不创建窗口或 Vulkan 设备。GPU 测试需要单独构建并执行，例如：

```sh
cmake --build --preset linux-x86_64-debug --target lc1_pbr_tests -j 8
cd build/linux-x86_64/Debug
. ./generators/conanrun.sh
./lc1_pbr_tests
```

其他显式 GPU 目标包括 `lc1_temporal_shadow_tests`、`lc1_shadow_path_tests`、
`lc1_descriptor_heap_tests` 和 `lc1_descriptor_heap_bulk_tests`。
描述符堆测试步骤见[专门文档](docs/technical-design/descriptor-heap-test.md)。GPU 检查需要满足运行条件，
并确认验证层没有错误；编译成功和 CPU 测试通过不能替代 GPU 执行。

进行固定步长离屏对比前，先安装 Release 依赖。两个版本使用相同的原始 `runtime/server/saves/01`、资源、驱动与画质。
构建目录里的 runtime 链接指向源码目录，基准程序只读取存档。

```sh
cmake --preset linux-x86_64-release -DBUILD_TESTING=ON
cmake --build --preset linux-x86_64-release --target lc1_frame_benchmark
cd build/linux-x86_64/Release
. ./generators/conanrun.sh
./lc1_frame_benchmark --view player --preset "Native Performance" --width 1920 --height 1080 --warmup 60 --frames 300 --capture native.ppm
```

用 `--view aerial` 测试相机高出注视点 2.5 km 的斜俯视场景。
对比画质时，把画质改成 `--preset High`，另选截图路径再跑一次。两个版本用相同基准源码，各自编译着色器，
交替运行并核对地形就绪和最后一帧的绘制数。预热前，基准程序以零时间步等待地形加载完成。
等待超过 30 秒或计时期间重新加载地形，本轮会报错退出。场景超过帧槽容量时，先等待两个帧槽完成再扩容。

吞吐量包含模拟和最后的队列排空时间，不含启动、预热、屏幕呈现和图像回读。
`frame` 从模拟开始计到提交结束，包含等待帧槽的时间。`render cpu` 从等待结束后开始计时。
百分位数使用最近秩法。VMA 按内存堆报告当前分配量和预留量。
单独验收时设置 `LC1_VALIDATION=1`，计时前取消该环境变量。

### 性能回归测试

在同一台 Linux x86_64 机器上保持供电模式一致，关闭其他高负载程序，取消 `LC1_VALIDATION`。
两个命令都会在完整的 Release 构建目录启用 `BUILD_TESTING` 并编译四个 benchmark。
日常 `make` 和 CTest 不会运行计时场景。

```sh
make perf-baseline
# 检查 test-results/performance/latest.json 中的三轮样本后，确认采用候选值
cp test-results/performance/{proposed,baseline}.json
make perf
```

`make perf-baseline` 逐项取三轮中位数，只生成候选值。手动复制后，后续版本用 `make perf`
与同一份本机 baseline 比较。CPU、GPU、driver、benchmark 命令或源码、地图、01 存档、simulation 配置
或画质预设变化时，应选已验证的版本重新采样。其他资源也要保持可比。

Client 用 High、1920 × 1080 跑 `player`、`street`、`aerial`、`pan` 四个离屏视角，
各预热 60 帧、测量 300 帧，统计 frame、render CPU、simulation 和 GPU 的平均耗时、P95 和 P99。
Server 测 200、1,000、2,000 人战斗，10 万人口（新增 NPC 中 10% 行走），600 秒区域水文和
30 天经济事件。经济场景跳过商队赶路，计时排除每日汇总输出。这些场景不覆盖网络延迟和屏幕呈现。

某项耗时同时超过[脚本](scripts/performance.py)中的相对和绝对阈值时，只补跑该场景两次。
逐项取三轮中位数后仍有超限项，结果为 `FAIL`。环境或输入不匹配、样本无效、执行失败时为 `ERROR`。
两者都返回非零退出码。本机 `test-results/performance/` 下的 `latest.json` 和按时间归档的报告
保留各轮样本及确认的回归项，耗时单位为 ms。`other_cpu_cores` 估算每轮采样期间
其他任务平均占用的逻辑核数，供审核 baseline 时排查干扰，不参与回归判定。

### 可选配置

需要关闭测试构建或启用 AddressSanitizer 时，可在依赖安装后配置：

```sh
cmake --preset linux-x86_64-debug -DBUILD_TESTING=OFF
# 或在编译器和运行库支持时启用 ASan，默认关闭：
cmake --preset linux-x86_64-debug -Dlc1_enable_asan=ON
```

这些 CMake 选项会保存在当前构建树的缓存中；需要恢复时显式设置为相反值。

## CMake 约定

通用规则见 [CMake conventions](docs/technical-design/development/cmake-conventions.md)。
Toolchain 检查和 compiler options 位于 [cmake/CompilerOptions.cmake](cmake/CompilerOptions.cmake)。

- 根目录的 [CMakeLists.txt](CMakeLists.txt) 添加 [liblc1/](liblc1/CMakeLists.txt)
  和 [lc1/](lc1/CMakeLists.txt)，并配置 runtime symlink。源文件在所属 target 中显式列出。
  Shader 生成配置放在 [shaders/](shaders/)，第三方依赖的接入配置放在 [third-party/](third-party/)。
- 通过 `find_package` 或 `FetchContent` 提供的 CMake targets 链接依赖。
  Include 路径、编译宏和 flags 用 `target_*` 命令声明。实现所需的配置用 `PRIVATE`，
  target 和 consumers 都需要的用 `PUBLIC`，仅 consumers 需要的用 `INTERFACE`。
  共有的 toolchain 要求可在目录级设置，例如 UTF-8、大型 COFF object 和 ASan。
- 把生成文件声明为 custom command 的 outputs，并把生成规则接到使用这些文件的 targets 上。
  单独构建可执行文件的 target 时，也会生成它需要的文件，包括 shaders。
- 根配置在 `BUILD_TESTING` 开启时用 `add_subdirectory(tests)` 加载
  [tests/CMakeLists.txt](tests/CMakeLists.txt)。测试可执行文件默认和应用放在同一个 build 目录。
  CTest 在没有 `runtime/` 链接的 tests 构建目录中运行 `unit` 和 `integration` 用例。
  固定输入通过 `tests::fixtures` 读取。只有 `runtime` 用例使用应用的构建目录。
  GPU integration tests 用 `EXCLUDE_FROM_ALL` 声明，按需构建。

## 常见问题

- **Release 提示找不到 `spirv-opt` 或 `slang-glslang`**：Slang 安装不完整。
  部分 Fedora `shader-slang` 包缺少下游编译器组件，Debug 的 `-O0` 可能掩盖问题。
  使用完整发行包，并通过 `make SLANGC=/path/to/slangc BUILD_TYPE=Release` 指定；
  手动配置对应 `-DSLANGC_EXECUTABLE=/path/to/slangc`，路径会缓存到该构建树。
- **Debug 提示找不到验证层**：先确认从构建目录加载了 Conan 运行环境，再检查是否安装了验证层依赖。
- **缺少资源**：检查构建目录的 `runtime` symlink 和源码树中的资源文件。
  `game_config.asset_root` 指定运行时加载路径。
- **Windows 创建 symlink 失败**：用有权创建 symlink 的终端执行 CMake 配置。
- **CMake 报 preset 重复或引用失效**：检查生成的 `CMakeUserPresets.json`。
  修改 preset 生成规则后，应为其包含的每个平台和构建类型重新执行 Conan 安装。
- **需要清理**：`make clean` 删除整个 `build/`，包括所有平台产物和 Wine prefix。
  游戏当前使用的存档在源码树的 `runtime/server/saves/`。

CI 的平台覆盖、依赖安装策略和执行范围见 [CI 文档](docs/technical-design/development/ci.md)，具体命令以
[工作流](.github/workflows/ci.yml)为准。CI 构建与 CPU 测试不包含游戏启动和 GPU 渲染验证。
