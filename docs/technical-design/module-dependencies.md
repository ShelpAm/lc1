# 模块依赖图

本文帮助定位代码。箭头 `A → B` 表示 A 依赖 B，不表示所有权或调用顺序。
职责、每帧时序与生命周期以[代码边界](code-layout.md)为准；Vulkan 层内规则以[Vulkan 分层](vulkan-layers.md)为准。

## 构建目标

```mermaid
flowchart LR
    app["lc1 · lc1/"] --> game["lc1_game · game/"]
    game --> engine["lc1_engine · 平台、资源、场景、Vulkan"]
    app --> backend["imgui_backend"]
    game --> imgui["ImGui"]
```

这是实际链接目标的简图，不是每个头文件的完整依赖图。规则与表现仍在同一个游戏库中；
能无窗口运行 CPU 测试，不代表已经有独立的无图形依赖构建目标。具体源文件与第三方链接见
[CMakeLists.txt](../../CMakeLists.txt)，包配置见 [conanfile.py](../../conanfile.py)。

## 本地会话

```mermaid
flowchart TD
    app[Application] --> session[GameSession]
    app --> simulation[GameSimulation]
    session --> client[GameClient]
    connection["GameSimulation::Connection"] -. 实现 .-> client
    connection -. 借用 .-> simulation
    simulation --> world["GameWorld · 规则与快照"]
    session --> view["WorldPresentation · 世界表现"]
    session --> player["PlayerView · 控制意图与相机"]
    session --> ui[GameUi]
    session --> music[MusicBrowser]
    simulation --> snapshot[WorldSnapshot]
    client --> snapshot
    view --> snapshot
    ui --> snapshot
    ui -. 借用 .-> view
    ui -. 借用 .-> player
    ui -. 借用 .-> music
    player --> controller["PlayerCharacterController · 输入解释"]
    controller --> intent["CharacterIntent · 一帧期望"]
    ai["AiCharacterController · 巡逻/伴随"] --> intent
    intent --> character[Character]
    world --> ai
    world --> character
    character --> motion["CharacterMotion · 碰撞与重力"]
    motion --> collision["WorldCollision · 静态碰撞查询"]
    collision --> continent
    world --> continent[Continent]
    world --> dialog[DialogSystem]
    world --> save["Save / SerializedWorld"]
    view --> env[Environment]
    view --> actor[CharacterPresentation]
    view --> item[ItemPresentation]
    view --> trees[TreePresentation]
    view --> ore[OrePresentation]
    trees --> item
    trees --> models
    ore --> item
    view --> fx[ParticleSystem]
    actor --> fx
    actor --> item
    actor --> models[ModelResources]
    item --> models
    env --> defs[EnvironmentDefinition]
    soundscape --> defs
    view --> audio_presentation[AudioPresentation]
    audio_presentation --> soundscape[Soundscape]
    audio_presentation --> audio["AudioContext · 由 AudioPresentation 拥有"]
    music --> audio
```

玩家和 AI 都只产生 `CharacterIntent`；`Character::update(delta, continent)` 统一调用控制器，决定动作能否执行、速度和
最终位置。`CompanionOrder` 是 `AiCharacterController` 的模式状态，由 `Party::command` 校验并下达，
并由存档恢复；`Character` 只通过控制器查询它，不再自己实现跟随。世界按玩家绑定拥有输入值并装配 `PlayerCharacterController`，会话通过绑定句柄提交输入。世界统一通过角色更新控制器；身份边界见[玩家与多人模拟](players.md)。

游戏实现位于 `liblc1/include/lc1/game/` 与 `liblc1/src/game/`，按 `character/`、`player/`、`world/`、
`physics/`、`continent/`、`party/`、`dialog/`、`session/`、`ui/`、`camera/` 功能域组织。
`game/actions.*` 是游戏动作层，`lc1/platform/input.hpp` 是设备/模板路由层。
输入解析、更新顺序以及对象间借用见[代码边界](code-layout.md)；角色、对话、存档分别由
[角色](character.md)、[对话](dialog.md)、[存档](save-data.md)文档说明。网络架构是未来方向，
图中均为本地原型对象。

## 渲染与呈现

```mermaid
flowchart TD
    app[Application] --> presentation["presentation · 帧循环与交换链"]
    app --> render["render · Renderer 与 RenderGraph"]
    presentation --> resources["resources · GPU 资源与命令"]
    render --> resources
    presentation --> core["core · 设备与分配器"]
    render --> core
    resources --> core
```

呈现与渲染由 Application 组合，不互相依赖。四层目前同属 `lc1_engine`，目录与头文件根目录
没有提供独立构建隔离。通道执行关系见 [RenderGraph](render-graph.md)，不是上述模块依赖箭头。

## 容易误读的边界

- `Model` 负责 CPU 导入和预处理，`GpuModel` 负责上传全部网格并持有运行时资源；两者均在 `scene/`，整个目录仍包含 GPU 依赖。
- `scene::Transform` 与相机可以用于 CPU 逻辑；`scene::Object` 则借用 GPU 网格与材质并生成 `DrawItem`。
  因此整个 `scene/` 不是无渲染依赖的数据层。
- 主游戏循环与离屏录制统一向 Renderer 提供持久 `scene::Scene` 与显式相机；Scene 保存灯光与网格实例，Renderer 注册时生成帧快照，所有权见[资源管理](resources.md#持久渲染场景)。
  `ModelDefinition` 保存节点层级和动画片段，`Model` 借用 GPU 资产并持有独立的 `ModelState`。节点动画、挂点与蒙皮见[模型资源与实例](resources.md#模型资源与实例)。
- 游戏资源由表现对象直接构造和持有，模型与纹理缓存也归表现对象管理；借用约束见[资源管理](resources.md)。

构建、生成 shader、复制运行数据和测试的操作见[构建指南](../../BUILD.zh-cn.md)；
地图离线生成链见[地图工具](map/README.md)。完整专题入口见[文档导航](../README.md)。
