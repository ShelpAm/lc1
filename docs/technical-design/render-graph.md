# RenderGraph 渲染调度

应用的帧录制回调创建局部 `RenderGraph`，调用 `Renderer::add_passes()` 注册场景渲染，
再追加 ImGui overlay，在录制 GPU 命令前编译依赖，然后在调用者已开始录制的
`CommandBuffer` 中同步执行。回调随本次调用结束销毁，不会把上一帧的帧槽、
相机、draw span 或输出目标保存在 Renderer 成员中。离屏调用可继续使用
`Renderer::record()`，它创建并执行只包含场景渲染的局部图。

`record()` 和 `add_passes()` 接收持久的 `scene::Scene` 与显式的相机引用；
输出设置和文字输入仍为独立参数。Scene 的所有权及更新约定见[资源管理](resources.md#持久渲染场景)。
注册时从 Scene 生成灯光和 draw 列表，与相机一起保存到下述 `FrameScene` 快照；
场景与相机只需存活到注册返回，引用的材质和 GPU 资产继续遵守录制及 GPU 完成约束。

## 当前通道

`frame.inputs` 表示注册时复制的相机、灯光和 draw 记录；`output.target` 表示调用者
提供的输出目标。两者以逻辑资源导入；输出目标以及 draw 引用的 GPU 资源仍由调用者持有。

| pass | 输入 | 输出 |
|---|---|---|
| Frame uniforms | `frame.inputs` | `frame.uniforms` |
| Light clusters（超过 10 盏灯） | `frame.uniforms` | `light.clusters`，每个 frame slot 独立持有 mask buffer，compute 写入后通过 barrier 供阴影 compute 和 HDR fragment 读取 |
| Skinned geometry | `frame.inputs` | `geometry.ready` |
| Material preparation | `frame.inputs` | `material.frame` |
| Ray-query scene | `frame.inputs`、`geometry.ready`、`material.frame` | `ray.scene` |
| Shadow frame preparation | `frame.inputs` | `shadow.frame`、`shadow.history` |
| Shadow receivers | `frame.uniforms`、`geometry.ready`、`shadow.frame` | `shadow.receivers`、`scene.surface` |
| Shadow visibility | `shadow.receivers`、`scene.surface`、`frame.uniforms`、`ray.scene`、`shadow.frame`，启用分簇时另读 `light.clusters` | `shadow.raw_visibility` 覆盖 `shadow.receivers` |
| Temporal shadow resolve | `frame.inputs`、`shadow.raw_visibility`、`scene.surface`、`shadow.history`、`shadow.frame` | `shadow.temporal_visibility`、`shadow.temporal_surface` |
| Spatial shadow filter | `shadow.temporal_visibility`、`scene.surface`、`frame.uniforms` | `shadow.filtered_visibility` 覆盖 `shadow.raw_visibility` |
| DDGI probes（启用 DDGI 时） | `frame.inputs`、`ray.scene`、`frame.uniforms`、`scene.surface`、`material.frame` | `ddgi.irradiance` |
| Fire flow（火源可见时） | `frame.inputs` | `fire.flow` |
| HDR lighting（含世界文字与粒子） | `frame.inputs`、`frame.uniforms`、`shadow.filtered_visibility`、`material.frame`，启用分簇时另读 `light.clusters`，水面可见时另读 `ray.scene`，启用 DDGI 时另读 `scene.surface` 和 `ddgi.irradiance` | `hdr.color`、`scene.depth` |
| Cloud ray marching（可选） | `frame.inputs`、`scene.depth` | `cloud.result` |
| Cloud composite（可选） | `hdr.color`、`scene.depth`、`cloud.result` | `hdr.cloud` |
| Fire volume（火源可见时） | `hdr.color` 或 `hdr.cloud`、`scene.depth`、`fire.flow` | `hdr.fire` 覆盖输入的 HDR 图 |
| Bloom（可选） | `hdr.color`、`hdr.cloud` 或 `hdr.fire` | `bloom.color` |
| Tone mapping | `hdr.color`、`hdr.cloud` 或 `hdr.fire`，启用 Bloom 时另读 `bloom.color` | `output.color` 覆盖 `output.target` |
| UI text | `output.color` | `output.ui_text` 覆盖 `output.color` |
| ImGui overlay（应用添加） | `output.ui_text` | `output.ui` 覆盖 `output.ui_text` |

Renderer 注册 Frame uniforms、Skinned geometry 和 Ray-query scene，`RayQueryShadows::add_passes()` 注册随后的四个 shadow pass。
Renderer 还注册 Material preparation、HDR lighting、Bloom、Tone mapping 和 UI text，并调用 DDGI 和 Cloud 模块注册各自的 pass。
应用将 ImGui overlay 注册为 `output.ui_text` 的最后一个 consumer，渲染层无需依赖 ImGui。
有[火源](lighting.md#体积火焰)进入视野时，Fire volume 加载 `hdr.cloud`（关闭云层时使用 `hdr.color`），
原地混合后恢复 shader read layout 并提供 `hdr.fire`。这使没有不透明背景的火焰也能叠加在天空上。
Fire flow 与前一帧的 vertex 和 fragment 读取以及本帧的绘制通过 graphics queue 上的 barrier 同步。
两个 Cloud pass 和体积火焰共享当前帧的 `scene.depth`。常规视角在 Cloud ray marching 中按深度截断射线，
高空半分辨率路径在 Cloud composite 中按场景像素处理遮挡。合成也用深度区分天空和地面。
Renderer 在注册 Bloom 和 Tone mapping 时为它们选定同一张 HDR 输入图。
未绘制火焰时直接使用 `hdr.cloud` 或 `hdr.color`。其他 pass 仍可声明读取 `scene.depth`。
体积纹理与合成算法见[体积云](volumetric-clouds.md)。
`frame.uniforms` 表示已经上传到当前 frame slot 的 camera（含 fog）、lights 和 object transforms。
Material preparation 为同一材质的 draw 分配同一个记录。Ray-query scene 等待材质索引和变形几何就绪，
再准备当前帧槽的 TLAS（`ray.scene`）与按原始 draw ID 寻址的命中数据。Shadow visibility、DDGI 和带可见水面的 HDR lighting 分别声明读取它。
Shadow frame preparation 准备 shadow attachments、history image 和本帧的 temporal UBO（`shadow.frame`）。
Shadow receivers 一次 rasterization 写出接收表面信息和 `scene.surface`。Shadow visibility 通过 storage image 在 GENERAL layout 下原地写回，随后切回 shader-read-only 供 temporal resolve 采样。
`scene.surface.xyz` 保存像素中心的 world position，`.w` 保存 24-bit packed normal，背景的 clear value 为 −1。
零是有效的 normal 编码。DDGI resolve 用这张 image 判断 coverage，因此可以在 Spatial shadow filter 之前执行。
HDR 对半分辨率 irradiance 做 upsampling 时也读取 `scene.surface`。关闭 DDGI 的帧释放该槽的探针中间图像，在执行时使 probe history 失效。该帧没有 `ddgi.irradiance` producer。

光照 pass 保留线性 RGBA16F HDR、最多 4× MSAA 和 pass 内 resolve，之后才执行色调映射。
水面、世界文字和透明粒子在光照 pass 的同一个渲染实例末尾依次绘制：瞬态 MSAA 附件不保证跨实例内容，
留在同一实例里既能复用场景深度做遮挡，也不需要第二次 resolve。详见[文字渲染](text-rendering.md)。
粒子启用深度测试但不写深度，按相机深度从后向前排序；不进入 TLAS 和 DDGI。
Bloom 在 resolve 后执行半分辨率高亮提取和两次分离模糊。各阶段显式同步，色调映射读取最终结果。
图的执行顺序由输入／输出依赖决定，不要求生产者先于消费者注册。

## 逻辑资源与同步

一个资源名只表示一个值或版本，由一个 pass 产生或从图外导入。
修改已有内容时需要使用新的输出名；导入和 pass 输出不能共用同一个名字。
多个输入来自同一个生产者时只生成一条依赖；同时就绪的 pass 按注册顺序选择。

用 `add_in_place_pass()` 在同一份 storage 上写入新版本时，要声明它覆盖的旧版本。
`compile()` 会把旧版本的 writer 和所有 reader 排在覆盖之前。例如，Spatial shadow filter 把
`shadow.filtered_visibility` 写回 `shadow.raw_visibility` 所在的 image。即使在整张图的末尾
注册一个读取 raw visibility 的 pass，它也会先于 Spatial shadow filter 录制。

只有需要读取旧内容的 pass 才把旧版本列入 inputs。例如 UI text 要在已有颜色上绘制文字，
Tone mapping 则会覆盖整个输出目标。单纯覆盖不会让 graph 保留旧 attachment。
同一版本只能有一个直接覆盖它的 pass。如果某个 pass 同时需要一张 image 覆盖前后的内容，
这些依赖会形成环，`compile()` 会报告相关 pass 和资源。要同时保留两个版本，需要独立的 storage。

上述声明用于安排录制顺序。各 pass 继续遵守该资源的 layout 和 barrier 约定，
使用 transfer 做 readback 的 pass 要在返回前恢复后续使用的 layout。

Shadow receivers、HDR lighting 和两个 Cloud pass 通过 `add_attachment_pass()` 注册整张 attachment，后续 compute 和 fragment shader 均可采样。
`compile()` 逐个检查 output。只要有一个 reader，recorder 就用 `eStore` 保留该 output。
`execute()` 在 producer 之后为它录制一次从 attachment write 到 fragment 和 compute sampled read 的 barrier，
所有 reader 共享 `SHADER_READ_ONLY_OPTIMAL`。没有 reader 的 output 使用 `eDontCare`，跳过这次 barrier。
例如，只读 HDR color 的帧会丢弃 depth，即使同一个 pass 同时写入两张 image。
当 readback 是唯一 reader 时，需要把它注册为 pass 来保留 output。它可以在回调中将 image 转到
`TRANSFER_SRC_OPTIMAL`，完成复制后恢复供其他 reader 使用的 layout。

每个 recorder 负责准备 attachment 的起始 layout，并在返回时结束 dynamic rendering。
compute、transfer、TLAS 和跨帧 history 的同步仍由相应的 pass 或调用者负责。

同一 `Renderer` 的各 frame slot 共用一组 `SceneAttachments`，包括 shadow visibility、surface、
shadow depth、场景 depth、MSAA color、HDR resolve、云层合成结果和 Bloom。每帧在同一条 queue 上按录制顺序提交。
下一帧覆盖这些图像前，barrier 必须覆盖前一帧的读写，包括 shadow compute 和云层、火焰的 depth 采样。
需要读回中间图像时，在本帧录制读回命令。最终输出目标由调用方持有。

渲染尺寸、MSAA 或是否需要 surface 发生变化时，Renderer 改用新的一组图像。
每个 `FrameResources` 保留本次提交的引用，直到自己的 fence 完成后才可替换。
descriptor heap、CPU 写入的 buffer 和可独立改变分辨率的云层步进图仍按 slot 管理。

阴影跨帧历史仍由 `RayQueryShadows` 双缓冲持有，resize 时等待整个设备空闲；
DDGI 的固定尺寸双缓冲由 `Ddgi` 持有，发光三角形预处理、射线采集、探针融合、空间分块发光候选筛选（仅在缓存失效时）与半分辨率间接光在一个节点内顺序录制，
与 HDR 采样之间有显式附件写入到片元读取屏障；
空间滤波结果不写回时间历史。Temporal shadow resolve 写完 history 后轮换索引并保存本帧信息。

`FrameLoop` 继续负责 acquire、submit、present 及输出图片转换。
Renderer 接收和返回的目标布局均为 `COLOR_ATTACHMENT_OPTIMAL`；UI pass 保留色调映射
写入到附件 load／混合的屏障。交换链信号量的 `COLOR_ATTACHMENT_OUTPUT` 等待阶段和同步规则不变。

## 编译与生命周期

`compile()` 返回 `std::expected<void, std::string>`，检查缺失输入、重复生产者、
资源自身依赖、环、重复 pass 名、空名字及空回调。错误包含相关 pass／资源名。
图变更或编译失败后，旧执行顺序立即失效；必须重新成功编译才能 `execute()`。
失败不会留下可执行的部分顺序，应用和 Renderer 的录制入口通过 `throw lc1::Error(...)` 报告编译错误。

成功加载另一个世界后，Application 会在新世界首帧前调用 `Renderer::reset_history()`。
首帧会重新更新全部 DDGI probes，并从长度 1 开始积累 shadow history，即使相机和 receiver 都在原处。
帧槽轮换和同一世界的容量扩充继续沿用已有 history。

一般图可以重复执行，但当前阴影回调会上传当帧数据并轮换历史，因此每次注册的
渲染帧只执行一次。回调借用的对象必须存活且输入保持不变，直到同步执行返回；
回调不得修改正在执行的图。

Renderer 在 `add_passes()` 注册时将相机、灯光和 draw 记录复制到一份不可变的
`FrameScene` 快照，由阴影和光照回调共同持有；各 pass 不重复复制列表。
Application 直接传入 `WorldPresentation::scene()` 与玩家相机；注册返回后可以修改原场景或相机。
快照复制 draw 记录中的变换和标记，但不复制 mesh/material 指向的 GPU 资源；
这些资源及 Renderer、FrameResources、输出目标仍必须满足原有生命周期要求。
文字输入按值捕获，字体资源仍为借用。

## 验证

`lc1_render_graph_tests` 加入 CPU CTest，验证乱序注册、分支汇合、导入和版本、
覆盖前的多个 reader、覆盖分叉与读写环、缺失依赖、重复生产者、未读 attachment 的 store op、编译失效及恢复。测试回调只记录 CPU 结果，
不创建 Vulkan 设备或调用 Vulkan 命令。

真实渲染通过显式 GPU 目标验证：`lc1_shadow_path_tests` 覆盖 1×／支持的 MSAA、
双帧槽、空场景、无灯光与恢复、resize、caster 变化及遮挡像素。它在整张场景图注册完后追加两个 reader，
从同一张 image 读回 raw visibility 的移动标记和 filtered visibility 的 history 长度。
`lc1_pbr_tests` 检查材质、HDR 和输出设置；`lc1_temporal_shadow_tests` 检查历史累积和空间滤波。
`lc1_cloud_tests` 还在关闭 Cloud 时单独注册 depth reader，回读前景和天空像素。
`lc1_pbr_tests --ddgi` 会在覆盖 raw visibility 前读取 DDGI 结果，逐像素比较半分辨率 coverage 与原始 receiver ID。
运行命令与 Conan 环境见 [ray-query 阴影](ray-query-shadows.md)。

历史实机结果见 [2026-10-09 验证记录](../history/render-graph-validation-2026-10-09.md)。

## 人物面板离屏预览

Application 在世界图之前按需调用独立 Renderer 的 `record()`，将所选角色和当前装备绘入固定尺寸 UNORM 目标。
预览不启用云、DDGI 或 Bloom，使用两盏固定摄影棚灯光。预览输出按主窗口的编码约定写入 UNORM 纹理，避免 ImGui 采样时重复 sRGB 解码。它与世界分别使用当前帧槽内的资源，
图片随后转换为 `SHADER_READ_ONLY_OPTIMAL`，由 ImGui overlay 采样。下一次写入前的屏障覆盖上一帧的片元采样；
后台共用同一 graphics queue。图片和 ImGui 描述符由 Application 管理，GPU 结束后才能销毁。
界面、姿态和资产借用约定见[人物面板](code-layout.md#角色与背包界面)。

预览开启 `OutputSettings::transparent_background`：HDR 背景清为 alpha 0，实体表面仍输出 alpha 1，
色调映射保留 HDR alpha。预览关闭云、Bloom 和文字，背景为零辐射；ImGui 用 straight alpha
将人物或物品直接混合到外层面板。普通游戏输出保持默认不透明清屏。

## Graphics settings

`Application` owns the active and editable `GraphicsSettings`. Presets are complete records in
`runtime/client/graphics-presets.yaml`; selecting one replaces the editable record. A modified record
is shown as Custom. The Graphics window appears with the Settings menu. Apply saves the record
beside the configured UI settings file as `graphics-settings.yaml`, waits for outstanding GPU work,
and passes it to `Renderer::apply_settings()`. Loading a world leaves the active settings intact.
MSAA is resolved against the HDR/depth formats supported by the device; the UI shows the active value.
Sample Shading controls opaque fragment frequency independently. With `sample_shading: false` (also the fallback for older files), a covered primitive shades once per pixel using centroid interpolation. With `true`, it shades at every covered MSAA sample. Water always keeps sample shading. Coverage, depth and HDR resolve use the effective MSAA count in both modes.
The initial choice is Native Performance when no user settings file exists. An existing user
settings file takes precedence, including an explicitly saved High configuration. Startup logs
record the settings path and effective rendering options. Parsing validates external values once.

The first implementation exposes render scale, MSAA, VSync, FPS limit, ray-query shadows and their
sample cap/spatial filter, DDGI rays/update budget, cloud march budgets, and Bloom enablement.
Preset values do not change scene lights, weather, collision, animation timing or simulation ticks.
Shadow Map, independent shadow/cloud resolution controls and GPU skinning are not implemented.
The current presets are tuning starting points, not FPS guarantees.
`Native Performance` keeps render scale at 100%, uses 4× MSAA with pixel shading, disables ray-query shadows and
DDGI, and retains Bloom and clouds with 16/2 march steps. It is an explicit native-resolution
option; High remains selectable and existing saved settings are preserved. Individual controls remain
editable after selecting it. The earlier 1× MSAA measurements are recorded in the
[default-startup 4K investigation](../history/4k-default-startup-2026-12-06.md).

Settings are copied into the immutable `FrameScene`. Internal HDR, depth, shadows, DDGI resolve,
clouds and Bloom use the scaled extent. Tone mapping samples the HDR image at output resolution;
at native resolution it retains the original texel load. Screen text and ImGui remain at output
resolution. An MSAA change selects a new set of scene attachments on the next frame.
Applying settings invalidates temporal histories; resizing a shared history retains its existing
all-submissions wait requirement. VSync changes recreate the swapchain on the next loop iteration.
VSync off uses the existing Mailbox/FIFO fallback policy; FPS limit zero disables the CPU limiter.

The render graph registers `Ray-query scene` when shadows, scene DDGI or visible water need it. Water reflection and refraction use the TLAS even with shadows and DDGI disabled.
When only [water rays](lighting.md#透明水面) use the TLAS and no skinned caster is within reach,
the renderer keeps vertex shader skinning as it does for raster-only frames.
Static BLASes are built lazily when a ray scene first references them. Existing BLAS/TLAS
allocations may remain cached when disabled. A later enable uses the current deformation and updates
TLAS before the first query. Mesh ownership and GPU completion constraints remain unchanged.

With shadows disabled and DDGI active, `Scene surface` generates positions/normals with a fragment
entry point that performs no ray queries. It does not register shadow temporal resolve or filtering.
With both disabled, surface generation is skipped too. HDR uses full visibility without reading a
shadow descriptor. With spatial filtering disabled, HDR reads the current temporal result directly.
`HDR lighting` explicitly depends on `geometry.ready` even when no ray-query pass exists.

The `graphics_settings` suite checks invalid input in `invalid_settings` and uses a temporary
file in `settings_round_trip`. Only `graphics_presets` reads the shipped preset file. It checks
the native-resolution default and verifies that a saved High preset takes precedence.
`lc1_shadow_path_tests` covers independent DDGI, shadow disable/enable after deformation, resolution
and MSAA changes, and exact pixels after restoring the original settings. Run these GPU checks with
validation enabled. Performance runs disable validation separately and use identical save/view/output
resolution, with warmup excluded.
