# 文档导航

lc1 是 C++23 / Vulkan 1.4 的 RPG / 策略沙盒原型。已有可行走大陆与城市场景、角色碰撞、双视角、对话招募、队员命令、本地存档和 PBR 渲染。
已有近战挥砍命中、扣血、受击与死亡倒地；[征途](game-design/campaign.md) 已有战斗成长、骑乘、商路和据点争夺。[村镇生产和商队往返贸易](game-design/world-simulation.md#聚落生产和消费)已接入区域市场。已有[单机和局域网共用的 TCP 连接](technical-design/simulation/network-sync.md)。完整寻路尚未实现。玩法设计中的目标不代表当前功能。

初次了解项目，先读[游戏愿景](game-design/vision.md)，再看[演进路线草案](roadmap/roadmap.md)中各轮试玩要回答的问题。
[Gameplay Feature 实现表](roadmap/features.md) 跟踪玩法进度和验收条件。

## 文档职责

| 分类 | 维护内容 | 大陆人口示例 |
|---|---|---|
| [Game Design](game-design/README.md) | 目标玩法与规则 | [世界如何运转](game-design/world-simulation.md) |
| [Technical Design](technical-design/README.md) | 技术方案、架构、实现契约 | [Simulation LOD](technical-design/simulation/simulation-lod.md) |
| [Roadmap](roadmap/README.md) | 优先级、依赖、实施状态、验收条件 | [人口扩展](roadmap/population-scale.md) |
| [History](history/README.md) | 历史方案、决策依据、实验结果 | [人口扩展测量](history/population-scale.md) |

## 从任务进入

| 想做什么 | 先读 | 再查 |
|---|---|---|
| 编译、运行、测试 | [构建指南](../BUILD.zh-cn.md) | [CI](technical-design/development/ci.md)、[开发环境排障](technical-design/development/development-environment.md) |
| 理解整体架构、决定代码放哪 | [代码边界](technical-design/code-layout.md) | [模块依赖图](technical-design/module-dependencies.md) |
| 跟踪待处理的代码结构问题 | [技术债务](roadmap/technical-debt.md) | |
| 核对尚待决定的 gameplay 规则 | [Gameplay 待确认项](game-design/gameplay-questions.md) | |
| 修改外交、队伍敌对、决斗和通缉 | [势力关系与战斗 AI](technical-design/character.md#势力关系与战斗-ai) | [关系与执法](technical-design/save-data.md#关系与执法) |
| 修改角色、移动、近战或视角 | [角色与坐标修正](technical-design/character.md) | [大陆与相机设计](technical-design/continent.md) |
| 运行独立 Server、连接远程游戏或测量流量 | [网络同步](technical-design/simulation/network-sync.md) | [启动配置](../BUILD.zh-cn.md#tcp-联机) |
| 修改玩家身份、多玩家输入或观察者 | [玩家与多人模拟](technical-design/players.md) | [代码边界](technical-design/code-layout.md)、[存档](technical-design/save-data.md) |
| 修改设备输入、动作绑定或焦点行为 | [输入约定](technical-design/input.md) | [会话时序](technical-design/code-layout.md#每帧时序) |
| 修改背包或打造 | [资源](game-design/resources/README.md)、[背包](game-design/背包物品.md) | [存档](technical-design/save-data.md) |
| 修改穿戴或手持工具 | [装备与手持物品](technical-design/equipment.md) | [输入](technical-design/input.md)、[存档](technical-design/save-data.md) |
| 修改资源加载、缓存或卸载 | [资源管理](technical-design/resources.md) | [Vulkan 分层](technical-design/vulkan-layers.md) |
| 规划大陆人口扩展与远处单位模拟 | [Simulation LOD](technical-design/simulation/simulation-lod.md) | [人口扩展测量](history/population-scale.md) |
| 修改重力、角色碰撞或运动步长 | [角色物理](technical-design/physics.md) | [角色与坐标修正](technical-design/character.md) |
| 查看大陆地貌、板块运动和水系 | [博宇大陆地形规划](technical-design/map/geography.md) | [生成与检查](technical-design/continent-outline.md#生成与检查) |
| 修改地图内容或空间查询 | [世界地图结构](technical-design/world-map.md) | [轮廓约定](technical-design/continent-outline.md)、[地图工具](technical-design/map/README.md) |
| 规划玩家建造、营地、村庄与城防 | [建造与聚落](game-design/construction.md) | [动态建筑](technical-design/construction.md)、[分阶段验收](roadmap/construction.md#分阶段验收) |
| 查看地形挖填、坍塌与水循环的需求和进度 | [可编辑地形](technical-design/continent.md#可编辑地形) | [角色物理](technical-design/physics.md)、[地形存档](technical-design/save-data.md#地形编辑) |
| 编队、阵型和战术指挥 | [编队操作](game-design/party.md#编队操作) | [角色与战斗](technical-design/character.md)、[存档](technical-design/save-data.md) |
| 修改任务笔记和据点悬赏 | [征途](game-design/campaign.md#任务笔记) | [对话接单和领赏](technical-design/dialog.md#据点悬赏)、[存档](technical-design/save-data.md#征途) |
| 修改对话、招募、跟随 | [对话与招募](technical-design/dialog.md) | [存档格式](technical-design/save-data.md) |
| 修改存档或内容数据 | [存档格式与装配](technical-design/save-data.md) | [对话目录](technical-design/dialog.md) |
| 理解渲染调用链 | [项目 Vulkan 入门](technical-design/vulkan-minimal.md) | [Vulkan 分层](technical-design/vulkan-layers.md)、[RenderGraph](technical-design/render-graph.md) |
| 修改画质 preset 或单项 graphics settings | [RenderGraph](technical-design/render-graph.md#graphics-settings) | [光照](technical-design/lighting.md)、[资源管理](technical-design/resources.md) |
| 修改材质、光照或阴影 | [光照](technical-design/lighting.md) | [ray-query 阴影](technical-design/ray-query-shadows.md) |
| 修改云层形态、云参数或体积渲染 | [体积云](technical-design/volumetric-clouds.md) | [光照](technical-design/lighting.md)、[RenderGraph](technical-design/render-graph.md) |
| 修改 GPU 接口或绑定 | [shader object](technical-design/shader-objects.md) | [heap 结构生成器](technical-design/heap-struct-generator.md)、[heap 测试](technical-design/descriptor-heap-test.md) |
| 修改字体和文字绘制 | [文字渲染](technical-design/text-rendering.md) | [RenderGraph](technical-design/render-graph.md) |
| 排查工具链或驱动异常 | [外部缺陷记录](technical-design/external-defects.md) | [开发环境排障](technical-design/development/development-environment.md) |
| 了解玩法与世界设定 | [核心玩法草案](game-design/content.md) | [世界观](game-design/mind.md)、[大陆设计](game-design/continent.md) |
| 查旧方案、实验和审查 | [历史索引](history/README.md) | 记录注明的环境与日期 |

## 维护方式

每项约定选择一篇主文档，其他页面链接过去。修改实现时同步修改该主文档；目录和导航只在职责或入口变化时更新。
文档优先解释用途、边界、设计原因和修改入口，字段与算法细节以对应格式说明或源码为准。
验证记录明确区分编译、CPU 测试、GPU 执行和平台范围；不要把某次成功写成持续成立的保证。
发现规范与实现冲突时先确认预期，再修正文档或代码，不能仅以“代码如此”撤销工程约束。
