# 现世大陆轮廓接入

## 现世地貌

游戏从 `runtime/server/maps/present.yaml` 装配城镇、角色作息和道路，从 `present-terrain.png` 读取地貌、高程和水深。地形和水系设计见[博宇大陆地形规划](map/geography.md)。

## 坐标与采样

| 项目 | 当前值 |
|---|---|
| SVG 画布 | 2400×1600，左上角为原点 |
| 运行时数据 | 2250×1500 RGBA8，每像素一个地形格 |
| 世界范围 | 36 000 × 24 000 米，保持 3:2 |
| 地形格 | 2250 × 1500，每格 16 米 |
| 世界原点 | X = −18752、Z = −15744 米 |
| 方向 | 图右为 +X，图下为 +Z，北为 −Z |
| 换算 | X = −18752 + SVG 横坐标 × 15，Z = −15744 + SVG 纵坐标 × 15 |

长风城南门仍在 (0,0)。世界原点对齐 16 m 格线，南门接近原图的 (1250,1050)。
长风城含外围农田为 320 × 384 米，南田村为 128 × 116 米。城门和村屋沿用同一米制尺度。
聚落入口周围和长风城南路保留平地，向外平滑过渡到自然地形。

导出器从 [continent-present.svg](map/continent-present.svg) 的 `landshape` 读取闭合 M/L/Z 多边形，按格子中心采样。33 个原始轮廓覆盖 1,513,363 格，包含内陆水体。森林、冻原和荒原来自地貌色块，岛屿单独分区。高山按实际高程划分。势力边界不影响地形。

每格的 R 通道是 RegionId。G、B 是以分米计的高程的高、低字节。水深为 `(255 − A) × 0.05 m`，干地 A 为 255。高程减水深得到格子西北角的地面或河床海拔。空间查询对四个角的高度与水深做双线性插值，最东和最南边缘沿用末列、末行的值。地表、碰撞和流域使用同一份基础高程。运行时数据是数值纹理，不能做调色、预乘或有损压缩。

## 从城门走到海岸

```text
长风城 (0,0) ──城南大道，宽8米── 南田村 (0,112)
                                      │
                                南湾小径，宽4米
                                      │
                                南湾海岸 (−16,1632)
```

运行 `make run`，玩家出生于 (0,32)。
游戏内三个地点名称分别显示为 `Longwind City`、`Southfield Village`、`South Bay Coast`，
界面和日志使用英文；本文保留中文说明。
沿道路向南穿过村庄，经丘陵抵达海湾。从海岸入口沿 X=−16 继续向南，角色中心在 Z≈1663.7 米处停住，
这包含角色半宽 0.3 米。群岛已经生成，可以用解锁镜头观察；当前没有渡海方式。
WASD、Shift、滚轮、Y、空格和 M 的操作保持原有行为。

原来的五类地形、六类地点小样例仍由 `make_prototype()` 提供给回归测试。
两张地图通过 `liblc1/src/game/continent/layout.cpp` 共用城池和村庄的建筑布局。
现世图另有按各地地貌布置的聚落与港口，位置及居民作息见[地图参数](map/README.md)。

## 生成与检查

```bash
uv run --python 3.12 docs/technical-design/map/export_continent.py
uv run --python 3.12 docs/technical-design/map/export_continent.py --check
```

脚本声明了 NumPy、SciPy、Pillow 和 PyYAML 的版本。输入为现世 SVG、[构造参数](map/tectonics.json)和现世 YAML。普通运行同时生成 [terrain.png](map/terrain.png) 和 [present-terrain.png](../../runtime/server/maps/present-terrain.png)。`--check` 逐像素核对两份输出。仅在导出时需要 Python 环境和 Git LFS 中的地图素材。运行时地图随普通 Git 文件分发。

## 性能与验证

基础区块网格为 141 × 94，最东列和最南行裁到实际边界。显示只为观察点附近保留单独区块，
远处分层合并，详见[地形区块](continent.md#地形区块)。

地形碰撞缓存每格是否阻挡，并只检查身体及移动扫掠范围附近的格子。
候选范围多包含一圈邻格，避免世界坐标换算的浮点舍入漏掉贴边碰撞。
建筑碰撞候选由 `Continent::collision_candidates` 提供，见[角色物理](physics.md)。

`world_map` 测试检查地点查询和原型路网。`continent` 检查代表性区域、古道双向通行、地形覆盖与不同 LOD 的接缝。随机对照测试
把阻挡格子展开为完整建筑碰撞体，与局部格子查询比较身体重叠和长距离滑动结果。

```bash
cmake --build --preset linux-x86_64-debug -j 8
ctest --test-dir build/linux-x86_64/Debug --output-on-failure
```
