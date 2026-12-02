# 技术债务

以下条目尚未处理，调整方向供后续实现时评估。性能相关判断来自源码，尚未进行 benchmark。
待确认项保留在对应条目中，不阻塞其他工作；未定 gameplay 规则见 [Gameplay 待确认项](gameplay-questions.md)。

## 优先处理

- [ ] **拆清 WorldPresentation 的独立职责。** 当前 WorldPresentation 同时实现 model cache、角色 animation、装备实例、环境 lighting、particles 和 audio；MusicBrowser 也从它取得 AudioContext。因此调整音乐生命周期或 cache 策略都会涉及世界表现对象。
  建议先明确 resource cache 与 audio 的 ownership，让 WorldPresentation 保留协调职责。拆分时保留 Scene 对资源的借用关系及 GPU 使用结束后才能销毁资源的约定。
  [现行边界](../code-layout.md) · [资源生命周期](../resources.md) · [WorldPresentation](../../include/lc1/game/world/world-presentation.hpp) · [音乐装配](../../src/game/session/game-session.cpp)

- [ ] **分离不可变 definition 与动态 snapshot。** capture_world 每个 simulation tick 都复制 equipment、weapon definition 和角色 ModelConfig，并重复合并 animation binding；interpolate_world 又复制整个 snapshot。这些工作会随角色、定义数量和更新频率增加，但尚未测量它们对帧时间的影响。
  建议 session 共享不可变 definition，snapshot 通过 ID 引用定义并保存动态状态，animation binding 在加载时解析一次。共享定义必须覆盖 simulation 和 presentation 的使用周期，维持线程间读取不可变数据的约定。
  [现行定义与快照约定](resources.md) · [snapshot 实现](../../src/game/world/world-snapshot.cpp) · [simulation 发布与读取](../../src/game/session/game-simulation.cpp)

- [ ] **按 definition 准备 animation metadata。** GameWorld 在装配角色时调用 resolve_character_motion；读取 motion profile 或外部 model 的 animation duration 会进入完整 model import，WorldPresentation 随后又为显示加载 model。同模型角色也未共享这一步解析结果。
  建议按 definition 准备并复用 animation metadata，再用于角色装配。攻击时序继续由 simulation 决定。后续用同模型多角色的加载次数和耗时验证收益。
  [角色约定](../character.md) · [角色装配](../../src/game/world/game-world.cpp) · [motion profile 加载](../../src/game/character/animation-motion.cpp) · [animation duration 解析](../../src/game/character/model-config.cpp)

## 随功能扩展处理或待确认

- [ ] **让 Dialog 的 crafting action 引用 recipe。** 当前 ForgeIronHelmet 直接出现在 DialogAction、选项可用性判断和执行分支中；recruiter 字段也被复用为顾客。新增另一种打造内容会牵动 Dialog 实现。
  当前只有一个 recipe，可以暂留。扩展 crafting 时考虑 Craft action 加 recipe ID，并使用明确的参与者字段；材料、容量和执行规则继续归 crafting 处理。
  [现行 Dialog 约定](../dialog.md) · [action 定义](../../include/lc1/game/dialog/dialog.hpp) · [可用性与执行](../../src/game/dialog/dialog.cpp)

- [ ] **明确旧存档的巡逻 migration。** Save::validate_references 在缺少 ambient_patrols 时，根据 present 地图和 villager.glb 文件名补出 village_square 路线，因此兼容路径把模型资源与角色行为绑定起来。显式提供路线列表的正式存档不经过这项推断。
  待确认：是否继续支持省略 ambient_patrols 的旧存档。若保留兼容，应把这一步明确放入 migration，再校验规范化后的记录；若停止兼容，再明确缺失字段的读取规则。确认前保留现有行为，后续修改验证七文件正式存档的读取、保存和重新加载。
  [现行存档约定](../save-data.md) · [兼容分支](../../src/game/session/save.cpp)
