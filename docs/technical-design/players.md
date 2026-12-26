# 玩家身份与本地多人模拟

`PlayerId` 表示玩家身份，`CharacterId` 表示角色身份，两者是不同类型、不同编号空间。
存档中的角色 `keyid` 在运行查询边界转为 `CharacterId`，YAML 格式不变。
玩家到受控角色的绑定来自存档，保存格式见[存档](save-data.md#会话-sessionyaml)。
同一角色最多绑定一个玩家；世界可以没有玩家，也可以同时有多个玩家。

## 输入与绑定

`Application` 在启动和读档时调用 `GameSimulation::connect(PlayerId)`。未知身份在绑定入口报错。
返回的 `Connection` 是 [GameClient](../../liblc1/include/lc1/game/session/game-client.hpp) 的进程内实现，借用的模拟必须比连接长寿。绑定不提供认证或独占登录语义。

`GameSession` 通过 `GameClient::send(ClientInput)` 提交控制输入、装备和丢弃请求。消息不携带可更换的玩家 ID。
返回值是该玩家的输入序号。客户端从后续快照的 `input_sequence` 和 `input_tick` 读取消费进度，提交时无需知道服务端会在哪个 tick 处理。控制权请求单独通过 `transfer_control(CharacterId)` 提交。

GameSimulation 从存档确定玩家名单和初始角色绑定。人物面板可以请求控制存活且未被其他玩家控制的角色，simulation 在下一 tick 消费请求，释放原角色的 controller，并把 player controller 交给目标角色。当前绑定随七文件 save 保存。GameWorld 可以生成和移除 NPC；Connection 提交玩家输入和装备请求。
释放控制时通过绑定句柄提交空输入；销毁句柄本身不改变持久玩家身份。

每个玩家分别维护待消费输入、输入序号和消费确认，tick 仍属于整个世界。
输入合并和一次性消费约定见[输入](input.md)及[固定步长模拟](code-layout.md#固定步长模拟与线程交换)。
`GameWorld` 拥有各玩家持续控制值和稳定地址的角色借用；角色控制器读取对应控制值。
每个 tick 先推进活动角色和到期的远处角色，再按玩家 ID 顺序处理交互，最后统一更新对话。
同一对象的竞争遵循该顺序及现有对话互斥规则，共享交互仍按序执行。
对话按每个参与者的人工控制身份等待回答，NPC 请求门控也分别计算。
队伍可包含多个玩家；招募保留玩家控制器，跟随/等待命令只适用于 AI 成员。

## 快照与本地观察者

`capture_world(world)` 保留完整名册。连续发布时，`characters` 按 keyid 保存逐 tick 角色，只有这些记录参与姿态插值。仅因同队邻居而保留碰撞和对话资格的远方角色也可进入 `remote`。控制权列表用 `character_count()` 和 `character_at(index)` 按名册顺序读取可见行。按 ID 查询仍用 `character(id)`。完整存档直接读取 GameWorld。

`remote` 共享按 ID 排序的索引，每页 64 个位置。每个发布批次独占完整的页，变化时先复制对应页，再更换不可变角色记录。角色进入详细列表时清空原位置。连续 tick 只检查调度集合和调度结束后收到唤醒请求的角色。旧快照跨过一个更新、换档或增删角色时重建页。保留旧快照不会看到后续修改。

`party_markers` 按 Party 编号发布存活队长的 XZ 坐标、身份、势力和名册人数（含队长，不含俘虏）。没有存活队长的 Party 不提供单一代表坐标。内容不变时共享之前的摘要。它是地图数据接口，不改变现有地图显示。

`GameSimulation::snapshot()` 给宿主提供全部玩家的已完成 tick。`GameClient::presentation_snapshot()` 为绑定玩家生成表现快照。
`players` 中只有本人的记录包含输入确认、交互目标、对话选项、个人报价和操作反馈。其他记录只保留受控角色的 `CharacterId`，供控制权列表、编队和装备权限查询。
公开台词和动作仍由角色发布。玩家绑定、个人数据和动作序号取最新已完成 tick。

本地表现仍使用完整名册、角色背包、世界状态及共享的只读资源。上述筛选仅适用于 `PlayerSnapshot`。跨进程复制还需要单独定义 AOI、数据可见范围和编码。

`GameSession` 持有一个绑定句柄。`WorldPresentation` 和 HUD 显式使用这个本地观察者，
不能从共享世界里推断“唯一玩家”。涉及观察者的台词显示在 HUD，其余台词显示在头顶。
点头和挥砍都由模拟发布角色动作序号，各观察者据此播放动画。
相机、音频监听器、菜单、曝光和示例光照仍属于本地表现。

启动配置的 `local_player` 选择已有的本地玩家绑定，默认配置使用 `1`。
身份不存在时明确报错，不退回第一名玩家。
默认种子只包含一个玩家，可以在 `session.yaml` 增加绑定，或通过双玩家 CPU 测试验证。

## 宿主职责与验证边界

`GameSession::update()` 将宿主操作作为 `HostRequests` 交给 `Application`。世界倍率、调试地形编辑和存档管理都在宿主侧处理，不经过玩家连接。
正常挖掘和建造仍走玩家输入，规则在 `GameWorld` 结算。

CPU 测试覆盖双玩家独立输入与释放、独立确认、并行交互、人工回答、各自背包和存档往返，
以及没有玩家的世界。网络传输、身份认证、动态加入/离开、预测和回滚尚未实现。
