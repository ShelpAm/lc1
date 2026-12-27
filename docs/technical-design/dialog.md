# 对话、状态入口与 NPC 交流

`DialogCatalog` 按 ID 持有只读的 `DialogScript`。每个 `Dialog` 借用一份脚本，参与者、当前节点、计时和待显示的回答由私有的 `DialogState` 保存。
`clear()` 清空本次交谈的状态，保留脚本供下次使用。同一脚本可以同时供多组角色交谈。

## 当前玩法

所有角色都可交谈，包括其他玩家控制的角色。靠近并面向对方按 F 发起，主键盘数字键选择回答。脚本选项使用 1–4，商人的悬赏入口最多延伸到 5。
交谈过程中按 F 或 Esc 结束，双方距离超过 5 米或会话超过 90 秒也会结束。
受击、死亡和 AI 进入追击或逃跑时中断对话。战斗中的 AI、受击硬直期间和死亡角色不能发起或接受新对话，见[角色战斗规则](character.md#近战命中受击与死亡)。
失焦、Ui 输入上下文和 ImGui 键盘捕获会屏蔽玩家交互与回答按键；
NPC 对话的时间仍随世界以固定 tick 推进。

靠近并面向可交互的商人、南田店主、旅人或农户时，空闲的 NPC 会转向玩家，头顶显示一句招呼。招呼按角色身份从 `world.yaml` 的 `greetings` 取词，持续 `line_seconds`。每位玩家离开该角色的 `end_distance` 后再返回，才会再次听到招呼。招呼不占用对话、不写任务笔记，随时可按 F 交谈。

每次发起都按当前状态选择对话：可招募对象使用招募对话，同队其他对象使用队友对话，
其他情况使用普通问候。当前招募规则支持把自己队伍的俘虏转为普通成员，
以及邀请有招募配置的外队普通 NPC 和外队普通玩家加入；只有队长可以招募，不能招募其他队伍的队长或俘虏。
手动招募流程是问候 → 邀请 → 确认 → NPC 回应；确认前可以返回或退出。
资格在执行动作前复查，过期选项只刷新当前节点，不误选隐藏后移位的回答。

NPC 也会主动交谈：加载后先安静 8 秒，在 4 米内寻找可交谈的对象。
NPC 可以向有资格招募自己的角色请求加入，对方是玩家时由玩家同意或拒绝；
普通闲聊按角色编号错峰，每个 NPC 每 120 秒尝试一次。双方都须空闲、静止且没有跟随或等待命令。任一方 8 米内已有对话时跳过这次机会。
玩家移动、跳跃、奔跑、在空中或 UI 占用输入时，不接收新的主动请求。
其中“角色是否空闲”由 `Character::accepts_ambient_requests()` 判断，UI/焦点门控由会话通过 每个玩家的 `PlayerControls::view.keyboard_enabled` 提供，两者不再混在控制器里。
没有路径规划、为了聊天追赶远处角色或穿越场景的能力。

多组互不重叠的角色可以同时交谈，每个角色同时只参加一场。
参与交谈的 NPC 暂停原有巡逻并面向对方，重力等物理继续执行，结束后恢复同一个巡逻控制器。
成功招募会停止示例巡逻并默认跟随新队长。NPC 与 NPC 的台词显示在当前说话者头顶；
正式交谈时，双方的台词都显示在本地玩家屏幕下方的 HUD。姓名单独一行，自己用浅蓝色，对方用暖金色，正文用白色。镜头和移动仍由玩家控制。

## 士兵服役

种子存档 01 中，佣兵赫尔曼和克莱尔在南田酒馆一楼窗边，加雷斯在南田村南口，脚夫罗恩沿城南道路活动。面向角色按 F，邀请后查看报价。主动投奔由 `catalog.yaml` 的 Nearby 规则按 talker 编号单独开启。当前只有脚夫罗恩（530）会向声望达到 10 的队长主动请求入队。规则的 `minimum_target_renown` 限制发起对话时目标角色的声望，省略时为 0。玩家当面邀请仍使用角色的 `recruitment.minimum_renown`。

普通居民默认不可招募。未配置招募条件或旧存档中标记为 Companion 的外队 NPC 只走普通或专属对话。玩家间的普通同伴邀请与本队俘虏收编仍可免费进行。配置为 Volunteer 或 Mercenary 的外队成员显示等级、签约金和周薪，有已登记的武器时还显示武器与攻击力。声望或 Moneta 不足时说明原因。确认时复查资格，签约金从队长的 Bag 扣除。合同生效后其他队伍不能直接招走该成员。

每满 168 个游戏小时，从现任队长的 Bag 扣一次周薪。按签约顺序结算，每名士兵的欠款需要一次付清，资金充足时自动补发。费用作为军费消耗，不放入可由队长管理的士兵背包。Party 面板显示周薪、距离发薪的天数和欠款。

- 欠一周时 HUD 提醒。
- 欠两周时士兵有机会在附近交谈中索薪，HUD 提示下次发薪仍未付清就会离队。
- 欠三周自动离队。队长也可以在交谈中接着队员的话题追问（`chat`），查看合同与欠款，选择「你可以离队了」解雇签约 AI 成员。

离队时合同与欠款结束，角色回到原队名册，在当前位置解除命令，恢复自主行为。死亡或升任队长同样结束合同。合同存储见[存档格式](save-data.md)。

## 据点悬赏

和能交易的商人交谈时，如果对方缺粮且有钱支付报酬，开场会提起缺粮。玩家追问「你缺多少粮？」后，商人通过 `DialogDelivery` 说出数量和报酬。若交谈期间已补货或余额不足，商人会撤回报价。选「聊点别的吧」回到原开场，可以交易或询问悬赏。商人开始说明补粮条件或具体悬赏时，才把报价写入听者的[任务笔记](../game-design/campaign.md#任务笔记)。玩家在问话过程中离开不会得知报价。

玩家面向商人按 F 成功发起交谈后，GameWorld 依据当前交易条件和守军生成未接悬赏，按距商人的远近排列。Dialog 在本次选中的开场节点和脚本默认入口的原有回答后追加「谈谈悬赏的事」。同一会话内可以前后翻看报价或回到原来的对话。询问、翻看和退出都不接单。只有玩家明确答应后，GameWorld 才复查当前对话对象的交易条件和原据点的可接状态、赏金。报价失效时不自动换单。征途和任务笔记均无接单操作。

[悬赏结算](../game-design/campaign.md#任务笔记)由接单人在原发单商人的对话里选择「我来领赏了」触发。可以领取的据点排在新委托之前。交谈、翻看和退出均不付款。每次确认只结算所选据点，重新核对交易条件、接单人、发单人、占领方和守军，赏金放入背包后才记录结案。酒馆劫案仍由下节的独立选项结算。

## 南田村服务

四位角色的 Interaction 规则优先于通用对话。罗莎和露西的服务选项使用 DialogAction 标记。GameWorld 在对话推进前读取当前玩家可选的动作，按存档中的商人或店主身份结算，[库存、定价与住宿](../game-design/settlement-life.md#南田村第一版)由南田村经营状态和角色背包提供。询问消息不扣款。

脚本节点的可选 `bulletin` 标记说话人透露的消息。`News` 和 `Jobs` 在生成 WorldSnapshot 时，由 GameWorld 读取说话人已获知的[劫案与市场消息](../game-design/settlement-life.md#南田村第一版)，按交谈者队伍判定领奖资格并填入 DialogBulletin，DialogPresentation 负责本地化。`Land` 标记台词中提到南田村地契的节点。玩家正在回答、谈补粮或翻看悬赏时不附带原节点的消息。店主的 CollectBounty 选项按队伍结算已挣得的赏金。

## 铁匠服务

种子世界新增独立队伍的 `Blacksmith`（角色 4），出生在初始区域，使用普通 NPC 的
接近、面向与 F 交互规则。专属入口在通用招募规则之前，通过目录中的角色编号匹配。
铁匠提供材料加工与铁盔打造。配方分别见 [Iron](../game-design/resources/iron.md#资源产出) 和 [IronHelmet](../game-design/resources/iron-helmet.md#当前配方)。报价、持有量和产物由同一份 Recipe 生成。
加工确认在材料、费用或容量不足时置灰并显示原因；确认时重新检查，失败不扣款扣料。成功后产物进入对话角色背包，显示回答期间重复输入不会再次结算。
背包容量和打造原子性见[资源契约](../game-design/resources/README.md#打造)，持久化沿用[存档](save-data.md)。

动作 `Craft` 用 `recipe: iron_helmet` 引用 crafting 中的 recipe，`customer` 指定扣料和接收产物的角色（`Talker` 或 `Target`，省略时为 `Talker`），不使用 `recruiter` 作为顾客。
`recipe` 在 Craft action 中必须是已知 ID，加载脚本时校验；其他 action 可以省略。材料、费用、容量与执行规则由 `can_craft` / `craft` 处理。
新增 recipe 时扩展 crafting 的定义与 ID 查询，再在脚本中引用，不需要修改 Dialog 的 action 或执行分支。
`character` 和 `resources` 测试覆盖精确扣款、材料不足、过期选项、容量不足、数量溢出和重复输入。

铁匠也提供[铁盔分解](../game-design/装备分解.md)。分解节点用可选字段 `salvage_item` 引用可分解的资源编号，持有量和结算都使用 `Talker` 的背包。
`SalvageMore` 和 `SalvageLess` 在当前节点调整数量，`SalvageReview` 进入确认节点，`Salvage` 扣除装备并发放收益。
确认后的回执用 `{salvage_reward}` 显示实收数量。

## 队员跟随与等待

队长与普通队员交谈时，队员优先提起欠薪、伤势、缺箭或等候命令，其余开场随装备和交谈次数变化。
玩家可以顺着话题追问，也可以直接选 `Follow me.`、`Wait here.` 或结束。换话题时保留命令的快捷键位置。
条件 `CanCommand` 检查发起者是否为对方所在队伍的队长，且对方确实是普通成员；
俘虏、其他队伍和非队长看不到命令。动作 `Follow`／`Wait` 仍会独立复查资格，
过期选项不会执行；`recruiter` 对这两个动作表示命令发出方。

`Party::command` 校验权限后调用现有 AI 的 `set_order()`，不替换控制器；
队员命令取代旧巡逻行为，招募成功后自动变为 `Follow`。
对话中下令只修改对话结束后恢复的状态，保留控制器及其对话绑定。
升任队长或清空队长时清除相关命令，AI 转为待机，控制器保持不变。
未编队同伴按 `companion_stop_distance`（默认 2 米）停步。无阵型执行 Follow 时，每名士兵直接跟随队长。附近同一 Party 的跟随者越密集，士兵允许自己离队长越远（默认约 3.5 到 5.5 米）。间距小于 `companion_stop_distance` 时，双方各自让开一半，单次目标偏移最多 1 米。队友只影响间距，不会成为下一个跟随目标。无阵型士兵站稳后，合成位移超过 25 厘米才重新起步，移动时降到 10 厘米以内就停步，避免队友微调间距时反复切换 Idle 和 Walk。`Wait` 停止自主水平移动，物理仍继续。
队长移动时，自由跟随者参考队长上一步的实际水平速度。列阵后参考各自站位的速度，计入行军参考点的平移和转向。队员在这个速度上叠加归位所需的修正。队长在队伍中微调位置时，间距合适的队员保持静止。Unformed 队长离开起步点超过 1 米后，间距合适的队员也会跟上。行进中落后明显或站位移动很快时可以短暂 Sprint，追上后恢复跟队速度。盾墙跟队以 Walk 为限。[步态和体力](character.md#构造和移动)由角色统一处理。

Follow 时，Unformed 和未编队同伴参考行进中队长的身体朝向，列阵士兵参考站位朝向。队员可以倒步、侧移和绕行，掉队太远时可以转身追赶，归队后恢复正面。盾墙优先保持阵线朝向。战斗和溃退仍按各自规则决定朝向。

目标停下后，普通归位距停止位置超过 3 米时跑步，进入 1 米内改为步行，单步移动量受剩余距离限制。跟随者按当前身体尺寸探测前方的[碰撞](physics.md)，直行受阻时尝试斜行或侧移，优先沿上次选择的一侧绕行，前方畅通后重新朝目标移动。战斗、交谈和等待不执行跟随绕行。局部绕行没有全局路径规划，无法保证绕出死胡同。
会话期间暂停跟随，结束后恢复原命令；玩家始终由玩家输入控制。
列阵后按[阵型站位](../game-design/party.md#编队操作)移动，单独下达队员命令会让该成员退出编队。命令与存档恢复见[存档与继续游戏](save-data.md)。

## 三层职责与生命周期

- `DialogCatalog`：拥有不可变的内容目录、脚本、入口规则和时距配置。
- `Dialog`：一场会话，借用脚本和参与者，记录节点、等待谁回答、正在展示哪句台词。
- `DialogSystem`：拥有目录和多场会话，处理互斥、距离、时限、冷却和 NPC 发起。

这些类型位于游戏层，不依赖窗口、输入、渲染或 ImGui。
`GameSession` 门控玩家输入并协调本地会话；`GameWorld` 把交互输入交给当前对话、
仅暂停参与交谈的 NPC 的自主行动，并推进 NPC 请求与冷却。NPC 间的头顶台词不占用玩家输入，玩家仍能移动。`GameUi` 生成屏幕文字，`WorldPresentation` 生成头顶文字。
Server 推进对话，Client 使用本地脚本显示[快照中的台词和选项](players.md#快照与本地观察者)。

`Dialog` 的脚本和角色是非拥有指针，必须在会话使用期间存活。
`Dialog::update()` 使用 `DialogSystem::update()` 校验后的帧间隔和 `DialogCatalog` 加载时校验过的台词时长。直接调用时，帧间隔须有限且非负，台词时长须有限且大于零。
`DialogSystem` 不可复制或移动，因为会话借用它自身目录中的脚本；目录先于会话构造、晚于会话销毁。
`find()` 返回的会话指针不可跨越下一次 `update()` 或该会话的 `interrupt()` 保存。
`GameWorld::load()` 在销毁角色表前调用 `reset()`，释放参与者借用并重置冷却和初始等待；
`DialogSystem::clear()` 清空会话、冷却和开场轮换记录，保持当前初始等待进度。
析构时对话只释放自身状态，不解引用参与者。

## 内容目录与入口规则

入口文件为 `runtime/server/dialogs/catalog.yaml`。简化例子：

```yaml
version: 1
settings:
  start_distance: 4.0
  end_distance: 5.0
  line_seconds: 1.5
  cooldown_seconds: 30.0
  initial_delay: 8.0
  max_duration: 90.0
scripts:
  - {id: recruit, file: recruit.yaml}
  - {id: companion, file: companion.yaml}
  - {id: greeting, file: greeting.yaml}
rules:
  - {trigger: Interaction, talker: 0, target: 0, conditions: [CanRecruit], dialog: recruit}
  - {trigger: Interaction, talker: 0, target: 0, conditions: [SameParty], dialog: companion}
  - {trigger: Interaction, talker: 0, target: 0, conditions: [Always], dialog: greeting}
```

`id` 是对话身份，文件名和节点 ID 只在各自层内有效。不同文件可以使用相同节点 ID。
除标为可选的字段外，其余字段必填；`scripts` ID 非空且唯一，入口规则必须引用已有对话。
脚本路径相对目录文件，拒绝绝对路径、盘符根和规范化后仍包含 `..` 的词法逃逸。
遵循资产 ID 的词法约定，不进行符号链接别名去重，也不作为不可信脚本的文件系统沙箱。

`rules` 按书写顺序检查，第一条匹配的规则胜出：

- `trigger`：`Interaction` 为主动交互入口，`Nearby` 为 NPC 邻近发起入口。
- `talker`、`target`：角色编号过滤，`0` 表示任意角色，不在 C++ 写死任何角色编号。
  可以在通用规则前加一个特定角色的规则。编号是内容过滤条件，不要求每份存档都包含该角色。
- `conditions`：非空列表，全部满足才匹配；多个候选规则可以表达“或”。
- `idle_chat_interval` 可选，单位为秒，默认 0。正值仅适用于 `Nearby`，启用错峰闲聊，排除双方两倍 `start_distance` 范围内已有对话的情况。0 保留即时请求，供讨薪、招募等规则使用。
- `dialog`：选中的对话 ID。没有匹配时不发起交谈，不隐式加载后备脚本。
- `openings` 可选，列出该脚本内可以用作开场的节点 ID。省略或留空时使用脚本的 `entry`。每个开场自带台词、选项和后续跳转。

例如 `greeting` 的通用规则可以写 `openings: [count, home, letter]`。Server 按规则和角色分别轮换，
`Interaction` 取被搭话的 `target`，`Nearby` 取主动开口的 `talker`。规则指定了该角色的编号时从第一项开始，
通用规则以角色编号对开场数量取余，错开相邻角色。仅成功开始会话才推进轮换，预览、匹配和会话内的返回不推进。
同一角色和不同人交谈共用这份进度。读档重置进度，Client 按快照中的节点 ID 显示选定的分支。

种子角色 5 是“乞丐”。玩家主动交互和乞丐主动发起附近对话分别使用
`beggar` 与 `beggar_nearby`，两份对话的简体中文台词都固定为“牛逼”。

当前条件读取真实的角色和队伍状态：

| 条件 | 判断 |
|---|---|
| `Always` | 总是满足 |
| `CanRecruit` | `talker` 所在队伍能否由 `talker` 招募 `target` |
| `CanBeRecruited` | `target` 所在队伍能否由 `target` 招募 `talker`，且满足声望与费用要求 |
| `WantsPay` | `talker` 是向本队队长 `target` 索薪的 AI 成员，至少欠两周薪水 |
| `SameParty` | 双方属于同一个非空队伍 |
| `CanCommand` | `talker` 是队长且 `target` 是其普通成员 |
| `TalkerHurt`、`TargetHurt` | 对应角色有尚未恢复的生命损失 |
| `TargetWaiting` | `target` 的队员命令为 `Wait` |
| `TargetHasShield`、`TargetHasSpear`、`TargetHasBow` | `target` 装备了盾、手持长矛或手持远程武器 |
| `TargetOutOfArrows` | `target` 手持弓或在战斗中收起了弓，背包里没有任何可用的箭 |
| `TargetCaptive` | `target` 是 `talker` 队伍的俘虏 |
| `TargetOwedPay` | `talker` 能指挥 `target` 且仍欠其工钱 |

生产目录还包含 `request_recruitment` 和 `small_talk`，对应 NPC 请求加入与闲聊。
新增对话时，编写脚本、加入 `scripts` 并在合适位置添加入口规则，同时补齐下文的双语文件。
同两个人在招募前后会选择不同对话。入口只在会话开始时计算，选定后不因状态变化而突然换脚本。
悬赏和好感由世界状态提供，尚未作为入口条件。
以后实现真实状态后再扩展条件判断，入口与会话机制可复用。

## 多轮脚本与参与身份

每份脚本定义一张对话图。`version: 3` 保留节点、选择、条件、动作和跳转，将台词和选项文字移到 client。旧版脚本会明确报错。目录本身仍为 `version: 1`。
除 `recipe`、`customer`、`show_unavailable` 与 `salvage_item` 外，所有字段必填、名称区分大小写。

`talker` 是发起交谈的角色，`target` 是被交谈的角色，整场会话中身份不变。
节点用 `speaker` 指定当前台词的说话者，用 `respondent` 指定谁做下一次选择；
两者都可取 `Talker` 或 `Target`，不由玩家／NPC 类型决定。

```yaml
version: 3
entry: request
nodes:
  - id: request
    speaker: Talker
    respondent: Target
    choices:
      - id: accept
        condition: CanBeRecruited
        action: Recruit
        recruiter: Target
        npc_priority: 10
        next: joined
      - id: decline
        condition: Always
        action: None
        recruiter: Target
        npc_priority: 0
        next: end
  - id: joined
    speaker: Talker
    respondent: Target
    choices:
      - id: goodbye
        condition: Always
        action: None
        recruiter: Target
        npc_priority: 0
        next: end
```

发起者可以是想加入队伍的 NPC，回答者和招募者是玩家；由 `recruiter: Target` 明确动作身份，
不把发起者误当成招募者。动作仍调用 `Party::can_recruit/recruit`，脚本不能绕过队长或队伍规则。
`None` 不产生动作，此时 `recruiter` 只需填写一个有效身份。
`Follow`／`Wait` 用同一身份字段指定命令方，只能命令其普通队员；动作本身也复查队长资格。
条件和动作检查相互独立：`Recruit` 即使搭配 `Always` 也必须满足动作自身的资格。

- `entry` 引用默认开始节点。节点 `id` 非空且文件内唯一。`end` 是保留的结束目标。
- 每个节点有 1–4 个按书写顺序显示的选项，选项 `id` 在节点内唯一；重排不改变动作含义。
- 选项 `condition` 使用同一套真实状态条件，不满足时隐藏。`show_unavailable: true` 可保留不可执行的选项并置灰；选择时仍检查资格。
- `next` 跳转到同一份脚本内的节点，或 `end`；允许返回和循环，不支持跨脚本跳转。
- 每个节点至少有一项 `Always + None`，保证资格变化后仍有可用选择。
## 台词与翻译

在 [locales](../../runtime/client/locales) 的 `en-US` 和 `zh-CN` 目录中，`dialogs/<dialog ID>.yaml` 用节点 ID 和选项 ID 定位台词。
例如 [request_recruitment.yaml](../../runtime/client/locales/zh-CN/dialogs/request_recruitment.yaml) 对应上面的脚本，文件名取自目录中的 ID，保留下划线。

```yaml
request:
  text: "{target_name}，我能加入你的队伍吗？"
  choices:
    accept: 好，加入我们吧。
    decline: 暂时不行。
```

- 节点和选项可用 `{talker_name}`、`{target_name}` 和 `{salvage_reward}`。姓名原样插入一次。空文本、未知占位符、未配对的花括号或缺少脚本引用的条目都会使该语言加载失败。
- `dialog.yaml` 提供交谈提示和服役、招募、打造、拆解的动态模板，按名称替换参数。`items.yaml` 用资源 ID 指定对话里的物品名。
- `WorldSnapshot` 在当前说话者上保存 `DialogLine`，包含对话、节点和已选回答 ID、参与者 ID 与存档姓名、结算或报价数据。显示时按[角色名称规则](code-layout.md#角色与背包界面)解析说话者及占位符。玩家视图引用说话者 ID，并按输入顺序保存可见回答 ID 和可用性。切换语言不影响选项顺序、计时和结算。
- `WorldPresentation` 在创建时加载两份 `DialogPresentation`，英文必需，中文加载失败时记录诊断并整套回退到英文。HUD 和头顶文字使用当前语言，共用预先收齐两种语言字形的[固定图集](text-rendering.md)。编辑文件后重建会话生效。

脚本、打听消息、补粮、悬赏和领赏共用同一条回答流程。选择后先执行有资格的动作，再由回答者说出所选台词。此时没有可选项，重复输入不会再次结算。Server 在 `line_seconds` 后进入对方的下一句，长帧一次最多自动推进一轮。玩家答复只等待本人选择，仍可中断或超时。悬赏翻页、重复买卖和调整拆解数量直接刷新当前内容。

Client 按本地语言逐字显示台词，在标点和换行处稍停。读完才显示选项。第一次按 Space 补全正在显示的台词，自己的回答完整显示后可再按 Space 提前结束这次发言。只有当前发言者可以提前结束自己的回答。台词显示和[排版](text-rendering.md)都在 Client 完成，Server 只同步回合、选择和报价。

## NPC 回答与调度

NPC 每轮选择当前可用选项中 `npc_priority` 最高的一项；相同时选择书写顺序靠前的项。
这是可测试的基础策略，不是性格模拟或大模型生成。用正值鼓励一个回答、负值降低循环选项的优先级。
选择前重新计算资格，隐藏已经失效的选项；动作再按实际执行方检查。

调度按角色编号排序，NPC 从最近的可交谈对象中选择，等距时使用较小编号。
角色 → 会话的索引用于常数时间查找；邻近搜索在按 X 排序的角色表中二分定位半径内区间，
然后检查真实三维距离和规则，不改变原有排序策略。GameWorld 直接传入按编号排列的活动角色和移动后近战使用的 X 索引。独立调用时自行排序，临时数组复用容量，返回前释放角色借用；
`GameWorld` 缓存固定角色表，若以后支持运行期生成／移除角色，必须同步更新。
最坏情况下所有角色挤在同一个 X 区间仍可能二次遍历，未加入空间网格或降低调度频率。
已有会话的角色不再参加另一场对话；玩家自己的交互在本帧 NPC 邻近调度之前处理。
`DialogPlayer::accepts_requests` 分别控制每个玩家是否接受新的 NPC 请求，不暂停已有会话或 NPC → NPC 会话。所有人工控制的回答者都等待自己的输入，不按唯一玩家指针区分。
玩家的答复仍只能通过受输入上下文／焦点控制的 UI 提交。

结束、拒绝、距离中断和超时后，双方进入 `cooldown_seconds` 的主动交流冷却。
冷却只限制 `Nearby`，玩家可以立即再次主动交互。会话超时也限制错误循环脚本长期占用角色。
所有时距配置必须有限，时间参数非负，行间隔和冷却严格为正，结束距离不少于开始距离。

## 内容更新、存档与验证

构建目录的 `runtime/` 链接到源码树。游戏从 `runtime/server/dialogs/` 读取脚本。对话、角色和世界的行为测试使用 `tests/fixtures/dialogs/`。
脚本加载时校验一次，开启对话时借用已校验的脚本。
编辑脚本后重新启动游戏即可加载新内容，运行中的会话不热重载。
目录由[Server 配置](../../runtime/server/config.yaml) 的 `dialog_root` 指定，相对路径以运行工作目录为基准。
脚本未知字段、缺失字段、未知枚举、重复 ID、无效节点引用、目录中不存在的对话 ID 和错误配置
都在开始游戏前报错，诊断包含文件路径。

内容和临时会话不写入存档；不保存节点、行计时、冷却或谈话历史。
Server 生成的存档快照包含招募结果和原有巡逻状态，重新加载后恢复队伍关系。
详见[存档与继续游戏](save-data.md)。支持两名玩家作为同一场对话的双方；没有实现两人以上共同会话、语音或演出。

对话相关的 CPU 测试包括以下几组。

- `character`：既有招募、过期选项、序列化、输入上下文和多轮节点回归。
- `dialog`：固定的 `tests/fixtures/dialogs/` 内容，测试状态入口优先级、开场轮换、换武器和补箭后的话题、角色过滤、双方轮流说话、
  NPC 主动请求、玩家拒绝、明确的招募方、NPC 自动回答、并行互斥、初始延时、冷却、距离／时限退出、
  暂停巡逻保留物理，以及错误目录和脚本路径诊断。
- `dialog.unicode_catalog` 用固定脚本检查目录是否收集了所有分支的 Unicode 码位。实际字形见[文字渲染测试](text-rendering.md)。
- `runtime_dialog_data` 加载实际构建树内容，校验所有脚本、入口规则及两种语言的翻译覆盖。
- `runtime_data.blacksmith_services` 按选项 ID 操作铁匠菜单，检查加工、打造和分解的实际结果。

以上均为 CPU 测试，不能替代窗口内交互和 GPU 验证。

## 调度测量（2026-10-22）

本机 Linux Clang Debug，512 个 NPC 在平面上以 10 米间距排列，无可交谈近邻，
先消耗 8 秒初始延时，再连续更新 120 帧：原实现约 11.47 ms／帧，
会话索引与 X 区间筛选后约 0.58 ms／帧。这只覆盖分散角色的 CPU 调度，
不代表密集人群、Release 或 GPU 帧率；不将耗时阈值作为测试通过条件。

复现命令（仓库根目录）：

```sh
build/linux-x86_64/Debug/lc1_dialog_tests tests/fixtures/dialogs/catalog.yaml --benchmark
```
