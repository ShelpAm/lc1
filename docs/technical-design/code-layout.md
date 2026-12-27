# 应用、游戏与引擎的代码边界

`lc1-server` 和 `lc1-client` 分别编译、独立运行。[构建目标图](module-dependencies.md#构建目标)列出共享库和两端各自的依赖。
应用源码位于 `lc1/`，库代码整体位于 `liblc1/`。各目录维护自己的 `CMakeLists.txt`。
游戏类型沿用现有 `lc1` 命名空间；渲染场景类型使用 `lc1::scene`，应用入口使用 `lc1::app`。
模块依赖概览见 [模块依赖图](module-dependencies.md)。

| 位置 | CMake 目标 | 职责 |
|---|---|---|
| `lc1/main.cpp` | 两端共用 | 统一处理退出信号和异常，链接时选择各自的 `lc1::app::run()` |
| `lc1/server.cpp` | `lc1-server` | 读取世界配置、启动 Server、处理退出 |
| `lc1/application.*` | `lc1-client` | 窗口和 Vulkan 生命周期、输入接入、交换链和每帧调度 |
| `liblc1/include/lc1/game/`、`liblc1/src/game/` | `lc1_world`、`lc1_server`、`lc1_game` | 共享世界数据与规则、Server 模拟与监听、Client 表现与输入 |
| `game/debug/pbr-showcase.*`，分别位于上述头文件和源码目录 | `lc1_pbr_tests` | GPU 测试用 PBR 展示 |
| `liblc1/include/lc1/platform/`、`liblc1/src/platform/` | `lc1_engine`、`lc1_core` | 窗口由 Client 持有。通用输入数据不依赖 GLFW。 |
| `scene/`、`vk/` 及资源模块 | `lc1_core`、`lc1_engine` | CPU 数据和校验在 `lc1_core`，渲染与音频在 `lc1_engine` |

`liblc1/include/lc1/game/` 与 `liblc1/src/game/` 使用相同的功能域子目录，便于按“要改哪个玩法”而不是
按“controller/view/model”定位文件：

| 目录 | 职责 |
|---|---|
| `character/` | `Character`、`CharacterIntent`、`CharacterController`、AI base 与具体 controller、装备、武器 |
| `ai/` | 共享的 `AiContext`、选敌、交战决策、近战 Utility 评分和远程瞄准。世界侧的感知查询见 `world/perception.cpp` |
| `player/` | 玩家动作到 intent 的解析、第一人称/斜视角状态与玩家相机跟随 |
| `camera/` | 可复用的地图/斜视角相机算法，不读取输入、不拥有角色 |
| `physics/` | 角色运动求解、静态碰撞查询、运动配置与重力常量；碰撞规则见[角色物理](physics.md) |
| `terrain/` | 三维 Density Field、稀疏编辑、结构支撑、地表和地下水流、表面提取，见[大陆设计](continent.md#可编辑地形) |
| `continent/` | 大陆数据与地理查询、布局/原型/生成数据、地形绘制 |
| `party/` | 队伍、阵营、命令和[阵型几何](../game-design/party.md#编队操作)。GameWorld 在移动前根据命令与敌情设置 AI 目标，GameUi 使用同一套几何计算预览。 |
| `dialog/` | 对话脚本、单场会话、入口规则与冷却 |
| `world/` | `GameWorld` 通过 [marches.cpp](../../liblc1/src/game/world/marches.cpp) 调度远行队伍，管理[首次砍伐后的地图树](../game-design/resources/wood.md#斧头砍伐与倒木)、装配与更新、从运行对象生成存档记录、`WorldPresentation`、可交互对象 |
| `session/` | `GameSession` 主线程协调、`GameSimulation` 固定步长线程、`Save` 的 YAML 读写、版本迁移和记录校验 |
| `ui/` | 会话内 ImGui 界面与音乐浏览器 |
| `debug/` | GPU 测试用 PBR 展示、demo AI 和[十万人试玩](simulation/simulation-lod.md#十万人试玩)的人口生成 |
| `actions.hpp/.cpp` | 游戏自己的动作、context 和默认绑定；设备层是 `lc1/platform/input.hpp` |

`actions.hpp` 没有单独建目录：它只有一组小接口，但必须和引擎的 `lc1/platform/input.hpp` 明确区分。
引擎头文件只有 `InputState`、`Key` 和模板 `BasicInputRouter`；游戏的 `GameAction`、
`GameInputContext`、`GameInputRouter` 和 `default_game_bindings()` 都在 `game/actions.*`。

`vk/` 内部分为 `core`、`resources`、`presentation`、`render`；呈现与渲染各自依赖底层
资源，由应用组合。目录职责与依赖约定见 [Vulkan 代码分层](vulkan-layers.md)。

## 类型命名

先看调用方要表达的概念。动画片段用 `AnimationClip`，播放进度用 `AnimationPlayback`。
`DialogScript` 表示可复用的对话脚本，`Dialog` 表示正在进行的交谈。
`ResourceStack` 表示某种物品及其数量。仅凭数据能否共享，无法决定类型名。

当同一个概念确实需要区分共享定义和独立状态，又没有更清楚的领域名称时，使用 `XDefinition` 和 `XState`。
例如 `ModelDefinition` 保存节点层级与动画片段，`ModelState` 保存每个场景模型独立的姿态、播放进度和显示设置。
调用方通过 `Model` 访问资产和状态。`Character` 与 `Recipe` 保持各自的完整语义，无需为命名拆类。
完整对象通过 composition 组合定义与状态，不继承定义。对象可以持有或借用定义，借用期间定义必须保持有效。

## 声明与实现

普通非模板函数（包括访问器、构造函数和辅助函数）的实现放在对应 `.cpp`，头文件保留声明、
类型定义和必要依赖。模板及 `constexpr`/`consteval` 定义仍保留在头文件中；
类内 `= default` 与 `= delete` 保持原位，避免改变平凡性和特殊成员语义。
普通函数的推导返回类型在拆分时写为等价显式类型；默认参数和调用点默认 `source_location`
保留在声明处。引擎和游戏新增源文件分别登记在原有 CMake 目标，不改变依赖方向和资源所有权。

## 本地会话的职责

`GameSession` 协调输入、表现和 UI，通过 `GameClient` 读写绑定玩家的数据。
模拟和表现分别编入 `lc1_server` 和 `lc1_game`，通过 [TCP](simulation/network-sync.md) 交换数据。身份、绑定和观察者约定见[玩家与多人模拟](players.md)。

| 对象 | 职责与边界 |
|---|---|
| `GameWorld` | 按存档标识和内容版本加载并拥有大陆、Terrain、Hydrology、势力、装备、武器、队伍、角色、角色控制器和 `DialogSystem`；装配世界、推进规则、生成存档快照；不依赖 Window、ImGui、音频或 Vulkan |
| `GameSimulation` | 独占 `GameWorld`，以配置的固定步长推进规则，接收输入消息、发布不可变快照并处理存档快照请求 |
| `GameServer` | 持有模拟和 TCP listener，按连接绑定玩家、收取输入、发送快照 |
| `GameClient` | 通过 TCP 提交输入和控制权请求，持有本地大陆、对话目录和收到的快照，按渲染时间采样 |
| `WorldPresentation` | 读取主线程的 `WorldSnapshot` 和只读大陆和对话目录，拥有地形/角色/武器 GPU 资源、字体、持久 Scene，并拥有 AudioPresentation；更新场景实例、灯光并生成世界文字 |
| `PlayerView` | 管理视角切换和输入交接，持有相机并分派给当前视角的控制器 |
| `GameUi` | 菜单、调试面板、角色面板和 HUD。向会话返回玩家命令、退出请求和本地表现设置 |
| `Soundscape` | 纯 CPU 的环境声音描述与混音规则，给出 clip、位置、gain 和 reference distance；不持有 OpenAL 对象 |
| `AudioPresentation` | 由 WorldPresentation 持有，拥有 Soundscape、audio context/listener、环境音源和警钟音源，将逻辑声音状态提交给 OpenAL |
| `MusicBrowser` | 音乐目录、文件浏览 UI、播放状态与音源；借用 `AudioPresentation` 的音频 context |
| `GameSession` | 读取输入、按焦点/context/ImGui capture 门控、协调各阶段、直接设置窗口标题和光标捕获，并向 Application 提供退出状态和表现数据 |

`Character` 位于 `game/character/character.*`，内部唯一的 `scene::Transform` 保存脚底位置和身体朝向。
它不保存 Scene 或模型实例借用。[角色组件](character.md#数据归属)推进近战轨迹、拉弓和扣箭。`GameWorld` 在 `world/melee.cpp` 结算近战与采集，在 `world/archery.cpp` 处理 AI 瞄准、箭矢飞行和命中，通过 `WorldSnapshot` 发布在途箭矢和拉弓状态。`Party` 管理成员、招募、命令和[服役合同](dialog.md#士兵服役)。`GameWorld` 按世界日历经过的小时数推进各队结算。

`GameSession` 在创建会话时把 `game_config.presentation_root` 传给 `WorldPresentation`。配置目录默认是 [runtime/client/presentation](../../runtime/client/presentation)。每次创建会话时读取一次，运行时调整不会写回 YAML 或存档。

| 配置 | 用途 |
|---|---|
| [maps.yaml](../../runtime/client/presentation/maps.yaml) | `EnvironmentDefinition` 根据大陆 ID 选择[环境、区域、光源和特效位置](lighting.md#地图环境)，解析地标并保存音源定义 |
| [effects.yaml](../../runtime/client/presentation/effects.yaml) | `ParticleSystem` 持有火把、炉火和烟雾参数，汇集角色、建筑和地图效果后，分别调用 `Scene::set_fires` 和 `Scene::set_particles` |
| [items.yaml](../../runtime/client/presentation/items.yaml) | `ItemPresentation` 按资源编号装配[物品模型](resources.md#物品模型)，维护掉落物实例并生成预览 |
| [buildings.yaml](../../runtime/client/presentation/buildings.yaml) | `BuildingModels` 按地基放置[建筑模型](resources.md#建筑模型)，并装配水车 |
| [trees.yaml](../../runtime/client/presentation/trees.yaml) | [野外树木](resources.md#野外树木)与砍伐共用站立模型。`TreePresentation` 分别解析倒树、树桩和各段的动画与挂点 |

`OrePresentation` 管理矿体和掉落实例。木段和矿体缩放使用 `ItemPresentation` 加载的实际模型尺寸。
`WorldPresentation` 持有这些组件和 `CharacterPresentation`。所有组件都使用同一个持久 Scene。
`ModelResources` 持有模型和纹理，生命周期覆盖 Scene 和借用它们的组件。角色同步完成后，
`CharacterPresentation` 选择动画，Scene 统一推进一次，再由角色表现层应用姿态修正、更新装备挂点和手持光源。
`Environment` 根据 Snapshot 的时间计算日照，不维护时钟。它持有的只读 `EnvironmentDefinition` 比借用音源和区域的 `Soundscape` 长寿。

WorldPresentation 向 AudioPresentation 转交最终相机、音量和城防警情。
Soundscape 根据音源定义和 listener 位置生成 ambience，AudioPresentation 负责文件解码、OpenAL source/listener、总音量和资源生命周期。
循环环境音使用会话期固定的 emitter，
数量和顺序在 Soundscape 构造后不变；AudioPresentation 按对应顺序持有 source，每帧只更新位置与 gain，不重新加载或开始播放。
wind 跟随 listener，hammer 与 bell 固定在地图地标；离开村庄时整体淡出。原有音量曲线和混音参数保持不变。

独立的单次警钟由 [maps.yaml](../../runtime/client/presentation/maps.yaml) 的 `alarm` 配置，音效由[村庄音效脚本](../../scripts/generate-village-audio.py)生成。Soundscape 与[城防 HUD](input.md#建造与城防)共用最近警情。该防区有已完工且正在报警的警钟时，在钟架位置播放一次。调查时保持安静；同一警报升级为破墙、退守，或玩家离开再返回，均不重复播放。

source 保持 buffer 存活，并先于 context 销毁；MusicBrowser 也必须先于 AudioPresentation 销毁。
逻辑描述不进入存档，也不包含尚未实现的脚步或战斗 sound event。
`tests/soundscape.cpp` 分别验证纯 CPU 混音行为和 OpenAL null backend 的加载、共享 context、播放、停止与重新构造；后者不代表实际听感验证。

`WorldPresentation::update()` 将快照中的角色变换提交给持久 Scene 的渲染实例，玩家是角色集合的一员，不重复追加。返回值沿用 `ContinentView::stream()` 的语义，表示当前焦点的 LOD 和上传是否已完成。游戏正常逐帧推进，固定场景的测试可等待加载完成后再比较视角。
Application 通过 `GameSession::world()`、`world_presentation()`、`player_view()` 和 `ui()` 的只读引用
查询各自的数据；`world()` 返回本帧的 `WorldSnapshot`，不暴露模拟线程的世界。快照内容在下一次会话更新时替换。会话协调每帧更新并提供宽高比设置入口，
不为每个子对象查询重复提供转发方法。

角色与武器的模型、节点和材质由对应 YAML 记录指定，相同配置共享 GPU 资源；
玩家和 NPC 的已装备近战武器跟随各自模型的持握挂点，
素材路径及动画行为见[角色文档](character.md#本地模型试用)。CPU 几何在上传后释放；Scene 为每个角色拥有独立的 `ModelState`；
`CharacterPresentation` 保存角色 ID 到角色/武器场景实例的关联；`Character` 处理挥砍 intent 并发布攻击序号；
`CharacterPresentation` 装配模型、设置初始待机动画并提交角色世界变换，Scene 推进动画、查询挂点并展开 DrawItem；角色仍是玩法变换的唯一权威。
模型与实例的索引及借用约定见[资源文档](resources.md#模型资源与实例)。`scene::Object` 仍可用于其他渲染场景，不再是角色世界姿态的所有者。

CPU 侧的 `game/debug/world-setup.*` 装配示例内容。[试玩人口生成](../../liblc1/src/game/debug/population-demo.cpp)仅由带标记的存档启用，使用地图出生点，选角前即可完成。
`GameWorld` 同时持有可编辑的 `Terrain`。只有 simulation 线程写入，`WorldSnapshot` 共享不可变的地形数据，主线程的相机与 `ContinentView` 使用同一版。

`GameWorld` 直接拥有 `Continent`，按存档标识加载地图，接受可选的出生点相对碰撞体。示例及 ambient controller 由具体 factory 装配 route、arrival radius 和 resume position；不经过 `WorldSetup` / `PatrolSetup` 中间对象。角色与 ambient route 的绑定见[存档格式](save-data.md#会话-sessionyaml)。

`GameWorld` 在 `advance_campaign` 跨午夜时调用 [economy.cpp](../../liblc1/src/game/world/economy.cpp) 结算各市场的用工、生产和居民购买。商户持有真实库存，市场视图和商队通过同一套 `trade_price` 取得报价。

商队的 controller 只报告到站事件。`GameWorld` 在移动和命中结算后依次处理交易，在 [caravan.cpp](../../liblc1/src/game/world/caravan.cpp) 更新[商人掌握的行情与在途货物](save-data.md#角色-charactersyaml)，按路网生成下一趟行程并通过 `Party` 招募护卫。
游戏启动与读档均使用普通大陆。PBR 展台的碰撞、灯光、模型和动画只由测试显式装配，见[独立展示测试](lighting.md#pbr-独立展示测试)。
`GameWorld` 的对话目录路径由外部调用方显式传入，构造函数不提供默认参数。
展示绘制和碰撞共用 `showcase_blocks()`；原 `PbrShowcase::spawn_blocks()` 转发该 CPU 数据入口。

模板在 `characters.yaml` 中指定每个角色的起始位置、背包容量和物资。加载任何槽位时都使用角色记录中的实际数量。[存档格式](save-data.md)

`DialogCatalog` 拥有 YAML 内容和状态入口规则，`Dialog` 表示一场交流，`DialogSystem` 管理
并发会话、NPC 发起和冷却。`GameWorld` 负责对话参与者注册、按玩家处理交互、向 AI 提供对话伙伴；AI 控制器决定对话期间的行为；
测试菜单状态和输入时，`GameUi` 可以直接接收 `Language` 和 `Translations`，无需读取或保存用户设置。
游戏会话继续通过设置文件选择语言并加载对应的翻译。

`WorldPresentation` 和 `GameUi` 通过同一份 [DialogPresentation](dialog.md#台词与翻译) 将快照中的 ID 和报价数据转换为头顶文字与 HUD 台词。
玩家名与区域/地点 HUD 也由 `GameUi::screen_labels()` 统一生成，Application 只负责提交文本绘制。
`GameSession` 在构造及每帧更新中直接调用借用的 `Window` 设置标题和光标捕获；`Window::set_title()` 缓存标题，
相同内容不调用 GLFW，返回是否发生变化供会话按需记录日志。详见[对话与招募](dialog.md)。

### 玩家建筑

`GameWorld` 持有[动态建筑](construction.md)和施工状态。每个 tick 在角色调度前更新[警情与值守](construction.md#驻防与警情)，让岗位上的 AI 参与本地移动与战斗。角色交互后推进施工和抢修。
`WorldSnapshot` 发布工地、建筑、木槌动作和城防状态。`WorldPresentation` 按可见范围增减 Scene 实例。

## 每帧时序

带模拟时间的更新接口统一把 `delta_seconds` 放在第一个参数，其余参数保持职责顺序；
例如 `GameSession::update(delta_seconds, input)`、`Character::update(delta_seconds, continent)`。
`update_pointer()`、`update_camera()`、`walk()` 和 `pan()` 同样遵循此顺序；无时间参数的接口不添加占位时间。

Application 轮询事件、开始 ImGui 帧，然后调用一次 `GameSession::update()`：

1. 会话用原始 `InputState` 更新自己拥有的 `GameInputRouter`，每次会话更新只解析一次动作。
2. 会话根据 UI、玩家快照、镜头和焦点组织[输入层](input.md)，按键经 Router 解析并结合 ImGui capture 计算输入门控，并从动作路由器读取视角切换和锁定的按下状态、回中的持续状态。
   `PlayerView::update_view_mode()` 接收已通过门控的 `CameraActions`，按当前视角应用这些动作。
3. `PlayerView` 在切换帧丢弃旧光标模式下累计的鼠标位移，避免切入第一人称时镜头跳动。
4. `PlayerView::prepare_input()` 准备视角、观察增量和输入门控；会话用 `PlayerCharacterController::read_input()`
   把角色控制、交互和对话选项统一复制成不借用设备的 `PlayerControls`，合并 C 下蹲开关与 Ctrl 持续状态。第一、第三人称先在表现快照中应用当前帧的观察角，UI 更新后由 Client 提交原始输入。
   第三人称移动和随后的相机更新使用同一个由本帧观察角计算的水平朝向。
5. 会话在本帧开始获取一次表现快照，保存到自己的 `WorldSnapshot`；UI、相机、表现和 Application
   都读取这一份状态，不访问模拟线程的角色、控制器、队伍或对话对象。
6. `PlayerView::update_pointer()` 在鼠标门控允许时处理滚轮与边缘平移。斜俯视和第三人称先更新相机，按镜头位置选择树木 LOD。
   `WorldPresentation::update()` 按本帧表现快照与上一帧的模拟时间差推进 Scene 动画，用快照更新角色和武器实例。
   第一人称用角色快照的眼睛位置选择树木 LOD，等动画完成后再由 `PlayerView::update_camera()` 读取[稳定后的眼位与朝向](character.md#动画与蒙皮边界)。
   `AudioPresentation` 随后读取最终相机的位置与朝向，更新 listener 和 Soundscape。
7. `GameUi::update()` 构建 UI 并返回开始、退出及音量请求。主菜单和设置屏蔽玩法输入，世界继续模拟。返回主菜单会释放光标。
   菜单切换后的玩法门控在下一帧生效。
8. 会话在处理 UI 返回的开始、退出及音量请求后，直接调用 `Window::set_cursor_captured()`，按菜单和视角状态应用光标捕获。捕获变化由 Window 重置设备鼠标基线；
   本帧视角切换已丢弃旧位移，下一次光标位置事件建立新基线。边缘推屏仅在斜视角且窗口光标已释放时允许。

菜单之外的 ImGui 占用同样需要区分：会话读取的 capture 只表示“某个控件正在使用键盘或存在模态窗口”。
Esc 由当前[输入层](input.md)解析。窗口有焦点且不在文本输入框里时，ImGui 占用键盘不影响 Esc。
`GameUi::panel_keys()` 根据解析出的动作关闭当前窗口或切换菜单叠加层。
叠加层打开时调试面板与菜单一起出现、
玩法输入停止、光标在任何视角下都释放；再按一次 Esc 关闭。退出只由菜单里的 Quit 按钮发起，
Application 统一消费该请求。
ImGuiLayer 不启用 ImGui 键盘导航，并显式保留 `io.ConfigNavCaptureKeyboard = false`。导航会和角色
争用方向键与空格；默认设置下，仅被聚焦的窗口（常驻调试面板就是一例）也会让 `WantCaptureKeyboard`
每帧为真，使所有 `GameAction` 都解析为未按下。菜单与面板都由鼠标操作。

所有 ImGui 模块共用 `GameUi` 的界面缩放，默认 130%，可在设置中调整到 100%–200%。
该系数同时驱动调试面板、音乐浏览器、主菜单、设置以及人物/背包窗口的字体、
按钮内边距、控件间距、圆角和窗口最小尺寸；样式每次从默认值重建，因此反复调整不会累积舍入误差。
人物/背包中的固定行高、物品图标和装备槽尺寸随当前字号计算，放大后的标签仍完整落在控件内。
缩放值在滑块编辑结束或点击重置后写入 `runtime/client/user-settings.yaml`，启动时读取一次；
它独立于窗口布局和世界存档，缺失时创建并写入默认值，非法值回退到有效范围。

Settings 中的“显示攻击方向”和“显示防御方向”分别保存为同一文件中的 `show_attack_direction` 和 `show_guard_direction`。两项默认开启，旧配置缺少某项时沿用该项默认值，勾选或取消后立即保存。

`GameUi` 在同一文件保存 `language`。旧配置和未知语言默认使用 `en-US`。在 Settings 中切换
English 或简体中文时立即加载 [locales](../../runtime/client/locales) 下对应语言的 `ui.yaml`，并保留当前缩放。
`zh-CN` 缺失或结构不完整时回退到 `en-US`，英文文件是必需资源。
主菜单、设置、角色与背包、征途、HUD、调试面板和音乐浏览器使用同一份 `Translations`。ImGui 控件用固定的 `###` 后缀保持 ID。

HUD 与窗口标题按 `大陆 ID.类别.编号` 查找区域、地点和道路的译名，例如 `present.location.2`。未翻译的地名和势力名保留原名。
角色面板、交互提示、对话和头顶文字共用 `WorldNames`。角色按 ID 和存档原名匹配[默认角色](../../runtime/client/locales/residents.yaml)，匹配后按当前语言的 `world.yaml` 组合职业与姓名。未登记或改过名字的角色保留存档原文，切换控制权不改变角色身份。
世界标牌使用 `LandmarkLabel::text_id` 查找 `world.yaml` 的 `signs`，位置、阅读距离与倒塌判定仍由地图控制。
矿点快照只记录可开采、待拾取或恢复中三种状态和剩余秒数，由 HUD 选择提示并显示倒计时。
背包、装备、拾取和对话按资源 ID 共用 `items.yaml`，搜索按当前语言显示的物品名匹配。

## Simulation 配置

`Application` 读取 [Client 配置](../../runtime/client/config.yaml)，[Server 入口](../../lc1/server.cpp) 读取 [Server 配置](../../runtime/server/config.yaml)。`--config-file` 只选择 Client 配置。路径相对于工作目录。
Client 持有模型、音频、字体、表现配置、画质和本地偏好。Server 持有存档和 Gameplay 动作配置。两端各自加载地图和对话。
[simulation.yaml](../../runtime/server/simulation.yaml) 定义世界与水文的频率和倍率、物理积分上限、居民决策距离和间隔。
[gameplay.yaml](../../runtime/server/gameplay.yaml) 定义世界初始时间、昼夜长度、重力、角色与交互规则、居民日程、天气和水流参数。
两份文件按子系统组装为 `SimulationSettings`。修改文件后重启 Server 生效。

| 分组 | 作用 |
|---|---|
| `world` | `tick_rate` 是每模拟秒的 tick 数。`time_scale` 是 Game speed 的初始倍率。居民作息和日光共用 `seconds_per_hour`。 |
| `physics` | 角色重力（m/s²）和单次积分上限（秒）。跳跃高度跟随角色存档。 |
| `character` | 转身、姿态过渡、移动倍率、同伴跟随距离和攻击冷却。走跑基础速度跟随角色存档。 |
| `interaction` | 拾取距离（米）和水平朝向与目标方向的最小点积，后者也用于选取对话目标。 |
| `villager` | 近距离范围（米）、远处决策间隔、抵达半径、相对每日开工时间的小时偏移和行为时长。 |
| `weather`、`hydrology` | [天气与蒸发](continent.md#河流与积水)按世界时间推进。水流倍速为 Game speed 乘以 `hydrology.time_scale`。 |

## 固定步长模拟与线程交换

启动时先用 `GameWorld::initial_snapshot()` 建立角色索引、休眠集合和第一份分页快照。此时不推进时间、不消费输入、不执行 AI。固定步长从初始化完成后开始计时。

`GameSimulation` 拥有一个 `std::jthread` 和世界，使用 `steady_clock` 的绝对截止时间，
每个 tick 调用一次 `GameWorld::update(1.F / tick_rate, controls)`。世界使用统一模拟时钟，独立的远处 NPC 由[人口调度](simulation/simulation-lod.md#当前调度)分批推进。
`GameWorld` 持有 Relations 并将值复制到 WorldSnapshot。每个 tick 依次执行以下步骤。

1. 消费 SocialRequest 和军令，调度到期角色，准备移动前的感知索引、编队站位和射击约束。
2. `decide_characters()` 先收集独立远处角色的决策，随后收集玩家等非 AI controller 的请求，再按 keyid 顺序执行活动 AI 的决策。未骑乘的马也在移动前决定逃跑方向。所有角色共享移动前的姿态、装备和碰撞位置。允许读取本 tick 已提交的玩家移动请求和先前 AI 的目标分配。
3. `execute_characters()` 按[角色控制契约](character.md#控制与视角)执行已经收集的 Intent。独立远处批次和整队行军先推进，局部物理仍按非跟随者、跟随者的顺序逐人发布碰撞体。同行护卫使用队长碰撞后的实际位移。
4. 移动完成后，`advance_obstacles()` 推进环境碰撞体与坐骑，`update_arrows()` 按移动后的位置处理箭矢，`resolve_attacks()` 结算[近战命中](character.md#近战命中受击与死亡)与采集。随后结算行商到站交易、住宿和日历事件。`process_interactions()` 按玩家顺序处理交互，最后推进水文、服役和对话。

`Game speed` 改变两次 tick 之间的现实时间，目标间隔为 `1 / (tick_rate × rate)` 秒。切换倍率时唤醒线程，保留正在等待的步内进度。若旧倍率下已过期，下一步立即执行，从切换时刻重新排期，避免退出快进后继续追赶旧进度。
`WorldSnapshot::simulation_seconds` 按已完成的 tick 计算，表现时间和远端角色位姿用同一个插值系数。居民作息与日照共用 Simulation 发布的时间，每 `world.seconds_per_hour` 个游戏秒推进一小时。
`GameSimulation` 从[存档时间](save-data.md#世界时间)起按 tick 计算连续的 `world_hours`，通过 `set_local_hour()` 提供本步结束时刻。独立运行的 `GameWorld` 未接入外部时钟时，按步长自行推进。日照对插值后的时间按 24 小时取余，跨午夜时保持连续。
旅店休息时每模拟秒额外推进一个日历小时，最多到退房时刻。`GameWorld::settle_calendar()` 在受击处理后计入休息时间，南田村、征途和服役合同共用同一段时间。跨多个事件时，按各笔交易和据点结算当时的伤势判定参与者。跨多天时逐日结算，先过午夜再处理次日的交易与租约。GameSimulation 把额外时间计入日历起点。所有玩家共享日历，物理、战斗、天气与水文仍按实际模拟步长更新。
倍率不变时，工作线程延误按原有截止时间补步，主线程卡顿不会暂停世界；
若持续算不过来，模拟会落后于现实时间，不承诺跨机器浮点确定性。

每位玩家的输入单独计序，Server 收到后在下一次尚未开始的 tick 消费。输入绑定和换角期间的处理见[玩家与多人模拟](players.md#输入与绑定)。`GameClient::send` 返回序号。Server 内的 `Connection::submit` 返回包含最早消费 tick 的 `InputStamp`，用于核对调度。
快照包含完成的 `tick`；每个 `PlayerSnapshot` 包含该玩家已消费的最新 `input_sequence` 及对应的 `input_tick`；tick 从会话零开始，
用于描述本次模拟进度，随快照发送，不写入存档。
同一角色的多个渲染帧合并到同一 tick 时，保留最新移动、冲刺和门控状态，累加镜头位移，按[输入约定](input.md)单独保留攻防方向，
以奇偶合并飞行和趴下切换，合并跳跃、攻击、点头、交互的按下请求及攻击松开请求并保留最后一个对话选项。同一 tick 内同类请求合并成一次；
一次性输入消费后清空，持续状态保持到新消息到达。装备和卸下是独立的命令。Connection 随输入一起提交命令，simulation 按每位玩家的提交顺序交给 GameWorld 执行一次。空输入保留待执行的装备命令。视角切换清除旧视角累计的观察位移。
窗口没有可绘制的交换链图像时，Application 只释放当前本地玩家的持续控制输入，其他玩家和世界仍继续模拟。

输入、快照指针和存档请求由短时间持有的同一个 mutex 保护；推进世界、复制快照和序列化
在锁外执行。快照拥有动态值并共享不可变 definitions，不包含指向活动世界的借用；主线程可继续持有旧快照。
`WorldDefinitions` 保存 equipment、weapon catalog 和[本地预测使用的运动配置](simulation/network-sync.md#本地预测与校正)，每次 `GameWorld::load()` 装配一次。
`WorldSnapshot::definitions` 和 `CharacterSnapshot::model` 分别持有 catalog 与角色 `ModelConfig` 的 `shared_ptr<const ...>`。
`capture_world()` 和 `interpolate_world()` 保留这些 handles，不逐 tick 复制 definitions 或合并 animation bindings。
reload 创建新的 definitions；旧 snapshot 保留旧 definitions，直到最后一个持有者释放。
`WorldSnapshot::parties` 按 keyid 排序，保存模拟队伍的独立 `Party` 值副本，不另定义 `PartySnapshot`。
队伍成员关系使用 `CharacterId`，模拟与表现共用名册查询；具体规则见[角色身份与队伍关系](character.md#身份与队伍关系)。
人物面板从同一帧快照读取角色资料、装备值、背包与队员命令，不借用模拟中的角色、装备或队伍对象。
启用征途时，`capture_world()` 为每个玩家生成只读 `CampaignView`，包含个人报价、据点兵力和可选操作。UI 展示该玩家的视图，`GameWorld` 在执行请求时按当前库存、关系和位置再判定。队伍关系和操作选项均取最新 tick，不插值。
Server 的模拟线程发布最近完成的不可变快照，下一 tick 仍按计划时间调度。网络线程在锁外处理编码和传输。
Client 保留最近收到的两个不同 tick，从新快照解码完成时开始，用一个 tick 周期完成插值。
切换倍率时保留当前插值进度。会话按 `steady_clock` 的渲染采样时间生成表现快照：
位置线性插值、身体 yaw 按最短弧插值、相对观察角线性插值；比例限制在 [0, 1]，
远端角色尚无新 tick 时最多到达最新姿态，不外推。本人可行动时应用[本地预测与校正](simulation/network-sync.md#本地预测与校正)。启动时两端均为初始快照；读档创建新模拟，自然重置两端。
[详细角色与远处名册](players.md#快照与本地观察者)各自按 keyid 排序。插值按 keyid 配对，只插值连续两帧都在详细名单中的角色，
新角色使用最新姿态，离开的角色从表现快照移除。
马匹和树用 `keyid` 配对，箭矢用 `(shooter, sequence)` 配对。顺序相同的前缀直接遍历，遇到错位时仅给上一帧的剩余记录建索引，保持本帧顺序。
同一攻击序号的连续出招帧对进度和阶段插值，身体、武器动画和程序轨迹共用同一份表现快照。
模型、武器挂点、世界文字、光照和相机读取同一份表现姿态；背包、对话、攻击序号及输入确认取最新 tick，
插值和预测结果不写回模拟或存档。

Server 端调用 `GameSimulation::save_data()` 时，模拟线程在完成一步后生成 `SerializedWorld`。调用方决定是否写盘。当前 [TCP 协议](simulation/network-sync.md)没有存读档请求。
工作线程异常通过快照查询、输入提交或存档 future 重新抛给主线程，沿既有错误处理路径退出/反馈。
销毁时请求停止、唤醒并 join，之后才释放世界。`GameSession` 在入口校验渲染帧时间；
渲染和相机继续使用完整渲染帧时间，模拟时间始终由固定步长产生。

## 生命周期与资源

`main` 将 `argc`、`argv` 传给 `Application`。`Application` 在初始化窗口和 Vulkan 前读取并校验
[启动配置](../../BUILD.zh-cn.md#启动配置)，并持有解析后的 `ApplicationConfig`。
Application 负责窗口/Vulkan 生命周期、原始输入接入和 swapchain 调度，拥有 `ImGuiLayer` 与
`CharacterPreviewRenderer`，通过它们提交 UI 与 preview。`ImGuiLayer` 管理 context、GLFW/Vulkan
backend、font、texture 注册及 overlay pass；`GameUi` 仍负责游戏界面内容。swapchain image count
改变时，Application 在 GPU 空闲后让 backend 重建，并重新注册 preview texture。
`ImGuiLayer` 最后构造、最先销毁，backend descriptors 先于 preview image 和 Device 释放。

`GameSession` 拥有绑定的 `GameClient` 和游戏动作路由器，在更新入口统一解析动作，借用非空且比会话长寿的 `Window`，
查询窗口状态并直接设置标题和光标捕获。窗口由 Application 拥有，不限制会话调用其公开操作。
Client 进程的 `Application` 拥有 `GameSession`。`make_session()` 连接 Server，选定角色后将 `GameClient` 移交给会话。表现层借用 Client 的只读大陆和对话目录。
Server 进程的 `run()` 持有 `GameServer`。
`GameWorld` 构造和 `load()` 时消费 Save，不保留借用。
世界可以只用 Save、大陆和对话目录构造、更新、生成快照，无需创建窗口或设备。

进入游戏时 Application 按 `GameSession → FrameLoop` 构造并逆序销毁。
会话成员按 `GameClient → WorldSnapshot → WorldPresentation → PlayerView → MusicBrowser → GameUi` 构造并逆序销毁。
AudioPresentation 是 WorldPresentation 的成员；MusicBrowser 先销毁，随后 WorldPresentation 销毁其 audio 资源。
模拟对象拥有世界和线程；表现与 UI 只读主线程快照，音频 context 先于音源存在。
模型实例关联只保存在表现层，约束见[持久渲染场景](resources.md#持久渲染场景)。模拟侧规则可用
`GameWorld::spawn_npc()` 把新角色作为普通成员加入已有队伍。同一会话内，`GameWorld` 拒绝复用已移除的
`CharacterId`，这样待处理的命令和相邻 tick 的 snapshot 始终指向同一个角色。
`remove_npc()` 可移除未被玩家控制且不是队长的角色，并清除队伍成员关系、活动对话与临时借用。
`load()` 在销毁角色前清空活动对话，从所选存档重建角色名册并重新开始记录已移除的 ID，旧对象借用全部失效。
Application 以 Scene 的 `draw_count()` 判断帧槽是否已满，包含隐藏模型。只有实际需求超过容量时，才在提交前等待设备空闲并扩大帧资源。新分配时计入草地预留量，后续 streaming 可以消耗这些空位。
Server 启动时的世界装配见[存档与装配](save-data.md)。
`GameSession`、`GameSimulation`、`GameWorld`、`WorldPresentation`、`AudioPresentation` 和 `MusicBrowser` 禁止复制/移动。

Application 在正常/异常退出时先等 GPU 完成。`DrawItem` 借用 WorldPresentation 的资源；渲染 pass 持有注册时复制的
本帧相机、灯光与 draw 记录快照，直到图销毁；GPU 资源仍由 WorldPresentation 持有。设备和 Renderer 比会话长寿，
FrameLoop 的帧资源在会话之后构造、之前销毁。`GameLocation` 的字符串视图借用只读大陆或静态名称。

## 构建与验证

`make build-server` 只配置 CPU 和网络依赖。Server 读取地图 PNG 并校验存档中的模型参数，模型导入、GPU 纹理校验和渲染由 Client 完成。
引擎不得包含游戏头文件，lc1/game 不包含引擎私有实现。

`lc1_game_simulation_tests` 覆盖固定 tick、无渲染推进、输入确认、一次性请求、存档、异常传递与停止回收。
`lc1_game_world_tests` 覆盖无窗口世界装配、交互招募、跟随、存档恢复、完整时间以及
玩家控制 → 物理 → 相机的时序。原有大陆、角色、对话和视角 CPU 测试继续运行。
GPU 渲染和窗口交互需要单独验证。动作枚举、context、默认绑定属于 `game/actions.*`；
引擎 `lc1/platform/input.hpp` 只保留设备状态和模板路由。`lc1_input_tests` 使用自定义动作/context 验证通用路由。

## 修改功能时从哪里开始

- 新增规则或世界状态：在 `GameWorld` 及相应领域对象中实现；需要存档时同步修改记录、校验和往返测试。
- 新增表现：让 `WorldPresentation` 或 `GameUi` 从世界读取所需数据。资源所有权留在表现层，角色不持有 GPU 对象。
- 新增玩家操作：补 `game/actions.*` 的 `GameAction` 和绑定，由 `PlayerCharacterController` 解释为
  `CharacterIntent`，再由 `Character::execute()` 决定能否执行；本地输入先复制为消息提交给模拟线程。
- 新增角色规则（耐力、眩晕、攻击互斥等）：放在 `character/` 的 `Character` 或对应 gameplay
  subsystem 中，不要写进玩家或 AI 控制器；控制器只填 intent。
- 新增 AI 行为：派生 `AiCharacterController` 并实现 `decide_behavior()`，返回 `CharacterIntent`，不要直接调用
  `move`/`walk` 或修改角色状态。伴随/等待是 `AiCharacterController` 的模式，由队伍校验权限并下达命令、
  由存档中的 `companion_order` 恢复。具体 controller 与 scripted 占位约定见[角色文档](character.md#控制与视角)。
- 新增渲染能力：先检查 [Vulkan 分层](vulkan-layers.md)与 [RenderGraph](render-graph.md)，不要让帧循环识别游戏对象或具体 pass。

上述分工让规则可以在没有窗口和设备的情况下测试，也让表现资源的生命周期集中管理。

## C/S 边界

玩家操作和表现快照经过 [GameClient](players.md#输入与绑定)。`GameSession` 不依赖 `GameSimulation` 或 `Save`。Client 没有直接访问 Server 的接口。

`GameSimulation::Connection` 仅在 Server 内绑定玩家。本机和跨机连接都走 TCP。协议、信任范围和流量测量见[网络同步](simulation/network-sync.md)。

## 角色与背包界面

角色窗口提供背包、关系、势力与可搜索的指南。按键见[输入](input.md)，菜单也可打开指南。
角色、物品、生命与犯罪记录变化由 GameUi 对比当前观察角色的快照。通缉和拘留倒计时直接读取当前记录。
关系、装备和编队命令由 GameWorld 结算，最近一次操作结果随 PlayerSnapshot 发布，按模拟时间过期，不写入存档。
窗口上排为队伍成员、角色资料、属性，下排为分类背包、人物 3D 预览、物品详情与装备槽；
布局随窗口尺寸调整，各区域独立滚动；窄窗口保留最小内容宽度并提供横向滚动。中央预览提供 Character / Item 切换，选中背包物品后自动查看其独立 3D 模型；人物页显示所选角色的实时模型、头盔与主手武器。两种视图均可拖动旋转、滚轮缩放，Reset view 恢复默认角度。

队伍区域从世界快照筛选当前玩家带领或加入的队伍，显示队长、普通成员及俘虏；队长用 ★ 标识，
当前玩家有本地化的身份标识。选择成员后，其余区域读取该角色的数据。
UI 仅保存队伍、角色及资源的 keyid，不跨帧保存借用指针；选择失效时回退到当前玩家或队伍首位成员。
`GameUi::update()` 接收一个 `GameUiContext`，在本次调用内借用世界快照、玩家视角、世界表现、窗口和音乐浏览器。
UI 按 `PlayerId` 从快照查询玩家状态，并直接读取视角和表现对象的公开接口。
`GameUi` 管理菜单和分页状态。[角色与背包](../../liblc1/src/game/ui/inventory-ui.cpp)、[征途](../../liblc1/src/game/ui/campaign-ui.cpp)、[任务笔记](../../liblc1/src/game/ui/journal.cpp)和 [HUD](../../liblc1/src/game/ui/hud.cpp)分别实现。队伍绘制是背包页面内部逻辑。

背包提供全部、装备、道具（货币和材料）三类页签，默认按种类、单件重量、资源 keyid 排序。
列表显示按物品种类绘制的矢量图标、名称、数量和堆叠总重量，支持滚动、拖动排序；切换分类或角色后恢复默认排序，排序不写入存档。
列表、悬停提示和详情共用物品图标。三种箭矢按箭头轮廓和尾羽颜色区分。缺少图标时统一显示问号。
搜索框按物品名称忽略大小写过滤，不修改背包；悬停和右键详情显示放大图标、数量及重量，选中防具或武器时定位对应槽位并显示属性。容量条显示背包重量，单位为 kg。
装备当前详情默认收起，点击循环部位列表后打开；部位以平滑滑动移到中间，首尾循环保持同一方向，连续点击从当前动画位置继续。
角色背包显式配置 10 kg 上限，目前不支持拖拽。
装备槽显示角色配置中的实际装备与武器属性；护甲为当前装备护甲值之和。
`SELECTED ITEM` 详情卡显示所选物品的大图、数量与重量；货币、材料补充用途，装备继续显示其属性。
生命值读取角色快照；力量、敏捷、背景仍显示缺省提示，不填入示例数值。
Equip / Unequip 通过会话向模拟线程提交值请求，规则与失败语义见 [装备与手持物品](equipment.md)。
角色只有主手一个武器槽。UI 从自己的背包发出 `DropRequest`，Connection 将命令交给 simulation 消费，`GameWorld` 以当前角色绑定和背包状态结算。规则见[丢弃与拾取](../game-design/drop-and-pick-up-resource.md#当前实现)。转移和预设操作保持禁用。UI 只读取快照，不直接修改角色配置或背包。

面板打开时 `gameplay_enabled()` 返回 false，暂停玩法输入并释放第一人称鼠标捕获。
B 的关闭操作不受 ImGui 普通键盘捕获影响，但编辑文本时不会切换面板。

`GameWorld` 从 Server 目录读取角色动作配置，从武器定义取得攻击时长。
`Character` 推进攻击进度并控制移动锁与命中窗口；快照携带归一化攻击进度，表现层按该进度采样身体和武器动画。
模拟不等待渲染播放完成回调，不创建 Vulkan 资源；详见[角色战斗规则](character.md#近战命中受击与死亡)。

预览请求包含角色 ID、可选物品资源 ID、旋转角和缩放值。`WorldPresentation::character_preview()` 复制当前姿态，
借用原有模型、材质和装备 GPU 资产，归一化到预览原点并恢复完整头部可见性；不修改游戏场景或模拟状态。
掉落和 `item_preview()` 共享物品模型。铁盔、Moneta、木材、生铁及长剑从 assets 加载，其余物品使用已有的模型配置或程序网格。
人物和物品使用同一离屏目标，透明背景由 ImGui 合成到面板，不增加底色矩形。
Application 在面板实际可见时向 WorldPresentation 请求 preview scene，交给 `CharacterPreviewRenderer`
渲染 512×768 离屏图片。WorldPresentation 按人物和装备的网格范围自动取景；
CharacterPreviewRenderer 拥有独立 Renderer、image 和 layout 状态，输出透明背景，供 ImGui 合成。
其 `Frame` 随 ApplicationFrame 存在于 FrameLoop 的各 slot，容量检查和资源替换只在对应 fence
完成后的 record callback 中发生。preview 先 record，再执行 world 与 UI RenderGraph，保持现有顺序。
帧槽分别拥有世界与预览的渲染资源；预览图片在同一队列内通过采样读取／附件写入屏障串行复用，
不会为鼠标旋转调用 device wait-idle。关闭面板停止预览绘制；后端重建时重新注册纹理描述符。

## Runtime logging

沿用 `spdlog` default logger。应用启动时设置 timestamp、level、thread ID，默认 Info；
通过 `logging.level` 调整 level；`logging.file` 非空才开启文件输出，
`logging.performance` 显式开启性能采集。配置与文件轮转规则见 [构建指南](../../BUILD.md#runtime-logs)。
thread ID 用于区分主线程的 presentation 与 simulation worker；角色、玩家、队伍记录使用稳定 ID。

Info 记录应用启动、配置来源、选中的 GPU 和画质设置、存档读写开始与成功摘要、world 装配完成、simulation 启停、
NPC spawn/remove、死亡、控制权转移、队伍招募与 Follow/Wait 变化。
读写和装配的 `elapsed_ms` 使用 steady clock；成功摘要只在对应操作完成后输出，不能把开始日志当作成功。
Debug 记录 GPU 未通过筛选的原因、Swapchain 创建和重建、窗口标题变化、视角切换和相机锁定状态变化。
Debug 提供存档逐对象明细、controller/route 绑定、model cache miss 的加载路径与耗时、伤害、
被拒绝的控制权转移原因，以及 save snapshot 对应的 tick。
命令重复且未改变状态时不输出新的 AI order 日志；普通 tick、pose 和输入更新不增加日志。
发布快照时，若已超过下一 tick 的计划时间至少一个 tick 周期，模拟线程以 Warn 记录 tick、积压时间、当步更新耗时和当前倍率下的预算。另记 `world_ms`（控制权、地形与世界推进）、`capture_ms`（生成快照）和 `publish_ms`（输入确认、发布和释放旧快照）。`lag_ms` 按绝对截止时间计算，因此当步已低于预算时仍可能有积压。持续落后时每秒最多一次，重新赶上时以 Info 记录恢复。
GLFW 错误使用 Error。Vulkan validation 的 warning 和 error 分别使用 Warn 和 Error。
如果日志级别过滤了 validation 消息，callback 会把消息写到 stderr。遇到 validation error 时，程序会刷新日志并立即终止。
已有逐 draw 输出使用 Trace，避免开启 Debug 后淹没 gameplay 事件。

`throw Error("format {}", value)` 在 constructor 中格式化消息并捕获调用位置，format string 在编译期检查。
运行时消息使用 `throw Error("{}", message)`；添加上下文时通过 `Error(message, original.location())` 保留原始位置。
异常继续向既有 UI 或应用边界传播并记录一次：`lc1::Error` 记录 `diagnostic()`，UI 显示 `what()`。
最外层 fatal 使用 Critical，保留原有 Debug rethrow；不在每一层添加 catch 或重复记录同一异常。

## Graphics settings ownership

Application owns GraphicsSettings, presets, persistence and the Graphics settings window. GameUi
reports whether its Settings menu is open and supplies localized labels. Preset names remain
stable configuration keys, with the original name displayed when a translation is absent.
Application applies changes before frame submission;
Renderer receives concrete settings and snapshots them for the render graph. Settings persist across
GameSession replacement and do not enter gameplay saves. See [RenderGraph](render-graph.md#graphics-settings).

接口参数中，资源路径、GPU 配置和每次调用的行为选择应由调用方显式提供。
默认值可以用于可选输入缺省、单位变换、标准配置以及调用位置捕获；成员初始化继续保证对象具有确定的初始状态。
`GameWorld` 和 `GameSimulation` 接收 Server 根目录来加载动作配置。模型和纹理由 Client 的 asset root 提供。
