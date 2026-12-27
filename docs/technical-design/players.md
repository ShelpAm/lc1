# 玩家身份与多人模拟

`PlayerId` 表示玩家身份，`CharacterId` 表示角色身份，两者是不同类型、不同编号空间。
存档中的角色 `keyid` 在运行查询边界转为 `CharacterId`，YAML 格式不变。
Server 为每条连接分配临时 `PlayerId`。世界启动时没有玩家，旧[存档](save-data.md#会话-sessionyaml)里的绑定不占用角色。
同一角色最多绑定一个玩家；世界可以没有玩家，也可以同时有多个玩家。

## 输入与绑定

[GameClient](../../liblc1/include/lc1/game/session/game-client.hpp) 通过 TCP 连接 `GameServer`。握手时 Server 调用 `GameSimulation::connect()`，得到只在 Server 内使用的 `Connection`，把分配的 ID 返回给 Client。启动、重连和信任范围见[网络同步](simulation/network-sync.md)。

`GameSession` 通过 `GameClient::send(ClientInput)` 提交控制输入、装备和丢弃请求。消息不携带可更换的玩家 ID。
返回值是该玩家的输入序号。客户端从后续快照的 `input_sequence` 和 `input_tick` 读取消费进度，提交时无需知道服务端会在哪个 tick 处理。控制权请求单独通过 `transfer_control(CharacterId)` 提交。

Client 连接后可以按姓名或编号搜索世界中的现有角色。已死亡或已受玩家控制的角色不可选。启动参数 `--character ID` 可以直接请求该角色，仍由 Server 裁定。收到本人绑定的快照后，`Application` 才创建 `GameSession`。选角前不能提交角色输入。

初次选择和游戏内换角共用 `transfer_control`。每个 tick 先释放已断开的连接，再按 `PlayerId` 顺序处理请求。目标必须存在、存活且没有被其他玩家控制。两名玩家同时选择同一角色时，只有一个请求成功，另一名玩家可以继续选择。

`GameClient` 给输入附上最近一次 `presentation_snapshot()` 中本人控制的 `CharacterId`。Server 只合并同一角色的输入，处理完换角请求后再核对绑定。换角成功时，旧角色的输入仍按序确认，但控制、装备和丢弃请求都不会作用于新角色。换角失败时原绑定和输入继续生效。

换角或断线后，原角色恢复之前的 NPC controller。断线会清理该连接的输入与排队请求。世界保留角色的当前位置、装备和背包。重新连接会获得新的 ID，需要重新选角。

每个玩家分别维护待消费输入、输入序号和消费确认，tick 仍属于整个世界。
输入合并和一次性消费约定见[输入](input.md)及[固定步长模拟](code-layout.md#固定步长模拟与线程交换)。
`GameWorld` 拥有各玩家持续控制值和稳定地址的角色借用；角色控制器读取对应控制值。
每个 tick 先推进活动角色和到期的远处角色，再按玩家 ID 顺序处理交互，最后统一更新对话。
同一对象的竞争遵循该顺序及现有对话互斥规则，共享交互仍按序执行。
对话按每个参与者的人工控制身份等待回答，NPC 请求门控也分别计算。
队伍可包含多个玩家；招募保留玩家控制器，跟随/等待命令只适用于 AI 成员。

## 快照与本地观察者

`capture_world(world)` 保留完整名册。连续发布时，`characters` 按 keyid 保存逐 tick 角色，只有这些记录参与姿态插值。仅因同队邻居而保留碰撞和对话资格的远方角色也可进入 `remote`。控制权列表用 `character_count()` 和 `character_at(index)` 按名册顺序读取可见行。按 ID 查询仍用 `character(id)`。完整存档直接读取 GameWorld。

Server 发布的每份快照都带有 `remote`，其中的 ID 索引与当前名册同序。增删角色时同步更新索引，旧快照继续持有原索引。调度结束后新增的角色在当帧进入 `characters`，供 [AOI](simulation/network-sync.md#aoi) 按位置筛选，下一 tick 再由调度决定更新频率。

`remote` 每页 64 个位置。每个发布批次独占完整的页，变化时先复制对应页，再更换不可变角色记录。角色进入详细列表时清空原位置。连续 tick 只检查调度集合和调度结束后收到唤醒请求的角色。旧快照跨过一个更新、换档或增删角色时重建页。

`party_markers` 按 Party 编号发布存活队长的 XZ 坐标、身份、势力和名册人数（含队长，不含俘虏）。没有存活队长的 Party 不提供单一代表坐标。内容不变时共享之前的摘要。它是地图数据接口，不改变现有地图显示。

`GameSimulation::snapshot()` 给宿主提供全部玩家的已完成 tick。`GameClient::presentation_snapshot()` 为绑定玩家生成表现快照。
`players` 中只有本人的记录包含输入确认、[本地预测](simulation/network-sync.md#本地预测与校正)需要的运动状态、交互目标、对话选项、个人报价和操作反馈。其他记录只保留受控角色的 `CharacterId`，供控制权列表、编队和装备权限查询。
公开台词和动作仍由角色发布。玩家绑定、个人数据和动作序号取最新已完成 tick。

Client 收到的 `characters` 和 `party_markers` 由 [AOI](simulation/network-sync.md#aoi) 决定。`character_at()` 仍能遍历全图名册。远处未进入详细列表的角色只提供公开信息，不能从其默认字段推断实际姿态、装备或背包。

`GameSession` 持有一个 `GameClient`。`WorldPresentation` 和 HUD 显式使用这个本地观察者，
不能从共享世界里推断“唯一玩家”。涉及观察者的台词显示在 HUD，其余台词显示在头顶。
点头和挥砍都由模拟发布角色动作序号，各观察者据此播放动画。
相机、音频监听器、菜单、曝光和示例光照仍属于本地表现。

## 验证范围

CPU 测试覆盖双玩家独立输入与确认、并行交互、人工回答、各自背包和无玩家世界。
TCP 测试覆盖抢占同一角色、断线释放、重新选角、控制权切换、巡逻恢复、AOI 进出、远处队员查看和坐骑同步。协议限制见[网络同步](simulation/network-sync.md)。
