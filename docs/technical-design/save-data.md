# 存档与继续游戏

角色、队伍、势力、装备和武器从 `runtime/server/saves/01/` 下的 YAML 读取。现世大陆的基础地形、地点和道路从 [地图资源](map/README.md) 读取。存档通过 `continent` 的稳定字符串 `id` 和内容 `version` 选择大陆，不重复保存完整地图。文件相对工作目录打开，和 `shaders/` 一致。
构建目录的整个 `runtime/` 链接到源码树。同一个 checkout 的各个构建目录共用 `runtime/server/saves/`，
其中 `01` 是随游戏提供的可编辑槽位。游戏保存时会直接写入源码树，覆盖该槽位会修改 Git 跟踪的文件。

Server 启动时读取指定的槽位。Client 暂不支持 F12 快速保存、命名保存或游戏内读档。要切换存档，修改 `default_save` 后重启 Server。

[Server 配置](../../runtime/server/config.yaml) 中的 `save_root` 指定存档根目录，`default_save` 指定默认槽位名。
默认配置下 `01` 加载 `runtime/server/saves/01/`，新建 `Trip` 将七个 YAML 和 `terrain.bin` 写入 `runtime/server/saves/Trip/`。
名称为 1–128 字节，不能包含路径分隔符、控制字符、跨平台保留标点，也不能以空格开头或以空格、句点结尾；
不允许通过名称写到上级或嵌套目录。退出不会自动保存。

`GameServer` 用临时 `Save` 构造自己拥有的 `GameSimulation`。模拟拥有 `GameWorld`，后者在构造或调用 `load(Save const&)` 时消费 Save，
按依赖顺序装配势力、装备、武器、队伍和角色，不保留对 Save 的引用。
Save 负责 YAML 与 binary 记录、文件读写及引用校验；GameWorld 负责运行对象和快照。
两者都可以脱离 device、窗口和音频单独构造与测试。Server 按连接分配玩家身份，角色归属见[玩家与多人模拟](players.md)。

## 文件与记录

| 文件 | 记录类型 | 引用方 |
|---|---|---|
| `factions.yaml` | `SerializedFaction` | 队伍 |
| `equipments.yaml` | `SerializedEquipment` | 角色 |
| `weapons.yaml` | `SerializedWeapon` | 角色 |
| `parties.yaml` | `SerializedParty` | 角色 |
| `characters.yaml` | `SerializedCharacter` | 队伍、`session.yaml` |
| `session.yaml` | `SerializedSession` | 角色 |
| `continent.yaml` | `ContinentIdentity` | 大陆内容 |

初始数据和游戏进度共用这些分文件格式。`Save::write` 从完整运行快照生成所有记录，
写回对应职责文件。
每个角色只有一条完整记录，包括位置、观察角、巡逻、队员命令、背包、血量和手电筒状态。
保存浮点数时保留精确读回所需的有效数字。站在台阶顶面的角色读档后仍须满足相同的碰撞净空，见[外部缺陷记录](external-defects.md#5-reflect-cpp-0250-写入-yaml-时丢失浮点精度)。
每类记录按编号排序输出。文件损坏或关联不一致时明确报错，不静默重建初始世界。

世界数据文件是 YAML 序列，每条记录一项；`session.yaml` 是单个 YAML 映射。
字段必须写全：读取使用
`rfl::NoOptionals`，缺少原有玩法字段会解析失败，空列表要显式写成 `[]`。
角色和武器新增的 `model` 及其可选子字段通过 `rfl::DefaultVal` 提供默认值，不放宽原有字段检查；
模型配置随角色和武器记录保存，构建不会给已有进度补入新模型配置。

`keyid` 是身份，名称只是显示。同类编号非零、在本文件内唯一；重排文件或改名不影响引用。
编号重复时 `Save` 在读取阶段就明确报错，不会静默保留其中一条。

### 势力 `factions.yaml`

| 字段 | 含义 |
|---|---|
| `keyid` | 势力编号 |
| `name` | 势力名称 |
| `wars` | 可选的敌对势力编号列表，每对仅在一端记录一次，未列出默认 Peace |

例如在 Empire（1）下写入 `wars: [2]`，即可与 North Tribe（2）双向交战。读取时拒绝自指、未知编号和重复声明。Party 之间的临时敌对不写入存档。

设计里的“独立势力”是分类而不是势力，因此每个具体势力各自一条记录、各自一个编号。

### 世界时间

`session.yaml` 记录已结算到的连续游戏小时，跨午夜不归零。读档依次取 `southfield.hour`、`campaign.hour`、`world_hours`，都缺省时使用 `world.initial_hour`。旧档两处时间有差异时，以居民作息和日照原来使用的南田村时间为准。读档只同步时间，不重放旧事件。

保存时，已启用的南田村和征途都写入同一个世界时间。两者都未启用且时间已偏离初始值时，才单独写入 `world_hours`。

### 南田村经营状态

现世 `session.yaml` 的可选 `southfield` 绑定四个不同的角色编号 `merchant`、`host`、`traveller`、`farmer`。钱货只保存在角色背包。省略整个字段的存档不启用经营，不自动插入 NPC。

`guest` 指向住客，`checkout` 是到期小时，空床时两者为零。`courier` 可指定往返市场和旅店的信使，行程由角色的 `journey` 保存。`quotes` 保存每个人获知的库存、报酬和报价时刻。`robberies` 保存案发位置与时间、商人、匪徒、损失、战果和付款状态。每案的 `accounts` 分别记录知情人、直接来源、获知的损失和是否得知战果。只有店主拥有记录时，`arrival` 才表示当面获知消息的时间。旧存档缺少知情人时不会靠预计时间生成消息。读档不会重新触发抢劫或重复支付。存档不保存服务提示和休息操作。规则见[南田村第一版](../game-design/settlement-life.md#南田村第一版)。

击败劫匪时，`victor` 记录胜方 Party，`npc_victory` 记录当时是否全队都由 NPC 控制。此后换角、断线或 Server 重启不改变已挣赏金的保留期限。旧档缺少 `npc_victory` 时按 false 处理，保留未领取的赏金。

### 关系与执法

`session.yaml` 的 `relations` 可整体省略，默认没有任何记录。下面是一个独立示例，
使用 01 中的编号。游戏规则见[势力关系与战斗 AI](character.md#势力关系与战斗-ai)。

```yaml
relations:
  diplomacy:
    - {first: 1, second: 2, opinion: -60, status: War}
    - {first: 1, second: 3, opinion: 70, status: Alliance}
  grudges: [{holder: 4, target: 1}]
  crimes: [{offender: 1, faction: 3, assaults: 1, murders: 0, fine: 5, sentence: 0}]
  duels: []
  guards: [416]
  raids: [{raider: 424, faction: 3}]
```

- `diplomacy` 使用势力编号。每对只记录一次，状态为 Peace、Alliance、Truce 或 War。
  `factions.yaml` 的 `wars` 是零好感 War 的简写，不能与此处重复声明。世界存档统一写入 `diplomacy`。
- `grudges` 从 holder 指向 target。`duels` 中 first 和 second 为角色编号，每名角色最多参加一场。
- `crimes` 按角色与执法势力保存累计伤人、杀人次数、未缴罚金及剩余拘留秒数。fine 大于零代表通缉中。
- `guards` 为守卫角色编号列表，按角色当前队伍所属势力执法。`raids` 记录劫掠者角色与目标势力。
- 临时队伍冲突、任一成员遇袭产生的临时敌对、误伤宽容倒计时、当前 AI 目标不存档。移除 NPC 时清理所有引用该角色的关系。

### 弓箭状态

角色的可选 `archery` 为 0–100 的射术值，缺省为 0。编队的 `lob` 与 `focus` 分别保存抛射和集火开关，缺省关闭。箭矢消耗和补给通过背包数量保存。落地物品可含 `impact`，记录箭矢方向、附着目标、偏移、朝向、命中序号和盾牌拦截标志 `shield`。旧记录缺省为 `false`。骨骼索引和动画姿态不写入存档。箭脱离目标后仍可拾取。体力、当前箭种偏好、拉弓和飞行过程属于临时状态。

### 装备 `equipments.yaml`

| 字段 | 含义 |
|---|---|
| `keyid` | 资源编号，与 ResourceDefinition 共用 |
| `type` | `Head`、`Body`、`Foot` |
| `armor` | 护甲值 |

### 武器 `weapons.yaml`

| 字段 | 含义 |
|---|---|
| `keyid` | 资源编号，与 ResourceDefinition 共用 |
| `action` | `MeleeAttack`、`RangedAttack`、`ToggleLight`、`Torch`、`ChopTree`，缺省为近战 |
| `attack` | 攻击力 |
| `attack_duration` | 武器攻击时长（秒），默认 0.55 |
| `range` | 射程，米 |
| `model` | 模型节点、动画、局部变换和材质，见下文 |

### 树木与倒木

`session.yaml` 的可选 `trees` 数组保存树木；旧存档缺少该字段时为空。
每项包含 `keyid`、`definition` 和 `instance`：definition 保存 `trunk_radius`、`cuts_required`，
instance 保存 `position`、`cuts`、`fall_time` 和 `log_offset`。位置和位移均为三个 float 的数组。
地图树首次命中后才加入 `trees`。definition 的可选 `species` 保存树种，旧记录默认 `Oak`。预置树沿用相同字段。
definition 的 `landscape` 标记地图树，`yaw` 是绕 Y 轴旋转的弧度，`scale` 是等比缩放，旧记录默认分别为 false、0、1。instance 的 `ground_offsets` 保存三段主干相对于树根的地面高差，默认为零。载入后从地图树记录的根部 XZ 重建替换索引，不另存整片森林。

可选字段 `pruned`、`detached`（三个 bool）、`collected`（三个 bool）保存去枝、各段切下和拾取。
保留旧 `section_cuts`（两个 0..2 的计数）的读取兼容：旧状态为 `[2, 2]` 时三段均视为已切下。
缺失时均为 false／0，兼容此前的树木存档。`log_offset` 保留旧存档已移动倒木的位置，当前不再提供拖动操作。
保存入口检查编号唯一、数值有限、进度范围，以及未倒下不能去枝、未去枝不能分段、对应段未切下不能拾取的一致性。
重载保留加工进度和已拾取状态。既有运行存档不会自动补入树木或斧头；新内容来自更新后的模板。

### 队伍 `parties.yaml`

| 字段 | 含义 |
|---|---|
| `keyid` | 队伍编号 |
| `faction` | 所属势力编号 |
| `leader` | 队长角色编号；`0` 表示暂时没有队长 |
| `members` | 普通成员角色编号列表，不含队长 |
| `captives` | 俘虏角色编号列表 |
| `contracts` | 可选，按签约顺序保存的服役合同，默认空列表 |
| `raid_zone` | 可选的队伍劫掠区，字段为世界坐标 `x`、`z` 和正半径 `radius`，单位米。缺省不主动拦路。见[野外匪帮](continent.md#野外匪帮)。 |
| `formations` | 可选，默认为空。每队编号 1–9，按队保存 [阵型约束](../game-design/party.md#阵型约束) `adherence`（`Strict` 或 `Flexible`，旧存档缺省为 `Flexible`）。保存成员顺序、指挥官、阵型（含无阵型 `Unformed`）、命令、锚点、朝向、目标、间距、列数、可选的排数或层数 `depth`（0 自动）、楔形夹角 `wedge_angle`（默认 90°）、射击和蹲姿、士气、训练、溃退和齐射计时。成员必须是本队非玩家普通成员且命令为 Follow，不能重复编队。见[编队操作](../game-design/party.md#编队操作)。 |

一份合同记录普通成员 `member`、离队后返回的其他队伍 `home_party`、签约时的 `type` 和 `weekly_wage`、距发薪剩余的游戏小时 `hours_remaining`（大于 0 且不超过 168）与连续欠薪周数 `missed_weeks`（0 至 2）。一个成员最多一份合同。读档不重新签约或扣签约金。

队伍保存具体角色的编号，每个角色只保存一份数据。框选及其临时命令不写入存档，读档后按原编队执行保存的命令。
队长单独放在 `leader` 中，不得同时出现在 `members` 或 `captives`。
两个列表各自无重复且互不重叠，列表内角色及队长的 `party` 必须指回本队。
每个角色必须且只能作为所属队伍的队长、普通成员或俘虏出现；不再允许未部署状态，也不会推断或自动补齐成员。
默认存档 01 的队伍 1 包含普通成员 3 和开局即 Follow 的士兵（1301–1330）。这些士兵没有雇佣合同，初始编队见[编队操作](../game-design/party.md#编队操作)。已有自定义种子／旧进度若存在未列出的角色，需显式修正其队伍记录。
运行期通过一次性的 `Party::restore_roster()` 整体链接，先校验所属队伍、队长重叠、空指针和重复成员，
成功才提交；失败不提交部分名单，成功后不能再次装配覆盖。运行期变更见[角色](character.md#身份与队伍关系)。

### 角色 `characters.yaml`

| 字段 | 含义 |
|---|---|
| `keyid` | 角色编号，非零且唯一 |
| `name`、`age` | 基础信息 |
| `gender` | `male` 或 `female` |
| `party` | 所属队伍编号 |
| `courage` | 勇气，范围 0–1，默认 0.5 |
| `morale`、`routing` | 个人士气（0–1）和溃退状态。默认满士气、未溃退。编队士气在模拟时由存活成员重新计算。 |
| `combat_behavior` | 可选，默认 `Defensive`，另支持 `Aggressive`。见[战斗 AI](character.md#势力关系与战斗-ai) |
| `renown` | 角色声望，默认 0 |
| `recruitment` | 可选，省略时为 Companion，外队 NPC 默认不可招募。只有显式配置 Volunteer 或 Mercenary 才开放普通 NPC 招募。示例 `{type: Mercenary, signing_bonus: 4, weekly_wage: 3, minimum_renown: 0}`。类型为 Companion、Volunteer 或 Mercenary。详见[士兵服役](dialog.md#士兵服役) |
| `level` | 整数等级，最小为 1；`CharacterLevel` 默认值为 1，读取或赋值小于 1 的值会报错 |
| `equipment` | 装备槽位，每项为 `[装备类型, 装备编号]` 对 |
| `main_hand` | 唯一主手的资源编号，`0` 表示空 |
| `stowed_bow` | 战斗中临时收起的远程武器编号。非零时该武器必须在背包中，当前主手必须是近战武器。旧档缺省为 0，不从背包猜测 |
| `movement_profile` | 可选，Server 动作配置 ID。省略时使用普通角色移动逻辑 |
| `control_style` | 默认 `Combat`，选择 `Gestures` 启用指向与趴下 |
| `model` | 模型节点、动画、局部变换和材质，见下文 |

玩家 ID 与角色编号独立。默认世界没有预先绑定的角色，角色 2 是 AI 示例，也可以被选中。

自主巡逻的 assignment 保存在对应角色的 `characters.yaml` 记录中：`patrol_route` 引用当前 scenario 的命名路线，空字符串或省略表示未绑定。路线的 waypoint 定义继续归 map/scenario 所有。命中 [地图 routines](map/README.md) 的居民由日程控制器驱动。日程居民读档后从当前位置走到当前时段的目的地。
普通 waypoint 巡逻可选保存 `journey`。其中 `target` 是从 0 开始的目标站序号，`wait_remaining` 是当前站剩余秒数，`arrival_radius` 是到达半径。命名路线的 `stops` 为空，未命名路线保存各站 x、y、z、wait_seconds、sprint、market 和 sell_grain。market 为交易对象 CharacterId，0 表示无交易。旧档无进度时沿用原路线初始化逻辑。停站计时扣除上次低频更新后已过的时间。路线事件队列、碰撞缓存和队伍包围范围在读档时重建。

未命名路线可在 `journey.caravan` 启用[自主贸易](../game-design/world-simulation.md#商队)。首站位于出发地，`market` 指定供货人。初始行程可只写首站和聚落入口，`target` 为 0。出发后 `stops` 保存本次往返的实际路线。省略 `caravan` 继续使用原定行程和 `sell_grain`。

- `max_lots` 是两种在途货物合计的批数上限。`bids` 按买家 `buyer` 和商品 `item` 记录每批件数 `quantity` 和开局整批估价 `price`。买家为首站供货人时表示回程订单。可选的 `observed` 记录最近当面获知的整批价 `price` 与连续游戏小时 `hour`，价格为 0 表示暂不收货。
- 可选的 `cargo` 和 `backhaul` 分别保存去程与返程商品 `item`、每批件数 `quantity`、每批进价 `cost` 和剩余批数 `lots`。货物和钱仍保存在人物背包，护卫合同保存在队伍中。读档沿用当前行程和合同。

NPC 的 `attack_recovery` 保存剩余攻击冷却。受击中的 `hit_reaction` 记录反应计时器距其上限的秒数。普通 AI 已出手的近战攻击沿用 `thrust` 字段，保存方向 `direction`、归一化时间轴上的秒数、是否空手和已命中的角色编号。缺少方向的旧记录按 Thrust 恢复。伤害和射程从角色及武器定义恢复。旧档缺省为无冷却、无受击、无待结算攻击。玩家动作和带位移动画不使用该字段。

`patrol` 表示角色是否仍执行巡逻。对话暂停巡逻时保持 true；队员命令取代巡逻后为 false。路线引用保留，清除命令再读档仍保持待机。

### 角色与武器的 `model`

模型配置属于武器定义；多个角色可装备同一资源定义，外观资源共享，每个角色保持独立 scene::Model 和动画。
资源、装备、武器的关联见 [装备与手持物品](equipment.md)。当前种子完整示例见
[`characters.yaml`](../../runtime/server/saves/01/characters.yaml) 和 [`weapons.yaml`](../../runtime/server/saves/01/weapons.yaml)。

| 字段 | 含义与默认值 |
|---|---|
| `path` | 相对 asset root 的 OBJ/glTF/GLB 路径；`builtin:flashlight` / `builtin:torch` 为程序生成手电筒 / 火把；空路径为角色占位几何，武器空路径不装配显示实例 |
| `transform` | 整个模型的局部变换，默认单位变换 |
| `nodes` | 可选节点数组；非空时替换文件节点层级，复用文件中的网格；带蒙皮的文件禁止替换绑定层级 |
| `animations` | 与显式节点配套的动画片段数组；未提供节点时保留文件自带节点和动画 |
| `material` | 可选的 PBR 参数和外部贴图覆盖，作用于模型各网格对应的字段 |
| `eyes` | 相机挂点名称，默认 `Eyes`；空字符串使用角色配置眼高 |
| `first_person_hidden_nodes` | 第一人称隐藏的头部节点/骨骼及后代，默认 `[Head]`；空列表不隐藏模型部分，独立头盔仍隐藏 |
| `eyes_offset` | 相对 `eyes` 节点的局部变换，格式同 `transform`，默认单位变换；`eyes` 为空时忽略 |
| `weapon_mount` | 角色模型的主手挂点名称，默认 `RightHandGrip` |
| `motion_profile` | 只影响[角色表现](character.md#动画与蒙皮边界)。`Knight`、`Bandit` 和 `Villager` 各自标定走跑步幅并支持屈膝下蹲，`Villager` 另有劳作姿态，`Remiel` 启用专属骨骼动作。`Clips` 使用通用动画规则。`DirectionalClips` 保留相同的走跑速率，在共用人形骨架上启用方向修正。默认 `Standard` 兼容旧存档。 |
| `animation_bindings` | 可选的角色动作到模型片段名映射，键使用 `CharacterAnimation` 的名称，例如 `{Idle: Stand, Attack: Slash}` |
| `idle_animation` | 角色待机循环动画名称，默认不播放 |
| `move_animation` | 位置移动时的循环动画名称，默认沿用待机 |
| `run_animation` | 加速跑时的循环动画名称，未配置时沿用移动动画 |
| `attack_animation` | 角色自身的攻击片段名称，默认不播放，与武器动画独立 |
| `death_animation` | 死亡时单次播放并停留末帧；未配置时保留程序倒地表现 |
| `crouch_animation` | 站立到蹲姿的片段；按模拟下蹲进度采样，站起时反向采样 |
| `action_animation` | 玩家 N / 武器左键单次动画名称，默认不播放 |

旧版存档可能省略 `motion_profile` 或将默认值写为 `Standard`。读档时，这两种记录中位于 `models/characters/runtime/` 的 `knight.glb`、`bandit.glb`、`villager.glb` 分别迁移为 `Knight`、`Bandit`、`Villager`，下次保存写出迁移结果。显式选择其他值时保留原配置。使用 Remiel 的指向与趴下输入还需要角色设置 `control_style: Gestures`。

角色模型可以只绑定实际支持的动作。新绑定优先，其余槽位兼容旧字段：`Idle` 对应 `idle_animation`，
`Walk` 对应 `move_animation`，`Sprint` 对应 `run_animation`，`Attack` 对应 `attack_animation`，
`Death` 对应 `death_animation`，`Action` 对应 `action_animation`。
武器仍使用 `action_animation` 配置自己的轨道。`animations` 用于定义片段数据。

角色的 `movement_profile` 指向 `runtime/server/<id>.motion.yaml`，例如 [villager](../../runtime/server/villager.motion.yaml)。
旧村民存档需要补上 `movement_profile: villager` 和模型的 `animation_bindings`，参见 [seed](../../runtime/server/saves/01/characters.yaml)。
`Idle`、`Walk`、`Sprint` 是状态机的循环入口，其余动作可选。省略起停和过渡动作时直接切换循环。
`speed_from` 和 `speed_to` 单位为米每秒，`turn` 单位为度，正数向左。
`next` 指定过渡结束后的循环，`next_phase` 是该循环的归一化时间，取值 `[0, 1)`。
`attack_window` 是从 0 到 1 的攻击命中时间区间。每个动作的 `duration` 为正数，单位为秒。

`transform` 包含 `translation`、`rotation_degrees`、`scale`，均为三元素数组，默认分别为
`[0, 0, 0]`、`[0, 0, 0]`、`[1, 1, 1]`。旋转使用 XYZ Euler 角并转换为四元数。
例如 `eyes: Head` 配合 `eyes_offset.translation` 可将相机放在头骨骼前方的双眼中点；
`eyes_offset.rotation_degrees` 校正骨骼轴向，平移使用该节点的局部单位，随后随节点及模型缩放。
已有配置不填 `eyes_offset` 即保持原行为；完整跟随规则见[角色](character.md)。
节点包含必填 `name`、可选 `parent_index`、`mesh_index` 和 `transform`；索引从 0 开始，
父节点必须在子节点前面。无 `mesh_index` 的节点是挂点。局部变换属于节点，没有独立 correction 字段。

动画片段包含 `name`、`channels`；每个通道包含 `node`、`path`、`times`、`values`，
`path` 为 `Translation` / `Rotation` / `Scale`，值是三元素数组，旋转值单位为度。
可选 `interpolation` 为 `Step` / `Linear`，默认 `Linear`。时间必须非负且严格递增，
通道与节点约束沿用[模型动画契约](resources.md#模型资源与实例)。

材质支持 `base_color`（RGBA，默认全 1）、`metallic`（默认 0）、`roughness`（默认 0.8）、
`emissive`（RGB，默认全 0）、`normal_scale`（默认 1），以及可选贴图路径
`base_color_texture`、`metallic_roughness_texture`、`normal_texture`、`emissive_texture`。
默认使用 GLB 中每个网格的材质。YAML 显式设置的参数和非空贴图路径分别覆盖对应字段，其余字段沿用 GLB。
无内嵌材质的模型使用上文列出的参数默认值和渲染器的[回退纹理](lighting.md)。
外部贴图路径相对 asset root，通过 YAML 指定。底色和自发光使用 sRGB，MR 和法线使用 Linear，MR 的 G/B 通道分别为粗糙度/金属度。
配置外部法线贴图时，刚性网格在需要时生成切线，蒙皮网格使用模型自带的切线。AO 尚不支持。

Save 在入口校验配置数值、显式节点和动画，不加载外部素材。实际装配时再校验文件中的网格索引、
所选动画和挂点是否存在；失败不发布模型借用。运行对象与快照都保留完整配置，保存时会原样写回。

### 角色移动速度

`characters.yaml` 每个角色可选 `base_walk_speed`（基础行走速度）和 `run_speed_bonus`
（奔跑额外速度），单位米/秒，默认均为 `1.4`；须为有限且非负数。
例如与 `level` 同级写入 `base_walk_speed: 8`、`run_speed_bonus: 6`。
只有 Run 和 Sprint 受敏捷影响，公式见[角色](character.md#构造和移动)。
可选的 `stride_scale` 表示角色在原始尺寸下相对基准角色的步幅倍率，须为有限正数。
配置后，地面移速乘以总步幅倍率的 `2/3` 次方。总步幅倍率包含整体和腿高倍率。省略时，移速独立于体型。
装配时由 `Character` 校验，save 保留原始参数，不重复写入体型倍率的效果。

### 角色跳跃高度

`characters.yaml` 每个角色可选 `jump_height`，与 `level` 同级，单位米，默认 `0.5`。
例如 `jump_height: 2` 表示脚底相对起跳支撑面最高上升 2 米；碰到头顶障碍时会提前停止上升。
数值必须有限且非负，由物理组件构造时校验；装配后用于计算起跳速度，save 保留该值。
旧存档省略时保持原跳跃高度，重力和最大运动步长仍使用程序默认值。

### 角色体型

角色还可配置 `body`，字段为米制的 `half_width`、`height`、`eye_height`、`step_height` 和
`ground_snap_distance`。省略整个字段时沿用默认人体参数；提供时需写全五项。
装配时由 `Character` 校验身体参数，快照和 save 保留该体型。模型的 `transform.scale`
仍须按素材单位独立配置，与碰撞尺寸匹配。
已有槽位不会自动添加新角色；从更新后的 template 新建槽位才能看到新增角色。

### 会话 `session.yaml`

默认存档的玩家列表为空。角色由连接成功后的玩家选择。

```yaml
players: []
example: 2
```

`GameServer` 读档时以空列表覆盖旧的 `players`。运行中的连接不写入世界存档。玩家暂时接管的 NPC 仍保留原先的巡逻路线、商队进度或队员命令。
独立加载 `Save` 的离线测试仍可显式指定绑定。`players[].keyid` 必须非零且唯一，`character` 必须指向已有角色，同一角色不能重复绑定。
`example` 是 AI 演示角色编号，`0` 表示没有。
旧 `session.yaml` 中显式的 `ambient_patrols` 在读取时迁入角色记录；若两处指定不同路线则拒绝读取。下一次保存只写角色中的 `patrol_route`。缺失的 assignment 不从模型文件名推断。

## 读取、校验与装配

`Save` 先把存档文件读成记录，再校验，最后才由 `GameWorld` 建对象：

1. `Save` 读七个 YAML 和会话指定的地形数据，检查同类编号重复。
2. `Save::validate_references` 检查每个引用：会话的各条 `players` 绑定、`example`，队伍的 `faction`、
   `leader`、`members`、`captives`，以及角色的 `party`、`equipment`、`main_hand`。玩家编号为零或重复、角色重复绑定或不存在，都会在这一步失败。悬空引用是数据错误，
   在碰任何运行期对象之前就失败。`GameWorld` 从已校验的记录装配对象，不重复检查 ID 唯一性和引用是否存在。
3. `GameWorld::build_world` 按依赖顺序建对象：势力 → 装备/武器 → 队伍 → 角色。因为第 2
   步已经保证引用成立，这里的查表不会再失败。
4. `GameWorld::link_party_members` 最后通过 `Party::restore_roster()` 一次性链接每队的队长、成员和俘虏。该装配接口使用入口已校验的归属和唯一性，不再次遍历检查。
5. `GameWorld` 从玩家绑定表装配各自的控制器，用 `save.example()` 取出 AI 示例（`0` 时跳过）。
   `GameServer` 在选角成功后绑定角色。`GameSession` 从包含本人绑定的快照中读取角色位置，构造本地 `PlayerView`。

`GameWorld::load(Save const&)` 先清空对话、冷却和交互目标，释放角色名单借用，再按依赖的
逆序销毁旧角色、队伍及其资源，随后执行与构造相同的完整装配和状态恢复。
大陆和对话目录保持不变，NPC 主动对话的初始等待重新计时；不保留对 Save 的引用。
旧角色、队伍、装备、武器、势力及活动对话的指针和引用均失效，调用方必须重新查询。
这是先清空再构建的接口：构建失败不恢复旧世界，必须成功重试 `load()` 后才能查询或更新世界。

角色借用模拟侧队伍，队伍名册只保存角色 ID；队伍先建、成员后装配，`Party` 因此允许暂时没有队长。

除了编号和引用，读取还检查防具类型与所在槽位一致、附加定义能解析到同编号资源、队伍列表无重复、队长与普通成员
及俘虏互斥、角色与队伍关系双向一致。

## 运行进度与写入

存档记录与 runtime 对象分开：载入记录先构造 `CharacterInit`，再创建独立的 `Character`；不把存档 aggregate 留作可变的配置对象。YAML 文件布局和字段保持原约定。

`GameWorld::snapshot()` 在 `game/world/world-save.cpp` 把运行中的角色、AI 和队伍转换为 `SerializedWorld`。`Save::write()` 接收这些记录，校验后写入 YAML。
`GameSimulation::save_data()` 在完整 tick 结束后生成快照，调用方取得结果后可写盘。tick 和输入确认编号属于本次会话，不写入存档。当前 Server 的运行循环没有调用这个接口。

`characters.yaml` 的每条角色记录还包含以下运行状态字段：

| 字段 | 含义 |
|---|---|
| `keyid` | 角色编号 |
| `x`、`y`、`z` | 脚底世界坐标，米 |
| `body_yaw` | 身体朝向，度 |
| `look_yaw`、`look_pitch` | 相对身体的观察角，度 |
| `patrol` | 是否执行绑定的 example 或 ambient 路线；跟随或等待时为 false |
| `companion_order` | `None` 保持原型控制行为，`Follow`/`Wait` 恢复为对应模式的 `AiCharacterController` |
| `bag_capacity` | 背包重量上限，单位克 |
| `bag` | `{keyid, quantity}` 列表，记录资源编号和数量；空背包必须写 `[]` |
| `health_lost` | 已损失生命值；可选，默认 0，必须有限且在 `[0, max_health]` 内 |

背包堆叠按资源编号排序写出。读取和写入均拒绝未知资源、重复编号、零数量和超重，
重量使用内置资源目录计算，不信任存档提供的重量或定义。世界恢复时以保存容量重建背包，
恢复所有角色的物品；背包条目只保存编号和数量，读取时按编号经 `find_resource` 取定义。
初始角色同样显式指定位置和背包，装配不额外随机生成位置或发放物资。
编辑角色记录即可同时修改角色基础信息和运行状态。
`health_lost` 通过 `rfl::DefaultVal` 在缺省时视为未受伤，不改变其他必填字段；死亡从血量推导，
不重复保存标记。攻击进度、受击硬直和序号不保存；死亡角色加载后保持最终倒地姿势。

读取检查坐标与角度有限、观察角在角色允许范围内；运行期构建角色时再检查大陆边界和碰撞。
招募会停止示例巡逻并设为 `Follow`；跟随／等待与巡逻分别保存，重启后恢复同一命令。
命令只允许用于有队长的队伍中的普通成员，不能与巡逻同时启用；队长、俘虏及无队长队伍不可携带命令。
玩家角色仍由玩家控制；入口拒绝为玩家角色恢复 AI 队员命令。招募玩家只变更队伍关系，不替换控制器或添加跟随命令。

当前不保存跳跃速度、巡逻当前路点、对话和相机模式／缩放；重启默认使用斜视角，空中角色以
零初始速度继续下落，原型图房屋巡逻从最近的三维路点接回路线，未启用最近路点恢复的场景巡逻从初始路点重新开始；具体路线见[大陆设计](continent.md#可进入的巡逻房屋)。

写入先校验完整快照，再写入七个 `.yaml.tmp` 和 `terrain.bin.tmp`。全部成功关闭后，`Save` 创建 `.save-ready` 标记，再逐个替换正式文件。全部替换完成后移除标记。
进程在替换途中退出时，下次读档或覆盖会先完成余下的替换，然后读取同一次保存的全部文件。没有标记的临时文件来自未提交的写入，读档忽略它们。

## reflect-cpp 约束

`std::map` 只有在键是字符串或数值时才编码成 YAML 映射（对象形式）。键不满足这个条件时
（枚举键就是这一类），reflect-cpp 改用 pair 序列，因为 YAML 映射的键必须是字符串。
角色的 `equipment` 因此写成枚举与资源编号对；主手直接写一个编号：

```yaml
  equipment:
    - [Head, 4]
    - [Body, 5]
  main_hand: 1001
```

`Head: 1` 这种映射写法会被拒绝（`Could not cast to sequence`）。枚举本身按名字写，
例如 `[Head, 4]` 里的 `Head`。map 形式也保证每种槽位至多出现一次。

## 尚未实现

- 自动保存、启动时记住上次选择的槽位，以及存档删除／改名。启动仍使用配置指定的槽位，可在主菜单手动选择其他存档。
- 世界版本迁移、完整控制器／物理状态的恢复。

## 测试数据

`tests/fixtures/saves/01/` 保存固定的测试世界，不依赖可编辑的运行存档。
`save_data` 校验这些夹具、语义错误、进度往返、连续替换、写入失败保留旧进度及损坏进度诊断；
命名存档回归检查槽位枚举、排序、Unicode 路径、同名覆盖、槽位独立性、非法名称与损坏进度诊断。
`runtime_save_data` 另行检查构建树中的 `runtime/server/saves/01/` 能否完整加载。
`character` 检查运行对象招募后的序列化结果。以上均为 CPU 测试，不能替代窗口内保存按钮和重启画面的实机验证。

## 玩家建筑

`session.yaml` 中的 `construction` 保存下一可用 ID 和工地列表。缺少 `walls_initialized` 的旧档保留全部已有工地，首次装配时追加长风城的墙段。`defenses_initialized` 独立标记城防设施的首次装配，`defenses` 按城镇或队伍保存警情。存档中的岗位引用现有角色，恢复时不会添加默认存档才有的守军。损毁、修复、库存和警情恢复见[动态建筑](construction.md#存档与恢复)。其他带地基的预置建筑继续使用下节的 `ruins`。

## 地形编辑

新存档在 `session.yaml` 中设置 `terrain_binary: true`，同目录的 `terrain.bin` 保存所有已修改的 Brick 和水循环状态。`session.yaml` 中的 `ruins` 保存已经坍塌的建筑 ID。
未编辑且尚未推进时间的初始世界使用空水文记录，按地图生成初始河湖。每次保存都会重写该文件，覆盖存档时会清除上次的地形修改。
旧存档缺少该标记时仍读取 YAML 中的 `terrain`，下次保存自动转为 binary。
标记为 true 时，文件缺失、截断、版本不支持或同时存在非空 YAML 地形记录都会导致读档失败。

所有整数采用 little-endian。文件头依次为 ASCII `LC1T`、uint32 格式版本 8、uint64 Brick 数量。读取版本 2 时按每步 0.25 秒恢复已推进时间。开发期版本 1 的 binary 文件不再读取。
每个 Brick 依次存储三个 int32 全局坐标、uint16 采样数和交错排列的 int16 density、uint8 material。
均匀 Brick 存 1 组，其他 Brick 存 512 组，X 变化最快，其次是 Y、Z。
Brick 之后依次为 uint64 水文步数、uint64 已推进的水流纳秒数（版本 3 新增）、float64 天气累计世界秒数（版本 6 新增）、float64 水流剩余秒数、float64 大气水量、uint64 流域数及各流域的 float64 径流体积，
版本 5 起依次写每个流域的地下水和积雪水当量（两个 float64，单位 m³）。版本 2 至 5 的天气时间从已推进的水流时间与剩余秒数之和恢复。
版本 2 至 4 没有独立储量。装配旧世界时，从泉眼流域原有径流中划出不超过初始含水量的部分作为地下水，积雪从零开始。
再写 uint64 水柱数，每列为三个 int32 格点坐标、float64 水深（版本 2 至 6 为 float32）和两个 float32 水平单位宽流量（X、Z，m²/s）。版本 2 和 3 的初始流量按零恢复。浮点值按原始位模式以 little-endian 保存。
版本 8 在水柱后追加 uint64 区域河湖格数和每格的 float64 水深（米）。只包含底图初始有水的格点，按行从北到南、行内从西到东排列，干涸后仍保留零水深。旧版和空记录按底图初始化区域水深。区域流量由水位和地形求出。
`GameWorld` 在装配角色前恢复地形、建筑坍塌记录和水循环状态。未修改区域由基础地图生成，Mesh 和 GPU 资源在运行时重建。

## 大陆选择与内容版本

种子存档的 `continent.yaml` 为单个映射：

```yaml
id: present
version: 4
```

保存进度时仍写入 `continent.yaml`。`id` 是内容标识，不是显示名称；
内容版本不依赖存档文件布局。`prototype` 保留 version 1，`present` 只接受 version 4。v4 扩展了大陆路网、聚落地基和居民作息，并重新导出了地形。
新版使用 `present.yaml` 和 `present-terrain.png`，配套角色位置在 `runtime/server/saves/01/`。
旧地图上的建筑编号、角色高度、流域和挖填记录不适用于新地图，不提供旧版迁移。
未知标识、不支持的内容版本和缺失字段明确报错，不回退到默认地图。

`GameWorld` 按存档标识构造并拥有大陆，快照从实际大陆读取标识。
`load()` 只接受与现有大陆相同的标识和内容版本；不匹配时在清理旧世界前拒绝。
切换大陆需重建会话，以协调地图显示与相机借用。

已保存槽位的大陆文件不会被种子安装覆盖。
当前未实现随机生成或基础地图内容版本迁移；改变地图空间布局时需显式考虑内容版本兼容性。

## 角色体型与动作配置

角色记录中的 `body` 保存原始站立尺寸，`proportions` 保存整体与腿高的倍率，
`base_walk_speed`、`run_speed_bonus`、`stride_scale` 和 `jump_height` 保存移动参数。
`crouch_amount` 保存 0～1 的下蹲进度，缺省为 0；装配先恢复碰撞高度，再检查出生空间。
保存不会把已缩放或下蹲后的尺寸写回 `body`。比例调整规则见[角色](character.md#角色比例调整)。

## 采矿点

`session.yaml` 的可选 `ore_nodes` 保存矿点列表，缺省为空。每项包含 `keyid`、`definition` 与 `instance`。
定义包含 `radius`、`height`、`respawn_seconds`；状态包含 `position`、`remaining`、`produced`、三个 `drops` 标志、已恢复秒数 `recovery`、轮次 `round` 和各掉落的世界位置 `drop_positions`。
位置、尺寸、计数及恢复时间在 Save 入口校验。未拾取掉落随矿点保存，拾取成功才清除对应标志。游戏暂停时不推进恢复计时；读档继续原有进度。
旧存档未记录掉落位置时保留旧位置；新采出的每份物品保存实际命中位置，读档不重新计算。
具体产出与工具规则见 [PigIron](../game-design/resources/pigiron.md)。

## 主动丢弃物品

`session.yaml` 的可选字段 `dropped_items` 保存尚未拾取的物品。每条记录包含资源编号 `resource` 和世界坐标 `position`，代表一件独立物品。铁盔条目可用 `fit_half_width` 保存丢弃者按体型倍率缩放后的半身宽，骑乘时仍按骑手自身尺寸计算。字段缺失时使用默认体型。旧存档缺少 `dropped_items` 时按空列表读取。

## 征途

`session.yaml` 的可选 `campaign` 由 GameWorld 持有，随 WorldSnapshot 发布。未写入此字段的旧存档沿用原规则。随附存档 `01` 启用[征途](../game-design/campaign.md)。玩家通过 SocialRequest 提交动作，目标为角色编号或据点的 Party 编号，物品用资源编号表示。

`markets` 保存商人、粮价基数、田主、产量和收获计时。可选的 `sign` 用名称绑定[地图上的招牌](continent.md#商人招牌)，所属商人由 `vendor` 指定，和农田的 `owner` 无关。一个招牌只能绑定一位商人。读档时拒绝未知或重复绑定，旧存档没有绑定时保留原有交易功能。

市场可选的 `economy` 关联[聚落生产和消费](../game-design/world-simulation.md#聚落生产和消费)。`industry` 为 `Farm`、`Mill`、`Pasture`、`Forest`、`Mine` 或 `Town`，`land` 为可耕地块数，`residents` 指向居民 Party。店主可以属于另一支队伍。结算进度共用世界日历，读档不会再次发放工钱。旧档未指定此字段时保留原市场规则。

市场可选的 `materials` 为额外的材料报价。每项指定资源编号 `item`、每笔件数 `quantity` 和从玩家角度计算的整笔买价 `buy`、卖价 `sell`。同一商人在此处只能为一种材料报价一次，数量和价格均为正数，回收价不能高于售价。启用聚落生产后，本地供需报价优先。其余粮袋、木材和装备沿用[市场规则](../game-design/campaign.md#贸易与农田)。库存和货款来自 `characters.yaml` 中商人自己的背包，读档不自动补货。

`camps` 引用带 raid_zone 的 Party，保存控制方、接单者、赏金和补员计时。`reports` 记录见证人、当事人、最近获知的据点事件、时间和好感。`wounded` 保存伤者、俘获者和剩余恢复时间。

可选的 `campaign.journal` 按[任务笔记](../game-design/campaign.md#任务笔记)保存角色听到的线索和亲历的委托。每条记录包含角色 `actor`、类别 `kind`、目标 `target`、报酬 `reward`、据点悬赏发单商人 `issuer` 和按发生顺序排列的 `notes`。目标为据点 Party 或市场商人。笔记只存阶段和连续世界小时，界面根据当前语言和角色姓名生成正文。最后一条笔记决定是否结案。

`Heard` 表示线索。悬赏线索的商人和报酬来自听到的报价，不设置据点的 `contractor`。接单时用成交条件替换报价。商人当面委托补粮或角色买下农田时，也会替换对应的线索。

旧档没有笔记时，装配世界按当前时刻补记已有田产和未结悬赏的现状，不推测此前的交易。旧悬赏没有发单人，首次加载时指定距据点中心最近的存活 NPC 商人（排除接单人），保存后沿用。没有合适商人时暂不能领赏。

`horses` 按马匹保存 keyid、owner、rider、位置和朝向。`health.lost` 是已损失的生命值，`ai` 记录逃跑时间和威胁位置，`reaction`、`speed` 用于恢复表现。旧马匹记录缺少这些字段时按满血静止加载。死亡的马不能有骑手。骑乘时以马的位置为准，读档重建对运动状态的借用。角色记录的 `fall` 保存起身前剩余秒数及惯性速度。箭矢的 `impact.horse` 和 `impact.attached` 分别引用马和人，两个编号空间互相独立。

玩家和 NPC 的等级、钱货、装备、商路进度和俘虏归属仍由角色及队伍记录负责。
