# Character：角色状态、模型与控制

当前角色支持站立和沿地面移动，表现层支持节点动画与四权重骨骼蒙皮；实现约束见[资源管理](resources.md#骨骼蒙皮)。主角、士兵和 NPC 都可以使用
`lc1::Character`；由玩家还是 AI 控制，不改变角色自身的类型。

角色属于游戏层，声明在 `include/lc1/game/character/character.hpp`，状态与动作请求处理在 `src/game/character/character.cpp`，
运动求解由角色拥有的 `CharacterMotion` 组件负责，见[角色物理](physics.md)，
与 `Continent` 和角色控制器一样使用 `lc1` 命名空间。角色持有唯一的 `scene::Transform`，外观资源和绘制由 `WorldPresentation` 负责，
场景层不负责角色的出生、行走或碰撞规则。

## 数据归属

| 数据 | 所属对象 |
|---|---|
| 世界位置与身体朝向 | `Character` 内部的 `transform_`，只保存一份 |
| 相对身体的观察角度 | `Character` |
| 身体宽高、眼睛高度 | 每个角色的 `CharacterBody` |
| 行走和奔跑速度 | `CharacterConfig::walk_speed()` / `run_speed()`，由敏捷计算 |
| 模型原点、单位、坐标轴的校正 | `ModelDefinition` 的根节点变换，随实例姿态参与绘制 |
| CPU 顶点和索引 | `Model` |
| GPU 顶点、索引和 BLAS | `WorldPresentation` 拥有共享 `GpuModel`；蒙皮变形缓冲与 BLAS 由每个帧槽独立拥有 |
| 绘制资源引用 | `WorldPresentation` 生成的 `DrawItem`，借用资源 |
| 玩家输入和控制决策 | `PlayerCharacterController` 解释输入并产生 `CharacterIntent`；角色不包含 `GameInputRouter`、`Window` 或相机 |
| 动作请求、期望速度与朝向 | `Character::update(delta, continent)` 及其 gameplay 规则 |
| 竖直速度、接地与碰撞求解 | 角色独占的 `CharacterMotion`，借用角色位置完成本次计算 |
| AI 巡逻目标与等待 | `PatrolAiCharacterController`，只通过 `CharacterIntent` 影响角色 |
| 队员跟随/等待 | `AiCharacterController` 的 `CompanionOrder` 模式，由队伍校验权限并下达命令 |
| 当前观察画面的相机 | 应用/场景，按需要读取角色眼睛位置和观察方向 |

角色世界坐标采用右手系、Y 向上，位置约定为脚底。身体 yaw 为绕 +Y 的右手旋转角，
单位为度，零角度朝向 −Z。观察 yaw 相对身体，正数向左；观察 pitch 正数向上。
当前分别限制在 ±85°、±89°，防止视线基向量退化。

`heading()` 是不包含俯仰的观察方向，`body_heading()` 是身体朝向，
`look_direction()` 是包含俯仰的完整观察方向。它们在抬头或向侧面观察时有意不同。

## 身份与队伍关系

`Character::config()` 只返回只读配置，外部不能改写角色编号、所属队伍或装备槽映射。
角色禁止复制、移动；注册表和对话中的角色借用因此保持对象地址稳定。
`CharacterId` 是角色 `keyid` 的强类型值，与 `PlayerId` 独立，不包含指针、槽位或代数。
`Party` 是可复制的值类型：势力保存编号，队长保存可选 `CharacterId`，普通成员与俘虏分别保存 ID 列表；
`has_member()` 只包含普通成员，不包含队长与俘虏，`has_captive()` 单独查询俘虏。
`GameWorld` 拥有 `Party`，角色在世界存续期间借用所属队伍。`GameWorld::parties()` 只提供按 ID 排序的只读访问。
snapshot 按此顺序复制 `Party`，因此世界中的招募或换队长不会改写已发布的 snapshot。
招募、换队长和命令仍属于 `Party`，角色参数只在操作期间借用。换队长通过显式传入的
`CharacterLookup` 查询函数解析 ID；`GameWorld::character(CharacterId)` 使用世界角色表解析，
`WorldSnapshot::character(CharacterId)` 只查询快照。`Party` 不保存查询函数或模拟上下文。
独立的 `CharacterMotion` 仍可移动，它不保存角色位置指针。

`Party::restore_roster()` 是一次性装配入口，完整校验后提交名单，不能用于覆盖运行中的队伍。
`recruit()` 同时更新来源、目标和角色所属队伍，先分配目标成员空间再修改关系，
失败不留下已转队却未更新成员关系的状态，保留原有控制器。
`change_leader()` 只允许提升本队普通成员或清空队长；原队长转为普通成员，俘虏不能提升。
新队长的伴随命令会清除，清空队长时清除成员伴随命令，避免保存无法恢复的无队长命令。

## 构造和移动

角色构造只需要大陆、初始世界变换、配置和可选身体参数：

```cpp
lc1::Character character{
    continent,
    {.position = continent.spawn()},
    lc1::CharacterConfig{},
    lc1::CharacterBody{}};

character.set_body_yaw(90.0F);
character.set_look_angles(0.0F, 20.0F);
character.move(continent, {0.0F, 0.0F, -0.5F});
```

构造时校验出生点、身体参数和世界变换。世界变换保持直立、单位缩放；
模型尺寸通过资源校正处理，实际碰撞尺寸通过 `CharacterBody` 设置。
`WorldPresentation` 读取 `character.transform().model_matrix()` 生成绘制项；角色不提供绘制接口。
默认身体参数同时用于当前世界角色和占位网格；未来支持不同体型时，表现资源也需要匹配相应体型。

`move(continent, displacement)` 接受以米为单位的 `vec3` 世界位移，当前要求 y 为零。
它借用大陆的碰撞查询，让身体沿障碍滑动，并把结果写回同一份世界位置。

`walk(delta_seconds, continent, direction, running)` 根据角色配置中的速度计算位移。
行走速度为 `4.5 + log(1 + agility())`，奔跑速度再加 `4.5`（单位米/秒）；AI 跟随的停步距离计算使用同一行走速度。方向投影到
XZ 平面，长度超过 1 时归一化，保留较小输入的模拟量强度，使用完整的非负有限时间计算位移。第一人称控制器使用 `heading()`，因此抬头不会减慢行走。

`update(delta_seconds, continent)` 从控制器取得意图后应用角色规则，是意图进入角色状态的唯一路径，并把
“应用 intent”与“推进物理”合并为一次状态更新。它先校验时间，私有 `apply_intent()`
校验完整 intent，再应用身体 yaw/朝向、观察目标和跳跃请求，不执行位移。
随后角色根据移动方向、奔跑和转身策略计算水平期望速度，交给 `CharacterMotion::update()`。
物理组件不接收 `CharacterIntent`，不读取玩家／AI 控制器，不决定行走速度或身体朝向；
它只处理物理运动并更新角色唯一的 `transform_.position`。状态归属、配置、时间细分与碰撞规则
以[角色物理](physics.md)为准。
`walk()` 和 `move()` 保留为角色自身的低层移动 API，供测试和特殊的世界级调整使用。

`move()` 不自动转身；`walk()` 按 `face_movement` 决定是否转身。第一人称可以侧移、后退；斜视角控制器通过 `face_movement`
请求身体朝向移动方向，由角色决定是否执行。

## 跳跃与接地

控制器通过 `CharacterIntent::jump` 发出一次跳跃请求，由 `Character::update()` 内部的
`apply_intent()` 转成 `request_jump()`，再由 `CharacterMotion` 根据接地状态更新竖直速度、高度和接地状态。
应用层使用按下事件而不是持续按住事件，避免落地后自动连跳；第一人称和斜视角控制器均支持
该请求。当前 Space 也绑定了相机回中，斜视角下会同时触发原有回中行为，按键分离留待输入设计调整。

“只有着地才能起跳”这条规则在角色侧：控制器的 `jump` 只是期望，空中请求会被丢弃。
日后加入眩晕、攻击状态或跳跃缓冲时，也应在 `Character::update()`/`apply_intent()` 一侧增加判断，
而不是让每个控制器各自复制。

地面高度来自 `WorldCollision::support_below()`，不再固定为 y=0。构造时若脚下有支撑面，
角色会贴到该表面；也可以直接在空中出生，第一次 `update(delta_seconds, continent, intent)`
会应用重力并落地。`update` 在着地时跟随缓坡和小台阶，离开边缘后进入下落，并在下落
过程中查询支撑面落地。默认跳跃高度为 0.5 米（脚底相对起跳支撑面的上升高度），使用重力计算起跳速度；
因此不能直接跳上 0.8 米高的展台，也不包含攀爬或翻越动作。空中请求被丢弃，不支持二段跳或跳跃缓冲；
零时间更新不消耗请求。

`support_below()` 会忽略脚下高于当前高度的表面，因此桥面、平台和地面可以在同一
XZ 坐标上重叠。`ContinentBlock::walkable_top` 标记可站立的体块顶面；普通墙体和建筑
外壳不参与支撑查询。着地行走遇到低于 `step_height` 的可行走台面时，物理组件
会先尝试普通水平扫掠，再尝试抬高脚底扫掠，确认能站到更高支撑面后才上台阶；不会借机
跨过不可站立的矮障碍。空中移动时还会检查地形是否已经从脚下“追上”身体，避免在陡坡上
加速跳跃时穿入高度场后一直下落。向上运动使用头顶扫掠检测实体底面，撞顶后停止上升并继续计算
剩余时间的下落。移动平台、坡面滑落和任意三角网格地形尚未实现。

## 模型校正

模型原点、单位和坐标轴校正由 `ModelDefinition` 的根节点 `NodeTransform` 表达。
`Model` 的文件加载和单网格构造不接受 correction 参数，也不修改 CPU 顶点与索引；
需要校正时，使用多网格构造入口提供一个校正根节点，让几何节点成为它的子节点。
节点使用平移、四元数旋转和缩放，组合约定见[资源管理](resources.md#模型资源与实例)。

每次绘制的矩阵包含角色世界变换和节点累计变换。法线使用线性变换的逆转置，
切线使用线性变换；镜像保留在矩阵行列式中，由渲染器选择 front face，CPU 索引不翻转。
共享模型实例各自保存姿态，修改一个实例的节点不会改变共享几何或其他实例。
节点及最终绘制变换必须有限且可逆；网格构造仍独立检查三角形完整性、索引和顶点有效性。

## 控制与视角

`AiCharacterController` 是 abstract base，统一处理活动对话与 Follow/Wait 命令，具体 subclass 通过
`decide_behavior()` 产生自主行为的 `CharacterIntent`：

- `IdleAiCharacterController` 默认待机，可接受对话和队员命令。
- `PatrolAiCharacterController` 保存 route、waypoint 和等待时间，负责普通巡逻。
- `DemoAiCharacterController` 位于 `game/debug/`，在巡逻期间向显式 `action_targets` 请求近距离挥砍。
  世界装配时为 example 传入玩家角色；目标距离不超过 3 米时持续请求，等待或抵达路点也执行该判断。
  移除角色前须清除目标借用，清除最后一个目标后停止请求。普通 NPC 与巡逻 NPC 没有自动攻击队长的规则。
- `ScriptedAiCharacterController` 当前为 Unimplemented，构造时通过 `fail()` 抛出 `lc1::Error`。
  脚本语言、runtime 和脚本存档尚未接入。

同类 NPC 的 route 与起始位置通过构造参数配置，每个 controller 独立保存执行状态。
Follow/Wait 通过现有 AI 的 `set_order()` 切换，跟随时从队伍读取当前队长，并停止自主行为及 demo 攻击。
base 在每个 tick 查询绑定的只读 `DialogSystem`；对话期间只朝向伙伴，暂停行为和巡逻等待计时。
对话结束后按当前命令或自主行为继续，所以对话中下令会在结束后生效；清除命令进入待机，不恢复旧巡逻。
`patrolling()` 在对话暂停期间保留巡逻状态，收到队员命令后变为 false，供存档读取。
对话系统必须比 controller 长寿。世界先安装 NPC 的 AI，再恢复队员命令。
`Party` 校验权限并向现有 AI 下令，不创建或清空 controller。

控制流程是 `PlayerCharacterController / AiCharacterController -> CharacterIntent -> Character`。
控制器只表达“想做什么”，不直接移动角色、扣状态或决定最终速度。

`PlayerView` 在主线程管理视角切换并持有相机，读取 `CharacterPose` 值副本。
它准备 `PlayerCharacterInput`，主线程通过 `PlayerCharacterController::read_input()`
把 `GameInputRouter` 的动作复制为 `PlayerControls`。输入消息不借用路由器、窗口或相机。
模拟线程把消息写入已绑定的输入值，玩家控制器在 `Character::update()` 中读取它：

- 第一人称：鼠标增量转绝对 yaw/pitch，移动方向跟随观察水平方向，身体随视角转向。
- 第三人称：WASD 按相机水平方向解释，角色朝移动方向转身。
- Sprint 为持续状态，Jump、SwingWeapon 和 Nod 为一次性请求；Interact 和对话选项由世界处理。

`PlayerView` 负责模式切换和模式间的观察角交接，并让当前控制器更新同一台 `FpsCamera`。
`ObliqueCameraController` 管理斜俯视的跟随、锁定、回中优先级和缩放，`ThirdPersonCameraController` 管理绕转角和移动朝向，
`FirstPersonCameraController` 保存切回第一人称时要恢复的观察角，并根据角色姿态和可选的 `Eyes` 挂点计算镜头。
M 切换只改变视角状态，身体/观察角由下一个模拟 tick 的 intent 更新；
切换帧丢弃观察位移。主线程从已完成 tick 的快照跟随角色，不直接修改模拟中的玩家。
`GameWorld::update()` 对所有角色统一调用 `Character::update(elapsed, continent)`；
角色通过 `CharacterController::decide(delta_seconds)` 取得 intent，执行角色规则和物理。
控制器通过 `controller.possess(character)` 绑定只读角色借用，随后调用 `decide(delta_seconds)`，不再逐帧传入角色。
`GameWorld` 统一拥有控制器，`Character` 仅保存可空的非拥有指针。
`Character::set_controller(pointer)` 完成绑定，传入 `nullptr` 可解除角色的控制器借用，不销毁控制器；
调用方保证控制器在附着期间有效。独立使用的控制器需先显式绑定，角色必须在控制器使用该绑定期间有效。
世界重新加载或销毁时，先释放控制器，再释放它们借用的角色、对话系统和玩家控制值。
没有控制器时使用空 intent，物理仍然推进；测试通过绑定控制器提供动作。
固定 tick、输入合并和线程生命周期以[代码边界](code-layout.md#固定步长模拟与线程交换)为准。

环境对话请求也由角色规则决定：`Character::accepts_ambient_requests()` 要求角色着地、
本帧没有移动、冲刺或跳跃请求；会话另外用每个玩家的 `PlayerControls::view.keyboard_enabled` 表示 UI/焦点
是否把输入交给玩家。两者分开，避免把输入门控写进角色规则。
AI 从绑定的对话系统查询活动对话，按内部状态暂停巡逻、跟随与攻击，
生成面向伙伴的 intent。没有巡逻或队员命令的 NPC 也使用静止 AI。
`CharacterController` 只保留通用的 intent 更新接口，AI 的巡逻状态、队员命令和上下文不进入该基类。

会话按菜单状态、Gameplay/UI context、窗口焦点和 ImGui capture 决定是否提供控制输入。
鼠标捕获由 Application 执行，菜单打开时释放，不用于反推是否启用鼠标观察。

## 动画与蒙皮边界

Scene 拥有每个角色的 `ModelInstance`，借用共享 `ModelDefinition` 中的节点和动画片段；
`Character` 不借用 Scene；接受挥砍请求后增加 `attack_sequence`，由表现层读取快照触发武器动画。
`WorldPresentation` 装配模型、设置初始待机动画并提交世界变换，Scene 负责推进动画、挂点查询与绘制展开。
角色共用 `CharacterAnimation` 动作枚举。每个模型通过 `animation_bindings` 绑定自身支持的子集。
`Idle` 循环待机，`Walk` 用于普通移动，`Sprint` 用于加速跑。
按 F2 经角色 intent 增加 `nod_sequence`，所有观察者播放一次 `Action`（再次按下从头播放）。
占位角色仍使用头部左右转动的 `Idle` 和前 1.2 秒双次点头、总长 3 秒的 `Nod`。
兰博使用资源中的待机、跑步、身体攻击、死亡和玩笑片段；单次动作播放完后恢复待机或移动。
角色世界姿态仍只属于 `Character`，动画不改写玩法坐标。
骨骼绑定和 CPU 蒙皮的导入、变形与帧槽资源约束见[资源管理](resources.md#骨骼蒙皮)。
尚未实现动画混合、root motion 或布娃娃。
占位模型的 `Eyes` 是 `Head` 下的无网格挂点，默认世界位置等于脚底加身体配置的眼睛高度。
角色通过 `model.eyes` 选择挂点，通过 `model.eyes_offset` 设置该节点局部空间的眼睛位置与朝向，
世界变换为 `节点世界变换 × eyes_offset`；模型缩放、角色转身和头部动画都会作用于偏移。
偏移默认单位变换，兼容已有 `Eyes` 配置；节点名称和偏移在装配时解析一次。
随附两个存档均为兰博、永恩及其西部变体、彗配置了头部挂点：兰博位置取自面罩，
其他模型取左右眼骨骼的中点。上述模型整体均绕 Y 轴旋转 180° 以对齐玩法前向；
兰博还需眼睛局部 Y 轴 180° 修正，永恩、其西部变体和彗的眼睛使用默认旋转，
否则相机会朝向人物背后。无需修改模型文件。
第一人称相机读取本帧动画后的挂点世界变换；位置和观察方向都跟随挂点，鼠标观察角在身体局部空间叠加到挂点旋转。
第一人称仅对当前观察角色隐藏头部及头盔，保留身体和手持物；切回斜视角或转移控制权后按当前观察者更新。
`first_person_hidden_nodes` 默认 `[Head]`，兰博配置为 `[Pilot_Head]`，包括这些节点的后代。
刚性网格按节点隐藏；蒙皮三角形任一顶点受隐藏骨骼累计权重达到 0.5 时归入隐藏部分，包含颈部混合边界。
导入时将身体索引排在头部索引之前，第一人称只绘制身体前缀，不变形或删除头部顶点；阴影和 DDGI 继续读取完整几何。
这属于相机可见性，不改变角色模拟、动画、眼睛挂点或近裁剪距离（仍为 0.1 米）。
斜视角忽略眼睛挂点。`Character::eye_position()` 仍是玩法层的配置高度查询，未被动画改写；
不提供挂点的 `PlayerView` 调用方继续使用这一回退值。
`eyes` 为空时仍回退到配置眼高，忽略 `eyes_offset`；无头部骨骼的模型可以选校正根节点 `Model`，
在模型局部空间配置固定眼睛位置。字段格式见[存档](save-data.md)。
占位几何由 `make_character_model(CharacterBody)` 构造，默认姿态尺寸与身体配置一致。

## 近战命中、受击与死亡

`Character` 保存攻击时间、该刀命中的角色 ID、血量损失和受击时间；不读取模型实例。
`GameWorld::update()` 在所有角色移动后，按稳定 keyid 顺序调用 `resolve_attack()` 消费本 tick 的攻击轨迹，
再处理交互和对话。同 tick 中先结算的命中可以打断后续角色的攻击。

当前为纵向劈砍：默认时间轴为 0–0.12 秒蓄力，0.12–0.28 秒有效，0.28–0.55 秒收招，攻击冷却 2 秒。
从攻击开始到收招结束禁止主动水平移动、冲刺和起跳，玩家和 NPC 使用同一规则；重力与碰撞继续执行。
装配时通过同一 CPU 模型加载器解析身体攻击片段和武器动作片段，取两者较长时长作为完整攻击时长；
没有动画的武器沿用默认 0.55 秒。蓄力、有效期与收招按默认时间轴比例缩放，动画按模拟发布的归一化进度采样。
攻击未完成时禁止再次攻击，即使 2 秒冷却已过；受击、死亡和原有换武器操作仍可中断攻击。
时间常量统一在 `character/combat.hpp`。剑刃是从角色胸前出发、长度等于 `WeaponProperty::range` 的线段，
按默认持握倾角及 `Swing` 的 70° 到 −75° 旋转扫过身体前方；这是独立于可见网格的玩法碰撞体，
不逐三角形碰撞，也不从渲染挂点回读。自定义武器模型／动画目前仍使用这一默认攻击形状。
每 tick 对整个有效时间区间细分，角步长不超过 2°、起点位移步长不超过 2.5 cm；
身体 AABB 扩张 3 cm 刃厚半径及半步最大位移，覆盖相邻采样之间的轨迹，边缘判定略保守。
角色本 tick 的位置和朝向沿轨迹插值，目标身体采用本 tick 最终位置；当前 60 Hz 模拟不实现目标运动连续碰撞。
同一刀对每个目标最多结算一次，可命中多个目标。允许同队误伤，不按队伍或阵营过滤，只排除攻击者自身和尸体。实体体块在剑刃与目标之间时阻挡命中，
非实体装饰不阻挡；目前不做攻击轨迹与高度场的遮挡检测。

伤害直接取武器 `attack`，尚未加入护甲减伤、暴击或击退。
`take_damage()` 拒绝负数和非有限值，零伤害无效果，实际伤害最多扣至零；
每次有效受击增加 `hit_sequence`，清除未结算攻击并重置受击时间。
存活角色受击后默认硬直 0.3 秒。运动配置提供 `HitReact` 时，硬直使用该片段的时长。硬直期间不接受控制器的移动、转身、跳跃和攻击，重力继续推进。
零血量即死亡，不另外维护可与血量矛盾的死亡标记；死亡永久停止控制器意图，仍保留重力。
受击或死亡中断对话，硬直中和死亡角色不能开始新对话。

快照复制血量、最大血量、受击序号、死亡状态与反应时间，人物属性面板读取真实血量。
`WorldPresentation` 将 `character_reaction_transform()` 叠加到角色的绘制世界矩阵：
受击用 0.3 秒后仰并回正，死亡用 0.6 秒向前倒地、抬升半宽以贴近平地，结束后保持最后姿势。
受击与死亡分别使用 `HitReact` 和 `Death` 绑定，缺少片段时沿用程序化刚性动画。
死亡时停止原有待机和点头，受击与死亡均停止武器动作；武器和眼睛继续跟随最终挂点。
动画不会改写玩法坐标，尸体仍沿用直立地形碰撞体；斜坡贴合和布娃娃尚未实现。
血量写入存档，旧进度缺少血量字段时默认为满血；已死亡角色读档后直接显示最终倒地姿势。

## 本地模型试用

玩家 lc 使用 `runtime/assets/models/rumble/rumble.glb` 的内嵌贴图。村民 NPC 使用 `villager.glb` 的内嵌材质。
`characters.yaml` 指定模型尺度、朝向和动画片段，模型外观变换不修改玩法的 `CharacterBody` 或碰撞体。
角色在模拟 tick 内根据实际水平位移发布移动状态，避免渲染帧采样到相同位置时误切回待机；
角色快照也发布本次是否加速跑。缺少加速跑片段时回退到普通移动，再回退到待机。
原始模型 `models/rumble/source.glb` 供 `scripts/prepare-rumble.py` 重新生成运行时变体。

`01` 和 `blacksmith` 的 seed 把角色 6 绑定到 `village_square`。村民在出生点附近沿四个路点活动，走路、短跑并在路点停留。替换模型会改变可用动画，角色与路线的绑定来自[存档的 session 配置](save-data.md#会话-sessionyaml)。
对话暂停巡逻，读档后从保存位置前往最近路点。template 中的村民装备长剑。
村民通过模型旁的 `villager.motion.yaml` 绑定 22 段片段。模拟按共享动作选择片段，播放时长从 GLB 读取。
起停与走跑过渡按着地步相衔接，转身按片段进度改变身体朝向。
位移使用素材标定速度和游戏碰撞。表现层按快照采样骨骼，手部挂点带动长剑。
`Slash` 的命中窗口对应约 0.33–0.50 秒，`HitReact` 中断当前动作，`Death` 保持末帧。

武器使用本地 `models/kingdom/weapon_set_kingdom.blend` 中 pfunked 的 `KingdomLongsword`，
经 `scripts/export-kingdom-longsword.py` 提取为同目录的 `KingdomLongsword.obj`。
导出仅包含静态网格；`weapons.yaml` 中的模型节点定义局部旋转、缩放和握柄对齐，材质与挥动动画也由 YAML 指定。
Scene 独立拥有武器实例，表现层按角色 ID 保存关联；`Weapon` 不保存实例借用。会话构造时为有模型的武器定义预留显示实例，只有当前主手对应的实例可见。
玩家和 NPC 使用同一套装配与更新逻辑，主手显示不再按近战／远程分类分槽。
`WorldPresentation` 拥有 GPU 资源。普通手持武器跟随 `weapon_mount` 的世界位置和动画朝向。
计算挂点位置时保留角色和骨骼的缩放，朝向按骨骼层级组合 rotation。武器尺寸由 `weapons.yaml` 的模型定义决定。
手电筒沿观察方向照射，火把保持直立，两者都跟随手部位置。
Character 继续独立维护位置与碰撞，第一人称相机使用自己的眼睛挂点。
玩家鼠标左键按下生成 `CharacterIntent::swing_weapon`，AI 控制器也可填写同一请求。
`Character::update()` 在冷却允许且装备近战武器时增加攻击序号，无需加载模型即可执行；
玩家和 NPC 使用相同规则。表现层检测快照中的序号变化后播放配置的单次动作动画，
没有显示模型或动作片段时不播放。Scene 每个渲染帧统一推进动画时间并采样姿态。
默认 `Swing` 长 0.55 秒，包含蓄力、向前挥动和回位；Character 按 2 秒冷却接受新请求。
冷却随模拟时间推进，无请求时也计时，冷却期间的连续请求不会重置动画。
角色和武器各自的 YAML 选择外观；近战命中与伤害由模拟层处理，尚无连击。
字段、默认值和旧存档兼容行为见[模型配置](save-data.md#角色与武器的-model)。
角色与武器没有 `model()` 接口；模型查询属于 `WorldPresentation`，Scene 所有权与借用生命周期见[资源文档](resources.md#持久渲染场景)。

上述素材仍属于不纳入 Git 的外部 `runtime/assets/`，缺失时加载明确失败；
运行前需准备村庄素材，并执行 `python3 scripts/export-kingdom-longsword.py` 生成武器 OBJ。
CPU 测试使用仓库内的 YAML 和独立几何夹具验证局部变换、挂点、武器跟随、单次播放、
法线贴图所需切线生成、非法配置拒绝及存档往返，不依赖外部素材。
`./lc1_pbr_tests --player-models` 使用上述真实素材进行 GPU 回读，检查挥动后的画面变化，
并在构建目录的 `artifacts/player-weapon-{rest,swing}.ppm` 保存两帧。

后续蒙皮继续由模型实例拥有当前骨骼姿态和播放进度，借用共享骨骼和片段，通过网格索引关联 GPU 资源。
眼睛位置和观察方向已跟随头部挂点；后续平滑策略仍由视角控制决定。
骨骼、逆绑定矩阵和动画轨道必须采用一致的坐标校正，不能只套用当前静态顶点的处理步骤。
模型播放和资源生命周期详见[模型资源与实例](resources.md#模型资源与实例)。

## 验证

`lc1_combat_tests` 覆盖伤害边界、硬直、攻击时段、长 tick 扫掠、重复命中抑制、朝向／距离／高度、墙体遮挡及受击／倒地姿态。
`lc1_game_world_tests` 验证命中到快照、受伤／死亡存档往返、旧存档默认值和死亡对话限制。
`lc1_character_tests` 覆盖角色初始状态、身体与观察的区别、碰撞滑动、实例世界矩阵、
配置和无效输入、第一人称倒退/侧移、切换控制器、`CharacterIntent` 的冲刺速度/跳跃限制/
环境请求规则、AI 决策不改角色、跟随控制器的停止距离，以及节点校正矩阵、共享几何不变性和镜像行列式。
原有 `lc1_continent_tests` 已使用 `Character`，继续检查速度、世界边界和城市穿行。
`lc1_player_view_tests` 和 `lc1_game_world_tests` 覆盖玩家输入门控、intent 到物理的时序。

## 背包负重

`Resource::weight` 定义单件重量，使用 `uint32_t` 整数克；相同资源 ID 的定义必须一致。
当前初始值为钱币 10 g、木材 1000 g、生铁 2000 g、铁盔 2500 g，属于可调整的玩法参数。
`Bag` 构造时显式指定上限，角色配置为 10000 g（10 kg），通过 `total_weight()` 和 `max_weight()` 查询。
添加按数量乘单件重量检查负重，同时检查数量溢出；乘法使用 64 位中间值。
移除按调用方传入的定义扣除重量。制作在候选背包先消耗再添加，成功才提交数量和重量，
失败保持原状，因此满载时也可以制作减轻负重的配方。配方输入／输出重量以克记录。
现有铁盔配方原料总重 12.2 kg，超过默认背包上限，默认背包无法凑齐该配方。
UI 可以换算 kg 显示；列表只读真实背包，按编号从内置目录取名称和重量。

资源定义为普通 `struct Resource { keyid, name, category, weight }`，不使用资源子类或
`ResourceType` 枚举。内置定义集中在 `game/resources/catalog.hpp`，新增普通资源只需增加记录。
`Bag` 的条目只保存 `ResourceStack { keyid, quantity }`，不保存定义借用：`add` 和 `remove`
按调用方传入的只读定义计算重量，所以同一编号的定义必须一致，背包因此不附带任何生命周期要求，
条目可以直接比较、复制和写入存档。`catalog.hpp` 的 `find_resource(keyid)` 是唯一的编号到定义
解析入口，编号按升序排列并由 `static_assert` 保证唯一，解析使用二分查找；调用方在入口校验编号
存在，之后可以假定解析成功。名称由 `Resource` 的 `std::string` 拥有，内置定义使用 `inline const`，
配方仍借用这些进程期常量。
资源分类仍为枚举，配方用对应定义构造；列表显示定义名称，按 ID 排序。未引入 YAML 资源加载或新存档格式。

## 装备与手持物品

角色借用世界拥有的只读防具与武器定义；防具保留按部位索引的槽位，武器只有 `main_hand` 一个指针。
角色通过抽象 `Weapon::use()` 调用当前主手，派生类选择使用行为；角色保存冷却、攻击进度及开关状态。
穿戴事务、资源身份与手电筒规则见 [资源与穿戴](design/resources.md)。

### 第三人称跟随

M 按俯视、第一人称、第三人称顺序循环切换。第三人称鼠标控制独立的相机朝向，WASD 按相机水平方向移动，身体转向行进方向，相机位于观察方向水平投影后方 4 米、眼睛上方 2 米，朝向人物前方；显示完整人物，不继承眼睛节点动画。相机暂不处理墙壁遮挡。
