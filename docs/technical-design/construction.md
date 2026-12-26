# 动态建筑

[试玩操作与玩法目标](../game-design/construction.md) · [分阶段验收](../roadmap/construction.md#分阶段验收)

## 数据归属

`GameWorld` 持有 [Construction](../../liblc1/include/lc1/game/world/construction.hpp)。每个 `BuildSite` 从放置蓝图到完工共用同一 ID，按 Party 归属。拆除后 ID 不再分配给新建筑。跨区移动和显示实例的卸载都不会删除工地。

预置建筑沿用 [layout.cpp](../../liblc1/src/game/continent/layout.cpp) 的地基编号。`finish_building` 按地基在数组中的位置分配编号，[地形存档](save-data.md#地形编辑)也用它记录已坍塌的建筑。玩家建筑单独编号，拆除时就不会改变预置建筑的引用。

[gameplay.yaml](../../runtime/server/gameplay.yaml) 中的 `construction` 按类型配置木材用量和单人施工秒数。`SimulationSettings` 在读取时检查这两项为正值。新工地在放置时记录材料和工时预算，已有工地继续沿用存档中的预算。

## 放置与施工

[建造面板](../../liblc1/src/game/ui/construction-ui.cpp) 用相机射线选择工地，未选中时在地面预览蓝图。预览和 [Simulation](../../liblc1/src/game/world/construction.cpp) 共用 `check_placement`。角色可在 8 m 内规划，确认时 Simulation 按当时的地形、建筑和障碍检查占地。旋转以四分之一圈为单位。

`PlayerControls::build` 传递本次操作、目标和敲击状态。放置、交料、派工、存取和拆除各消费一次。按住左键期间，玩家在每个 tick 贡献施工时间。移动、受击、离开交互范围或失去视线会停止贡献。交互距离按眼位到建筑包围盒最近点计算，上限为 2.6 m。

交料时从背包扣掉本次实际交付的 Wood，最多补足整项工程。可完成的工时上限等于总工时乘以已交材料的比例。例如工地需要 4 份木材和 8 秒工时，交付 1 份后就能完成前 2 秒。拆除未完工的建筑时，已使用的木材按已完成工时的比例向上取整。

队长可以指派工地附近可指挥的队员原地等待并参加施工。队员和玩家共用工地上的材料，每人只参加一处工地。跟随命令会解除该队员的施工任务。施工按 Simulation 时间推进，具有可用材料的留守队员可以在玩家离开后继续施工。

## 碰撞与地基

施工标线和半成品允许通行。完工时，Simulation 先检查占地内的人和马，避免把角色封进墙体。建筑完工、拆除或坍塌后，`GameWorld` 将新的一组 AABB 写入 `Terrain` 的不可变快照。帐篷两侧各有一个碰撞体，中间留出通道。[WorldCollision](physics.md#建筑碰撞候选) 通过同一批碰撞体处理身体、支撑、相机和射线查询。已有几何版本机制会让远处移动重新检查净空。

每段墙和每座设施在占地内取 3 × 3 个地形采样点。窄墙的宽度可以小于预置建筑的采样间距，所以采样点按占地比例分布。放置时全部采样点都要接地。挖填后支撑比例低于地图的 `minimum_support` 就移除这座建筑。储物箱坍塌时，箱内物品掉落到下方地面。相邻墙段分别判定。

## 存档与恢复

[session.yaml](save-data.md#玩家建筑) 的 `construction.next_id` 和 `construction.sites` 随会话保存。工地记录类型、位置、朝向、归属、预算、已交材料、施工进度、箱内物品和帮手的角色 ID。读取时检查 ID、引用、材料和工时范围。角色装配前先恢复地形和完工建筑的碰撞体。按键状态、相机预览及木槌动作不写入存档。

## 显示与验证

[WorldPresentation](../../liblc1/src/game/world/construction-presentation.cpp) 按工地 ID 管理观察者 500 m 内的标线、材料和施工部件。模型复用 `ModelResources`，随施工进度逐件显示。篝火复用火焰粒子和点光源。角色敲击时临时显示木槌，隐藏主手模型，装备和背包保持原状。

按[构建指南](../../BUILD.md)准备环境，用 `ctest -R construction` 验证输入、施工、储物、协作、碰撞和地基。GPU 用例 `lc1_pbr_tests --construction` 在地形加载完成后，分别输出放样、施工和完工画面到 `artifacts/construction-{0,1,2}.ppm`。

## 后续设计

建筑定义将逐步扩展到占地、入口、工序、耐久和工位，外观可复用[建筑模型](resources.md#建筑模型)。计划用 [Location](world-map.md#数据关系) 关联聚落范围、入口、管理者和驻军，让预置建筑和玩家建筑共用设施与损毁规则。

斜墙需要贴合墙线的碰撞体，直接使用整段斜墙的 AABB 会挡住墙边空地。城门和缺口改变通行条件后，需要[更新局部导航](continent.md#移动与寻路)，让 NPC 找到可达的入口。远处商队也要重新检查[已规划路段](simulation/simulation-lod.md#同行与到站)。
