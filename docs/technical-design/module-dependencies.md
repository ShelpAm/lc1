# 模块依赖图

## 运行时总览

[Application](../../lc1/application.cpp) 创建本地会话，主线程按帧更新表现。`GameServer` 在独立进程中运行，模拟线程按固定步长推进世界。箭头沿数据和请求的传递方向。

```mermaid
flowchart TB
    A["Application · Client"]
    A -->|InputState| S

    S["GameSession · 主线程每帧"]
    S -->|ClientInput| C["GameClient"]
    C -->|插值后的快照| S
    S -->|本帧快照| V["PlayerView · GameUi<br/>WorldPresentation"]
    V -->|Camera · UI · Scene| R["Renderer · ImGuiLayer<br/>RenderGraph"]
    R -->|CommandBuffer| F["FrameLoop · Swapchain"]

    T["GameSimulation<br/>Worker · 1× 时 15 Hz"]
    T -->|固定步长更新| W["GameWorld<br/>角色 · AI · 战斗 · 队伍<br/>经济 · 商队 · 建造 · 地形"]

    C -->|TCP 输入| N["GameServer · Connection"]
    N -->|按 PlayerId 提交| T
    T -->|WorldSnapshot| N
    N -->|TCP 快照| C

    classDef host fill:#283950,stroke:#283950,color:#fff
    classDef client fill:#e8f2ff,stroke:#4776ae,color:#163660
    classDef sim fill:#e3f6ec,stroke:#268267,color:#104838
    class A host
    class S,C,V,R,F client
    class T,W,N sim
```

图中的 15 Hz 来自 [simulation.yaml](../../runtime/server/simulation.yaml) 的 `world.tick_rate`，对应 1× 倍速下的目标频率。玩家挖掘和建造走 `ClientInput`。调速和地形调试接口仅供 Server 端调用。

- **会话**　[对象归属](#本地会话) · [输入与快照](#输入与快照) · [存读档](#存读档)
- **模拟**　[世界更新](#世界更新) · [角色与战斗](#角色与战斗) · [市场与商队](#市场与商队) · [玩家建造](#玩家建造)
- **表现**　[世界表现](#世界表现) · [相机与音频](#相机与音频) · [帧录制](#帧录制)
- **依赖**　[Vulkan 分层](#渲染与呈现) · [构建目标](#构建目标) · [代码边界](code-layout.md)

## 本地会话

实线表示持有，虚线表示通信或借用。[GameSession](../../liblc1/include/lc1/game/session/game-session.hpp) 通过 [GameClient](../../liblc1/include/lc1/game/session/game-client.hpp) 访问绑定玩家的数据。

```mermaid
flowchart TB
    app[Application] --> session[GameSession]
    entry["lc1-server"] --> server[GameServer]
    server --> simulation[GameSimulation]
    session --> local["PlayerView · GameUi<br/>WorldPresentation · MusicBrowser"]
    session --> snapshot["WorldSnapshot<br/>本帧的表现数据"]
    session --> client[GameClient]
    client -. TCP .-> server
    server --> connection["GameSimulation::Connection"]
    connection -. 借用 .-> simulation
    simulation --> world[GameWorld]
    client --> pair["WorldSnapshot<br/>最近收到的两个 tick"]
    client --> assets["本地 Continent · DialogCatalog"]
    world --> content["Continent · DialogCatalog"]
    classDef clientSide fill:#e8f2ff,stroke:#4776ae,color:#163660
    classDef sim fill:#e3f6ec,stroke:#268267,color:#104838
    class app,session,local,snapshot,client,pair,assets clientSide
    class server,connection,simulation,world,content sim
```

[Application::make_session](../../lc1/application.cpp) 收到本人的角色绑定后，把 `GameClient` 交给会话。Client 和 Server 各自持有只读内容，见[生命周期与资源](code-layout.md#生命周期与资源)。

## 输入与快照

[GameSession::update](../../liblc1/src/game/session/game-session.cpp) 先取本帧快照，再解析输入。下面跟踪一次输入，直到玩家能从后续快照中看到消费确认。

```mermaid
sequenceDiagram
    participant S as GameSession
    participant C as GameClient
    participant N as GameServer
    participant T as GameSimulation
    participant W as GameWorld
    S->>C: presentation_snapshot()
    C-->>S: 本帧 WorldSnapshot
    S->>S: 解析输入，更新相机、场景和 UI
    S->>C: send(ClientInput)
    C-->>S: 返回输入序号
    C->>N: TCP 发送输入
    N->>T: 按绑定的 PlayerId 合并输入
    Note over T,W: 下一次尚未开始的 tick
    T->>W: update(固定步长, 玩家输入与请求)
    T->>T: capture_world，发布快照与输入确认
    T->>N: 通知新快照可用
    N->>C: 筛选玩家记录，编码并发送 Delta
    Note over S,C: 新快照解码后的某一帧
    S->>C: presentation_snapshot()
    C->>C: interpolate_world
    C-->>S: 表现快照含 input_sequence 和 input_tick
```

[GameInputRouter](../../liblc1/include/lc1/game/actions.hpp) 将设备的 `InputState` 解析为动作。`PlayerView` 提供视角输入，`PlayerCharacterController::read_input` 生成 `PlayerControls`，会话再将装备和丢弃请求一起打包。切换角色单独调用 `transfer_control`。

[GameClient](../../liblc1/src/game/session/game-client.cpp) 在读取时对最近收到的快照做[插值](../../liblc1/src/game/world/world-snapshot.cpp)。角色位置等连续量可以插值，背包与输入确认取最新完成的 tick。其他玩家的 `PlayerSnapshot` 只保留角色绑定。详见[输入](input.md)和[玩家与多人模拟](players.md)。

## 存读档

[Server 入口](../../lc1/server.cpp)根据配置解析启动槽位。`GameServer` 读取 [Save](save-data.md)，再创建 `GameSimulation`。Client 不持有存档路径。当前协议没有存读档指令，退出时不会自动保存。

## 世界更新

[GameSimulation::run](../../liblc1/src/game/session/game-simulation.cpp) 先处理控制权转移、调试地形编辑和时钟，再调用 [GameWorld::update](../../liblc1/src/game/world/game-world.cpp)。图中按一个 tick 的执行顺序排列。

```mermaid
flowchart TB
    input["玩家输入 · 社交请求 · 编队命令"]
    input --> schedule["schedule_characters<br/>选择本次更新的角色"]
    schedule --> decide["decide_characters<br/>感知、编队与角色决策"]
    decide --> execute["execute_characters<br/>移动、碰撞与动作"]
    execute --> hits["推进障碍物与箭矢<br/>结算近战和采集，中断受击者对话"]
    hits --> market["settle_market_visits → settle_calendar<br/>到站交易、住宿与日历事件"]
    market --> interact["process_interactions → construct<br/>按玩家处理交互，再推进施工"]
    interact --> finish["水文 → 服役合同 → DialogSystem"]
    finish --> publish["GameSimulation 发布 WorldSnapshot"]
    classDef sim fill:#e3f6ec,stroke:#268267,color:#104838
    class schedule,decide,execute,hits,market,interact,finish sim
```

远处居民可以分批决策，远行队伍还可整队推进。调度条件见 [Simulation LOD](simulation/simulation-lod.md#当前调度)，跨线程交换见[固定步长模拟](code-layout.md#固定步长模拟与线程交换)。

## 角色与战斗

[GameWorld](../../liblc1/src/game/world/game-world.cpp) 先让参与决策的角色基于移动前的姿态生成 `CharacterIntent`，收齐后再执行。下图跟踪参与局部战斗的角色。

```mermaid
flowchart TB
    controls[PlayerControls] --> player[PlayerCharacterController]
    orders["Party::command<br/>Follow · Wait"] --> ai[AiCharacterController]
    sense["感知 · 编队 · 战斗决策"] --> ai
    player --> intent["Character::decide<br/>CharacterIntent"]
    ai --> intent
    intent --> actor["Character::execute"]
    actor --> motion["CharacterMotion<br/>移动与重力"]
    motion -->|查询| collision["WorldCollision<br/>Continent · Terrain · 障碍物"]
    actor --> attacks["攻击动作 · 放箭"]
    attacks --> hit["GameWorld<br/>update_arrows → resolve_attacks"]
    classDef sim fill:#e3f6ec,stroke:#268267,color:#104838
    class player,ai,intent,actor,motion,collision,attacks,hit sim
```

[Party::command](../../liblc1/src/game/party/party.cpp) 校验队长和成员身份后，把 `CompanionOrder` 交给 AI controller 保存。[Character](../../liblc1/src/game/character/character.cpp) 推进动作和[运动](physics.md)，世界按移动后的状态结算[箭矢](../../liblc1/src/game/world/archery.cpp)和[近战](../../liblc1/src/game/world/melee.cpp)。详见[角色与控制](character.md)。

## 市场与商队

商队到站和市场日结由不同事件触发。两者都会改变商户背包里的实际库存，报价随库存变化。

```mermaid
flowchart TB
    patrol[PatrolAiCharacterController] -->|到站| visit[settle_market_visits]
    visit -->|可交易的商队| trade[trade_caravan]
    calendar[settle_calendar] --> campaign[advance_campaign]
    campaign -->|跨午夜且启用本地经济| day[market_day]
    day -->|生产、加工、居民购买| stock["商户背包 · 库存与货币"]
    trade -->|装卸货物| stock
    stock -->|库存参与定价| price[trade_price]
    price -->|当前报价| view["玩家的 CampaignView"]
    price -->|与已知行情比较| plan["商队选货与路线"]
    plan --> next["出发或等待下次交易"]
    classDef sim fill:#e3f6ec,stroke:#268267,color:#104838
    class visit,trade,campaign,day,stock,price,plan,next sim
```

[到站结算](../../liblc1/src/game/world/southfield.cpp) 排在移动与命中之后。controller 报告到站，由 [GameWorld](../../liblc1/src/game/world/caravan.cpp) 执行交易并决定后续行程。[市场日结](../../liblc1/src/game/world/economy.cpp) 由 [advance_campaign](../../liblc1/src/game/world/campaign.cpp) 触发。

## 玩家建造

以玩家放下蓝图、交木材、敲击施工为例。UI 预览和模拟共用 `check_placement`，最终放置取决于执行时的世界状态。

```mermaid
flowchart TB
    panel["GameUi::construction_panel<br/>选址与预览"] -->|PlayerControls.build| build["GameWorld::construct"]
    build -->|确认放置| site["BuildSite · 工地"]
    wood["玩家交付木材"] -->|限制可完成的工时| site
    work["玩家敲击 · 队员帮工"] -->|累计工时| site
    site -->|工地与进度| snapshot["WorldSnapshot.sites"]
    snapshot --> view["WorldPresentation<br/>标线、材料与建筑部件"]
    site -->|完工且占地无人马| sync["sync_structures"]
    sync --> boxes["Terrain · 建筑碰撞体"]
    boxes --> collision[WorldCollision]
    site -->|保存时| save["session.yaml"]
    classDef client fill:#e8f2ff,stroke:#4776ae,color:#163660
    classDef sim fill:#e3f6ec,stroke:#268267,color:#104838
    class panel,view client
    class build,site,sync,boxes,collision sim
```

[预览](../../liblc1/src/game/ui/construction-ui.cpp)、[施工](../../liblc1/src/game/world/construction.cpp)和[场景实例](../../liblc1/src/game/world/construction-presentation.cpp)按工地 ID 对应。离开可见范围时，表现层移除实例，工地进度仍由世界保存。拆除、地基与恢复见[动态建筑](construction.md)。

## 世界表现

[WorldPresentation](../../liblc1/src/game/world/world-presentation.cpp) 持有一份持久的 `scene::Scene`。各组件使用本帧快照更新其中的实例，Renderer 从 Scene 取本帧绘制数据。

```mermaid
flowchart TB
    state[WorldSnapshot] --> view[WorldPresentation]
    view --> actors["CharacterPresentation<br/>角色、装备与动画"]
    view --> land["ContinentView<br/>地形与水体"]
    view --> objects["TreePresentation · OrePresentation<br/>ItemPresentation · 玩家建筑"]
    view --> env["Environment · ParticleSystem<br/>光照、天气与特效"]
    actors --> scene["scene::Scene"]
    land --> scene
    objects --> scene
    env --> scene
    scene -->|灯光与绘制列表| renderer[Renderer]
    classDef client fill:#e8f2ff,stroke:#4776ae,color:#163660
    class view,actors,land,objects,env,scene,renderer client
```

`CharacterPresentation` 先选择动画，Scene 统一推进一次，再由角色表现层修正姿态、更新挂点和光源。角色、树木和矿体通过 `ItemPresentation` 复用物品模型，`ModelResources` 缓存模型与纹理。见[模型资源与实例](resources.md#模型资源与实例)。

## 相机与音频

第一人称相机读取动画完成后的眼部挂点，第三人称和斜俯视相机在场景更新前就定位。两条路径都用最终相机更新 listener。

```mermaid
flowchart TB
    pose["本帧角色姿态"] -->|第一人称| eye["CharacterPresentation<br/>动画后的 Eyes 挂点"]
    eye --> camera["PlayerView · Camera"]
    pose -->|第三人称或斜俯视| camera
    camera -->|位置与朝向| audio[AudioPresentation]
    world[WorldPresentation] -->|持有| audio
    env["EnvironmentDefinition"] -->|音源与区域| sound[Soundscape]
    sound -->|环境音混音参数| audio
    audio -->|持有| context["OpenAL · AudioContext"]
    music[MusicBrowser] -. 借用 .-> context
    classDef client fill:#e8f2ff,stroke:#4776ae,color:#163660
    class eye,camera,world,audio,sound,music,context client
```

[GameSession](../../liblc1/src/game/session/game-session.cpp) 协调相机与 listener。[AudioPresentation](../../liblc1/include/lc1/game/world/audio-presentation.hpp) 持有 [Soundscape](../../liblc1/src/game/world/soundscape.cpp) 和 OpenAL context，`MusicBrowser` 在 context 之前销毁。

## 帧录制

[FrameLoop](../../liblc1/include/lc1/vk/presentation/frame_loop.hpp) 负责等待、获取图像、提交和呈现。[Application](../../lc1/application.cpp) 传入录制回调，在回调里组合世界渲染和 ImGui。

```mermaid
sequenceDiagram
    participant A as Application
    participant F as FrameLoop
    participant R as 录制回调
    participant G as RenderGraph
    A->>F: draw_frame(swapchain, record)
    F->>F: 等待 frame slot，获取图像
    F->>R: record(command_buffer, frame, target)
    opt 人物或物品预览可见
        R->>R: 先录制离屏预览
    end
    R->>G: Renderer 注册场景 passes
    R->>G: ImGuiLayer 追加 UI pass
    R->>G: compile()，再 execute(command_buffer)
    R-->>F: 录制回调返回
    F->>F: submit2 → presentKHR
    F-->>A: FrameResult
```

上图是正常出帧路径。交换链重建见 [Vulkan 帧循环](vulkan-minimal.md)，pass 依赖和资源同步见 [RenderGraph](render-graph.md)。

## 渲染与呈现

以下两张图中，箭头 `A → B` 表示 A 依赖 B。Vulkan 层内规则见 [Vulkan 分层](vulkan-layers.md)。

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

## 构建目标

```mermaid
flowchart LR
    server["lc1-server"] --> sim["lc1_server · 监听与模拟"]
    sim --> world["lc1_world · 规则、存档、协议"]
    world --> core["lc1_core · CPU 数据与校验"]
    client["lc1-client"] --> game["lc1_game · Client、表现和 UI"]
    game --> world
    game --> engine["lc1_engine · 窗口、渲染、音频"]
    engine --> core
    client --> backend["imgui_backend"]
    game --> imgui["ImGui"]
```

`make build-server` 使用独立的 Conan 和 CMake 配置，只构建图中 Server 可达的目标。
完整构建共享 `lc1_world` 和 `lc1_core`。源文件与链接关系见
[liblc1/CMakeLists.txt](../../liblc1/CMakeLists.txt)，包配置见 [conanfile.py](../../conanfile.py)。

## 容易误读的边界

- `Model` 负责 CPU 导入和预处理，`GpuModel` 负责上传全部网格并持有运行时资源；两者均在 `scene/`，整个目录仍包含 GPU 依赖。
- `scene::Transform` 与相机可以用于 CPU 逻辑；`scene::Object` 则借用 GPU 网格与材质并生成 `DrawItem`。
  因此整个 `scene/` 不是无渲染依赖的数据层。
- 主游戏循环与离屏录制统一向 Renderer 提供持久 `scene::Scene` 与显式相机；Scene 保存灯光与网格实例，Renderer 注册时生成帧快照，所有权见[资源管理](resources.md#持久渲染场景)。
  `ModelDefinition` 保存节点层级和动画片段，`Model` 借用 GPU 资产并持有独立的 `ModelState`。节点动画、挂点与蒙皮见[模型资源与实例](resources.md#模型资源与实例)。
- 游戏资源由表现对象直接构造和持有，模型与纹理缓存也归表现对象管理；借用约束见[资源管理](resources.md)。

构建、生成 shader、复制运行数据和测试的操作见[构建指南](../../BUILD.zh-cn.md)；
地图离线生成链见[地图工具](map/README.md)。完整专题入口见[文档导航](../README.md)。
