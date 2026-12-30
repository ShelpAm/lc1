# Ray query 阴影

使用 `VK_KHR_ray_query` 查询场景遮挡，方向光、点光和聚光灯发射一条硬阴影射线。
`SphereLight` 支持球形面积光近似，结合帧内采样和跨帧累积求可见度。可选漫反射间接光复用同一 TLAS，见 [DDGI](lighting.md#ddgi-漫反射间接光)；当前没有镜面 IBL。

## 球形光

`liblc1/include/lc1/scene/lights/sphere-light.hpp` 提供球心 `position`、半径 `radius`、光色、强度和
`shadow_sample_count`，类型默认每像素每帧 1 条射线，示例参数在 `liblc1/src/game/session/game-session.cpp` 中设置。
每盏球形光的采样上限 N 由 `shadow_sample_count` 和画质设置共同限制在 1–32。半径为零时只发射一条射线。
Shadow visibility 跳过无贡献和背光的接收点。其余接收点按入射光估算额外射线的收益，
取衰减后 RGB 的最大分量乘以几何法线与入射方向的余弦，限制在 [0, 1] 得到权重 w。
每像素每灯采样数为 `1 + floor(w × (N - 1) + 0.5)`。亮部保留更多采样，
暗部至少保留一次圆盘采样。预算随接收点变化，不限制整帧射线总数。
局部光源的 `range` 和边缘衰减见[光照](lighting.md)。`radius` 只表示光源大小与阴影采样范围。

对每个着色点，根据指向光心的方向构造正交基 T、B。在光心的朝向接收点的圆盘上取点：

```text
sample_position = center + radius * (T * disk.x + B * disk.y)
visibility = 未被遮挡的射线数 / 实际采样数
```

圆盘半径使用面积分层与平方根映射，角度使用随机采样，避免采样挤在圆心。
随机种子由像素坐标、光源索引和帧序号共同确定；每帧使用不同的圆盘采样位置，
以便时间累积获得新样本。
射线从沿法线偏移的表面位置指向采样位置，并止于该位置之前，光源后方几何体不产生遮挡。

直接光仍在中心求方向、距离衰减及 GGX/Smith/Schlick PBR 项，再乘平均可见度。
这是球形光的圆盘阴影近似，不是球面发光的完整积分。
半径只控制阴影半影，不代表可见的发光球网格。方向光启用时仍使用硬阴影。
增加每帧采样数可加快收敛，但开销相应增加；默认通过下述时间累积减少低采样噪点。

## 阴影与着色频率

1. Shadow receivers 用独立单采样深度附件和 LESS 保留最近的不透明表面。共面时先到的 primitive 胜出。
   `scene.surface` 保存世界位置和 packed normal，供 DDGI 和历史过滤读取。
   第二个 RGBA32Uint attachment 的 xyz 保存完整法线的 float bits，w 的高 16 位保存 surface ID，bit 0 保存 moving 标志，bit 1–5 暂存由 reciprocal clip W 算出的深度层。
2. Shadow visibility 使用 8×8 Compute Shader，每个 thread 只读写自己的 pixel。背景保留全亮 clear value。
   启用 [Clustered Forward+](lighting.md#clustered-forward) 时，按像素中心、负高度 viewport 和深度层定位 cluster，
   将首个 mask word 与阴影槽位取交集，保留原始槽位编号。未命中的槽位保持全亮。
   阴影 ray bias 使用完整法线。每盏灯的可见度量化为 8 位，十盏灯和表面元数据原地写回同一张图。
   Ray Query 每个接收像素只执行一组，和 MSAA sample count、fragment helper、overdraw 无关。
3. Temporal resolve 重投影、拒绝无效历史并限制历史值。可选 Spatial filter 在所有 raw visibility 读取完成后复用原图。
4. HDR 主通道按像素读取阴影。材质、法线、衰减和高光的着色频率由 [Sample Shading](shader-objects.md#完整逐采样着色) 控制。

几何边缘的 MSAA 采样点可能属于不同表面，共享像素中心的阴影是近似，会出现细小的漏光或
阴影错配；像素中心没有几何覆盖时默认受光。该版本未实现按采样点/表面分类的边缘修复。

## 软阴影时间累积

只累积阴影可见度，保留现有 sample shading；不对整张彩色画面做 TAA，也不抖动相机投影。
使用世界坐标和上一帧的 view-projection 矩阵重投影，历史点必须仍在屏幕内，且表面编号、
法线、位置和沿法线的深度误差均通过检查。邻域只选择同一接收表面，将历史值限制在当前
3×3 邻域的可见度范围内，减轻移动遮挡物留下的阴影尾迹。

历史长度逐帧增加到 32，之后以 1/32 的当前帧权重滚动更新。初次显示、窗口尺寸变化、
参与阴影的光源参数、顺序、数量变化或场景拓扑变化会使历史失效。仅参与照明的光源不占用 visibility 通道，也不参与历史比较。移动接收物体不复用历史，
静态表面上的移动投影由邻域限制响应；这不是物体运动矢量重投影。
因此移动物体、新露出的表面仍可能暂时带噪，快速变化的半影也可能有短暂拖影。
半影需要几帧到几十帧收敛，8 位可见度缓存也带来量化误差。

历史采用 `RayQueryShadows` 持有的双缓冲，连续帧共享，不能仅按 frame slot 管理：某帧写入的图片还会被
下一帧读取。正常帧用队列屏障排序读写；改变尺寸时等待整个设备空闲后重建历史图片，
不能只等待当前帧 fence。原始阴影、表面和深度缓冲按 [RenderGraph](render-graph.md#逻辑资源与同步) 的规则在同一 queue 上复用。

4K 下每张 RGBA32 图片约 127 MiB。一组原始阴影和表面加两组历史
约占 760 MiB，另有深度及主通道 MSAA 附件。该实现优先验证时间累积，后续可测量后
压缩表面信息或降低阴影分辨率。

## 加速结构与范围

网格上传后构建一次 BLAS，实例共享网格的加速结构。每个在途帧各有一份 TLAS、实例缓冲区和
构建暂存缓冲区，等待该帧 fence 后才修改；实例列表不变时复用 TLAS，角色移动时重建。
构建完成后通过屏障连接到后续 TLAS 构建或 compute、fragment 射线查询。整个已加载大陆参与遮挡；
未来增加视锥剔除时，需单独保留视野外阴影投射者。
第一人称头部/头盔隐藏只限制相机光栅绘制的索引前缀，不剔除 TLAS 中的几何；
可见度表面的光栅通道与主材质通道使用同一前缀，射线仍查询完整 BLAS，因此自身完整投影及 GI 遮挡保留。

TLAS 实例 custom index 保存当帧 draw 索引，供 DDGI 命中后读取对应 geometry/material。
所有几何体按不透明、双面遮挡处理，未实现透明贴图裁剪或半透明阴影。
需要支持 ray query、acceleration structure 和 buffer device address 的 GPU，未提供硬件回退。
旧方向光深度图诊断接口已删除，渲染器只保留正常 ray-query 阴影路径。

## 模块边界

- `Renderer::add_passes()` 向当帧 `RenderGraph` 注册正常光照，输入为相机、灯光和绘制列表；
  应用可以继续追加 UI 节点。离屏入口 `Renderer::record()` 创建并执行同样的场景渲染图。
- 每个 frame slot 的 `RayQueryScene` 管理 TLAS、instance buffer 和最近一次 build 使用的 instance 列表。
  Renderer 在 Skinned geometry 之后注册 Ray-query scene pass，Shadow visibility 和 DDGI 从中读取同一个 TLAS address。
- `RayQueryShadows::add_passes()` 注册 shadow frame 准备、接收表面、可见度、时间累积和可选空间滤波。
  Shadow receivers 读取 camera 和 object transforms，Shadow visibility 读取 lights 和接收表面。
  Shadow history 保存上一帧每个 draw 的 mesh identity、model matrix、caster 状态和可见索引数，
  用于判断拓扑和 receiver 移动。Temporal shadow resolve 写完 history 后轮换索引并保存当前帧信息。
- Spatial shadow filter 在原始可见度的 image 上写入 filtered visibility。它向 RenderGraph 声明覆盖原版本，
  因此 temporal resolve 和其他读取 raw visibility 的 pass 都会先于它录制。具体图结构见 [RenderGraph](render-graph.md)。

各通道使用 native descriptor heap。Shadow receivers 的 `VisibilityPushData` 包含 camera 和 object 的 heap index、receiver ID 和移动标记。
Shadow visibility 的 `ShadowTraceData` 包含 surface、receivers、lights 和 temporal 的 heap index，以及 TLAS address。
Temporal shadow resolve 和 Spatial shadow filter 通过 `PassData` 选择所需的 uniform 和 image。

所有绘制通道使用 `GraphicsShaders` 和显式动态状态，不创建 graphics pipeline。
主通道、接收表面、双附件时间累积、单附件空间滤波与色调映射各自重设状态，
避免采样数或颜色写入设置串到下一通道。见 [shader object](shader-objects.md)。

### TLAS 地址的 heap 读取（2026-10-06）

Slang 2026.18 将 `ResourceDescriptorHeap[index]` 转成 acceleration structure 时，
先从 heap 读取 64 位地址，再执行 `OpConvertUToAccelerationStructureKHR`。
当时的 `visibility.spv` 因此声明 `Int64`；应用的设备需求与 GPU 测试使用的默认设备路径都必须
检查并启用 `shaderInt64`，否则创建 shader module 会触发 `pCode-08740`。

本机 RTX 4060 Laptop / NVIDIA 610.57.04 上，修复 feature 后，该原生 AS heap 读取路径
仍导致 `ErrorDeviceLost`，内核记录 Xid 109。CPU 检查确认描述符内保存了正确地址，stride
为 8；独立 GPU 原始地址回读却得到零。同一 TLAS 地址通过 push data 传入时可正常查询。
原始 SPIR-V 通过 `spirv-val --target-env vulkan1.4`；这些结果定位了失败路径，尚不能据此
确定 Slang 或驱动哪一方有缺陷。同类"分不清编译器还是驱动"的记录集中在
[外部缺陷记录](external-defects.md)。

Shadow visibility 现在通过 `ShadowTraceData.scene` 直接传入 frame slot 的 64 位 TLAS address，
shader 用该地址构造 `RaytracingAccelerationStructure`。DDGI 通过自己的 UBO 传入同一地址。
两条路径都启用 `shaderInt64`。此前用来间接读取 TLAS address 的独立 heap UBO 已移除。
直接读取 AS heap descriptor 的设备问题见上文，恢复该路径前需要单独验证。

Linux Debug 的 PBR、阴影切换/resize、时间累积/空间过滤 GPU 测试及主程序运行检查见[历史验证记录](../history/ray-query-validation.md)。新增遮挡回归固定可见几何，仅切换高处物体的 `casts_shadow`：加入 TLAS 必须
产生可见阴影，移除后必须恢复原图，避免仅凭“没有崩溃”认定查询正确。


## 性能比较

Ray query 不保证比 shadow map 快。像素数、有效光源数、每灯采样数、过度绘制、几何复杂度、
硬件和 TLAS 更新都会影响成本。独立通道避免了 MSAA 对射线数量的倍增，代价是额外绘制与读写。
比较方案时应固定分辨率、相机、采样配置、光源和验证配置，测量 GPU 帧时间。
Debug 验证层也有 CPU 开销，不能仅凭“使用了硬件光追”判断性能。

## 验证

`lc1_temporal_shadow_tests` 在 GPU 上运行实际时间累积着色器并读回结果，检查累积权重、
历史重置、移动表面、深度/法线/表面编号拒绝、越界、移动阴影邻域限制、相机重投影和历史长度。
它需要显示环境、兼容 GPU 及验证层，故不加入默认 CPU CTest：

```sh
cmake --build --preset linux-x86_64-debug --target lc1_temporal_shadow_tests -j 8
cd build/linux-x86_64/Debug
. ./generators/conanrun.sh
./lc1_temporal_shadow_tests
```

## 空间降噪

`shaders/spatial-shadows.slang` 使用 5×5 联合双边滤波，仅处理半径大于零的球形光。
先比较 5×5 内同一表面 ID 的像素与中心值，按灯标记可见度变化的通道。常量通道的归一化加权结果不变，保留中心值。
仅对有变化的球形光逐灯累积权重与可见度，保留原有 8 位通道布局、表面 ID 和历史长度。
权重综合屏幕距离、法线夹角和双向切平面距离；表面 ID 不同、法线差异大或位置不连续的
邻居直接拒绝，背景不参与混合。采用切平面距离避免把倾斜平面上的正常深度变化视为边缘。

历史较短时允许阴影值不同的邻居混合，以清理单帧二值噪声；双方历史增长至 16 帧后，
收紧阴影值差异权重，尽量保留已稳定的阴影边缘。这是历史长度启发式，不是方差估计。
新显露区域的接触阴影仍可能暂时变软，不同 draw 的接缝不互相过滤。

空间结果只用于当前帧光照，不写回时间历史，避免反复滤波造成逐帧扩散。
复用原始可见度附件，不新增全屏图片；增加一次全屏绘制和邻域读取，未实现半分辨率、
自适应射线数或多尺度滤波。现有 MSAA 边缘共享阴影的近似仍然存在。

`lc1_temporal_shadow_tests` 是需要真实 GPU 和 Conan 运行环境的显式测试目标，验证时间累积、
空间噪声抑制、表面 ID/法线/深度边缘隔离、硬阴影与背景保留，以及稳定阴影对比度。

## Ray-query 渲染验证

`lc1_shadow_path_tests` 使用真实 GPU 绘制和像素回读，覆盖首次渲染创建 ray-query 资源、
两个帧槽的一致性、缩放及恢复尺寸、投影资格变化、零容量 frame slot 首帧的空 TLAS、镜像物体和真实遮挡效果。
另一个用例只移动关节，保持 mesh 的 instance transform、BLAS 和 TLAS address 不变，
回读地面像素以检查相机隐藏的 mesh 在新位置投射阴影。
该目标同样不加入 CPU CTest，运行时开启验证层及同步验证：

```sh
cmake --build --preset linux-x86_64-debug --target lc1_shadow_path_tests -j 8
cd build/linux-x86_64/Debug
. ./generators/conanrun.sh
./lc1_shadow_path_tests
```

迁移与地址读取修复的实机结果见[历史验证记录](../history/ray-query-validation.md)。

单关节刚性部件复用静态 BLAS，关节运动反映在 TLAS instance 变换中。
需要变形的部件在 `Skinned geometry` pass 执行 Compute 蒙皮并构建或更新帧槽独立 BLAS，
随后即使实例矩阵与 BLAS 地址未变，也重建 TLAS 以更新边界。
光栅可见性和 ray query 使用同一网格；变形接收面不复用历史。蒙皮数据与资源归属见[资源管理](resources.md#骨骼蒙皮)。
