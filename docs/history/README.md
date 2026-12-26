# 历史设计与调查记录

这里保存特定日期的设计提案、测量结果与审查结论。正文中的“当前”“已实现”均以记录日期或段落批注为准；不能据此判断今天的代码状态。
现行说明从[文档导航](../README.md)进入。

| 记录 | 用途 | 现行说明 |
|---|---|---|
| [区域贸易两年模拟（2026-12-25）](regional-economy-2026-12-25.md) | 对比真实行走与按商路耗时结算的交易、库存和现金余额 | [聚落生产和消费](../game-design/world-simulation.md#聚落生产和消费) |
| [大陆人口扩展测量](population-scale.md) | 对照 680 至 10 万人分散场景的 CPU 成本 | [Simulation LOD](../technical-design/simulation/simulation-lod.md) |
| [原生 4K 默认启动复测（2026-12-06）](4k-default-startup-2026-12-06.md) | 复现默认 High 的约 10 FPS，并验证未保存设置时的初始画质选择 | [RenderGraph](../technical-design/render-graph.md#graphics-settings) |
| [Graphics settings 与 Release 测量（2026-12-03）](graphics-settings-2026-12-03.md) | 画质配置、按需 ray-query 和测量边界 | [RenderGraph](../technical-design/render-graph.md#graphics-settings) |
| [PBR 实施计划](pbr.md) | 了解早期材质、descriptor set 与分阶段实施方案 | [光照](../technical-design/lighting.md)、[shader object](../technical-design/shader-objects.md) |
| [引擎语义审查](engine-semantics-review.md) | 了解当时发现的问题、建议和后续批注；不是当前待办列表 | [代码边界](../technical-design/code-layout.md)、相关源码 |
| [主场景性能定位](render-performance.md) | 查看记录配置下的测量与方法；数值不外推至当前版本 | 重新按目标场景测量 |
| [村庄蒙皮测量](village-skinning-2026-11-22.md) | CPU 蒙皮、上传和 BLAS／TLAS 成本 | [骨骼蒙皮](../technical-design/resources.md#骨骼蒙皮) |
| [RenderGraph 验证记录](render-graph-validation-2026-10-09.md) | 保留一次 Linux GPU 验证及未完成项目 | [RenderGraph](../technical-design/render-graph.md) |

- [Shader object 渲染：历史验证](shader-objects-validation.md)；现行说明：[shader-objects](../technical-design/shader-objects.md)。
- [文字渲染：FreeType 字形图集与世界／界面文本：历史验证](text-rendering-validation.md)；现行说明：[text-rendering](../technical-design/text-rendering.md)。
- [光照与 heap 迁移验证](lighting-validation.md)；现行说明：[lighting](../technical-design/lighting.md)。
- [Ray-query 迁移验证](ray-query-validation.md)；现行说明：[ray-query-shadows](../technical-design/ray-query-shadows.md)。

新增记录应注明日期、代码版本（可取得时）、环境、方法与验证边界。已结束的实验不追加到现行设计正文；仍影响代码的外部绕行保留在[外部缺陷记录](../technical-design/external-defects.md)。

- [物品可选装备属性块：已替代提案](items-optional-equipment-proposal-2026-11-10.md)；现行说明：[资源与穿戴](../game-design/resources/README.md)。

- [DDGI 首版验证（2026-11-11）](ddgi-validation-2026-11-11.md)；现行说明：[光照](../technical-design/lighting.md#ddgi-漫反射间接光)。

- [体积云密度与光照验证（2026-11-14）](volumetric-clouds-validation-2026-11-14.md)；现行说明：[体积云](../technical-design/volumetric-clouds.md)。

- [4K performance investigation (2026-12-04)](4k-performance-2026-12-04.md): hidden/offscreen baseline, GPU bottlenecks and unaccepted experiments.
