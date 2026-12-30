# Network synchronization

## 运行方式

[启动命令](../../../BUILD.zh-cn.md#tcp-联机)分别使用 `lc1-server --listen` 和 `lc1-client --connect`。`make cs` 在本机启动两个独立进程，等 Server 完成监听后再启动 Client。[GameClient](../../../liblc1/include/lc1/game/session/game-client.hpp) 始终通过 TCP 连接。只有 Server 创建 `GameSimulation`，Server 不启动图形和音频子系统。

两端使用同一版本的程序、地图和对话。Client 按 Server 发来的大陆 ID 和版本读取本地地图，从 `runtime/server/maps`、`runtime/server/dialogs` 读取内容，不需要本地存档或模拟配置。

## 玩家连接

运行 `make cs` 后，在另一个终端执行 `make client`，就可以连接同一个 Server。每个 Client 选择一个空闲角色。需要独立控制 Server 生命周期时，使用 `make server`，然后分别启动各个 Client。详见[玩家与多人模拟](../players.md)。

协议适用于互信的开发环境。没有身份认证、传输加密或反作弊，参与者可选择空闲角色。AOI 控制同步量，Client 仍可读取公开名册、附近角色的背包和共享世界数据。请勿把端口暴露到公网。

## AOI

[Server 编码 Snapshot](../../../liblc1/src/game/session/protocol.cpp) 时按每条连接的 `PlayerId` 决定同步范围。[Simulation LOD](simulation-lod.md) 继续按所有玩家调度，存档和 Server 上的完整世界不受影响。

- 选角前保留全图名册和角色占用状态，详细角色列表为空。选角和换角成功后，AOI 随当前受控角色移动，按 XZ 平面距离计算，覆盖每个[角色模型](../resources.md#持久渲染场景)的驻留和预取范围，取两者中较大值。普通角色静止时的基础范围为 550 m，超高角色按自身站立身高扩大范围。快速移动时，前方的详细状态提前进入 AOI，侧后方保持原有范围。
- 范围内的角色进入 `characters`，参与姿态插值。本人、同队队长、成员、俘虏、交互对象及对话发言人保留完整状态，远处队友仍可查看装备。
- 其他角色的 `remote` 记录只保留编号、姓名、势力、队伍、等级和死亡状态。市场商人的坐标用于市场面板。远处角色走动、换装或背包变化不会触发名册更新。
- 箭矢、掉落物、Party marker 和坐骑按位置筛选，玩家自己的坐骑始终可查。[任务笔记](../../game-design/campaign.md#任务笔记)只发送当前受控角色的记录，选角前为空，换角时随新角色切换。世界时间、地形、水面、建造、资源、队伍及其余 Campaign 数据仍使用全局同步。
- 每条连接记录上一份已发送 Snapshot 的详细角色集合。进入时清空名册槽位并发送当前详情，离开时用公开记录覆盖详情。重新进入时从当前姿态开始，跳过的 tick 不参与 Delta 计算。名册增删时重新同步全部槽位。

AOI 沿用 v2 的模型定义和分页格式。v3 在 `PlayerSnapshot` 增加本地预测所需的运动状态。v4 随 `Party` 同步已下达的[框选命令](../../game-design/party.md#编队操作)，供 Client 预览后续部署和显示当前命令。v5 在 `Campaign` 中增加任务笔记，在 `DialogLine` 中同步悬赏详情和领取结果。接单和领赏共用已有的对话回答输入，移除对应的征途操作及面板按钮状态。Server 和 Client 必须一起升级。

## 数据流

[传输](../../../liblc1/src/game/session/network.cpp)使用 Asio。 Server 的同一 I/O context 由 2–4 个线程运行（根据硬件并发数选择），不同连接可并行执行输入处理和快照编码。同一连接的接收、发送、通知和 Delta 基准由独立 strand 串行化；模拟线程仍独占 GameWorld，仅向各连接发布不可变快照。每条消息以 32 位小端长度开头，长度不含前缀。Client 握手时发送协议版本，Server 成功接受连接后返回分配的玩家 ID、大陆标识和 tick rate。此后按 TCP 顺序传送输入和控制权请求。每条输入递增一次序号，两端从同一个起点计数。输入合并和确认见[玩家绑定](../players.md#输入与绑定)。

初次连接到收到首份 Snapshot 共用 15 秒超时。Client 超时日志标明卡在 TCP 连接、发送 `Hello`、等待 `Welcome` 或等待首份 Snapshot 的哪一步。协议不匹配时，Server 在 `Welcome` 的错误消息中给出自己的版本，Client 报出连接地址、本地版本和拒绝原因。没有收到 `Welcome` 时无法判断远端版本。

[协议 v18](../../../liblc1/src/game/session/protocol.hpp)面向 64 位小端构建。按声明顺序编码字段，容器用 32 位长度，枚举用 underlying type，指针和 padding 不进入消息。修改数据布局时，两端一起更新并递增协议版本。Client 在收到第一份完整快照后才构造表现资源。

- v18 合并树种和角色状态的同步格式。Client 和 Server 需要一起更新。
- v17 的模型定义支持 [`MotionProfile::DirectionalClips`](../character.md#动画与蒙皮边界)。旧 Client 无法解码这个枚举值。
- v16 的箭矢命中记录增加 `shield`，区分盾牌拦截和角色身体命中。各 Client 用本地模型的骨骼索引显示附着的箭。
- v15 扩展[城防](../construction.md)。首份 Snapshot 下发各类设施的建造成本。`sites` 同步城门开闭、烽火与警钟的报警状态、驻守角色 ID 和仓库物品。`defenses` 按城镇或队伍同步警情阶段、地点、计时、警告对象、守军和物资统计、缺口 ID 与抢修次数。两份列表随世界字段全局同步。350 m 范围只限制 [HUD 和警钟](../input.md#建造与城防)的本地表现。
  Client 通过 `BuildAction::Operate` 请求开关门或报警，派驻与撤回沿用 `Assign`。Server 结算操作，门扇碰撞的变化由同一帧的 Terrain 动态碰撞体传到各 Client。警情、岗位和门禁状态直接采用最新 tick。
- v14 同步[石墙](../construction.md)配方、城镇归属、墙段长度、耐久与修复上限。攻破和重建沿用 Terrain 的动态碰撞快照。Server 与 Client 须同时更新。
- v13 将详细角色快照的水平速率替换为 `horizontal_velocity`，按世界坐标 X、Z 顺序传输碰撞后实际速度（m/s）。持续移动时，Client 按与身体 yaw 相同的进度插值速率。方向沿最短弧插值，夹角达到 90° 时切换到新的步向，避免掉头时多迈一次侧步。起步、停步和移动状态取最新 tick。
- v12 给输入附上[采样时的角色绑定](../players.md#输入与绑定)，区分攻防方向与镜头累计位移。角色快照增加基础尺寸 `base_body`，模型配置扩展 `MotionProfile`。Server 和 Client 须同时更新。
- v11 用 `PlayerControls::advance_dialog` 提前结束自己的回答，在快照中同步任务招呼、缺粮开场和需要立即显示的台词。Server 和 Client 须同时更新。
- v10 把角色快照中的防御开关替换为可选的 `GuardDirection`。Server 由右键状态和鼠标位移决定方向。
- v9 在 `DialogDetail` 中增加商人的补粮报价 `DialogDelivery`，在角色的[任务笔记](../save-data.md#征途)中同步 `Heard` 线索。
- 每条连接各自维护 Delta Snapshot 的基准。世界字段和各角色按 ID 独立做字节 XOR，再用 Zstd 压缩。名册改变时重发名册和模型定义。装备和武器目录随第一份快照下发。
- v9 在 `TreeDefinition` 中同步[树种](../save-data.md#树木与倒木)。Client 根据树种和砍伐进度选用对应模型，未砍伐的野外植被由本地地图生成。
- 从 v8 起，水面使用独立的 XOR 基准。区域水体按[存档](../save-data.md#地形编辑)中的格点顺序排列，每格为 int32 水深（mm）和两个 int16 水平速度（cm/s）。Client 从本地地图还原坐标。水面没有变化时沿用上一份快照。
- v8 的 `PlayerControls` 分开发送右键按下和按住状态，详细角色快照同步 Server 判定的[防御状态](../character.md#近战命中受击与死亡)。
- 远处名册使用 [Simulation LOD](simulation-lod.md) 的不可变页，按位标记变化的槽位。进入详细名单时清空远处槽位。地形编辑、废墟、动态建筑碰撞体和水面在对应记录变化时发送。
- 每次写入结束后再取最新快照，慢连接可以跳过中间 tick。发送端用上次已发送的记录作为基准。接收端按流顺序解码，保留最近两个不同 tick 的快照，插值在 Client 完成。其他玩家的 `PlayerSnapshot` 只保留角色绑定。
- Client 不提供存读档、调速和调试地形编辑。Server 退出时不会写回存档。[玩家建造](../construction.md)和挖掘仍走玩家输入。

## 本地预测与校正

[PlayerPrediction](../../../liblc1/src/game/session/player-prediction.cpp) 只修改当前 Client 的表现快照。其他角色继续插值。Server 负责世界更新、命中、伤害、体力和交互，Client 不回传预测姿态。

- `GameClient::send` 按输入序号和本地 `steady_clock` 时间记录移动、转向和跳跃。第一、第三人称在当帧相机、模型和瞄准取样前就应用本帧鼠标位移。Alt 自由观察仍只影响镜头。
- 收到新 Snapshot 后，Client 从本人最新的权威姿态、接地标记、竖直速度和实际移动参数开始重放。按 `input_sequence` 丢弃已确认输入，保留持续控制。实际消费边界由 Server 决定。
- 同一倍率下，Client 按相邻 Snapshot 的 tick 差和 tick rate 推进本地重放起点。确认数量和到包间隔的波动不会改变持续行走的步长。起步或起跳尚未确认时，保留从按键时刻开始的运动。早于重放起点的输入仍更新朝向和按键状态，已经模拟的时间不重复积分。已跨过完整 tick 的待确认输入按 tick 合并。切换倍率或延迟超过预测上限时重新对齐。
- Client 复用 `CharacterMotion`、`WorldCollision` 和控制器的方向计算，使用最近收到的地形、树木、矿点、角色和坐骑碰撞体。步态速度取 Server 当前值，重放每条输入时按该步的身体朝向应用[方向速度上限](../character.md#构造和移动)。姿态切换、受击和移动障碍可能产生误差。
- 本地角色的水平速度取最近一步预测的实际水平位移除以该步模拟时长。位置校正不会改变步伐方向。
- v8 在首份 Snapshot 的 `WorldDefinitions` 中下发 Server 加载的 `movement_profile`。本人步行动画驱动移动时，`PlayerMotion` 携带 profile ID、当前 clip 和进度、转身起始 yaw、移动方向和速度限制。两端共用 [`AnimationMotionState::advance`](../../../liblc1/src/game/character/animation-motion.cpp)，按同一进度计算身体朝向、位移和骨骼采样时间。原地转身时双脚所在的位置不随按键平移，松键后仍按 clip 减速。近战动作保留 Server 发布的攻击进度。
- 每次从权威状态最多预测 0.25 个模拟秒。小的位置误差在一个 tick 内消除，超过身高的差异直接采用校正后的位置。校正偏移只用于显示。失去行动能力或换角时清空本地预测。没有战斗 Rewind。

Server 确认箭矢命中后，Client 在插值、本地移动预测、位置校正和当帧鼠标转身完成后，用 `WorldSnapshot::placed_arrow` 计算相对身体的命中点和箭杆朝向。角色取身体 yaw，坐骑有骑手时取骑手姿态和马的碰撞体高度。角色和盾牌上的箭再按[骨骼或盾牌姿态](../character.md#弓与箭矢)定位。固定命中点或 AOI 内缺少目标姿态时沿用 Server 坐标。

## 验证

从项目根目录运行 `ctest --test-dir build/linux-x86_64/Release -R '^game_simulation[.]predict' --output-on-failure`，验证回包前的输入响应、转身与起停动画、运动重放、碰撞与位置校正。

`game_simulation.construction_wall_network` 用两个 TCP Client 验证墙段重建、开门、派驻和鸣钟后的关门碰撞。测试由 Server 侧显式保存，重新启动 Server 后用新连接检查首份 Snapshot 中的警情、驻军、仓库和通行状态。

从项目根目录构建独立 benchmark，然后进入构建目录运行。

```sh
cmake --build --preset linux-x86_64-release --target lc1_population_benchmark -j 8
cd build/linux-x86_64/Release
. ./generators/conanrun.sh
./lc1_population_benchmark --network
```

程序用存档 `01` 启动临时 loopback Server 和 Client，等首条输入得到确认后统计 150 个 tick。输出的 `snapshot_kB_s` 包含长度前缀，不含握手、首次同步、输入和 TCP/IP 头。它与玩家位置、世界状态和时间倍率有关。退出前在内存里检查存档名册，不写盘。

## 早期设计设想（未采用）

Three classes, for example of `Party`:

- PartyCore, client side, non-virtual
- Party : public PartyCore, server side; inherites only methods, no polymorphism
- PartyUpdate, for synchronization between `Party` and `PartyCore`
