# Shader object 渲染

项目的生产绘制通道及 GPU 测试使用 `VK_EXT_shader_object`，不创建或绑定
graphics pipeline。`Pipeline`、`PipelineKind`、`ShaderModule`、`ShaderStages` 已删除。
ImGui 官方 Vulkan 后端仍管理自己的 pipeline、pipeline layout 和 descriptor set。

## 资源与状态

`mesh_vertex.slang` 为顶点和计算着色器提供同一个蒙皮函数。每个顶点从静态 `VertexInfluences` 读取 `uint4 joints` 和 `float4 weights`（步长 32 字节）。
每个关节矩阵按列保存 12 个 float，shader 按非零权重混合后再变换位置、法线和切线。
使用 vertex shader 蒙皮时，材质 pass 通过 24 字节 push data 传入帧描述符索引和两个 64 位地址，分别指向顶点的关节索引与权重、当前 joint palette。
刚性或已变形的网格将两个地址置零。

使用 compute skinning 时，`skinning.spv` 的 `skinMain` 通过 push data 取得当前批次的 64 位任务表地址。
每组 128 个线程处理同一 mesh 的连续顶点，从 40 字节的任务记录读取绑定顶点、输出、顶点关节索引与权重、joint palette 的地址以及有效顶点数。
每次 dispatch 最多 65535 组。输出沿用 Vertex 的 60 字节步长，供光栅、BLAS 和 ray hit 共用。
输入与帧槽生命周期见[骨骼蒙皮](resources.md#骨骼蒙皮)。

`RayQueryShadows` 单独持有 compute shader object，绑定 `traceMain` 后 dispatch。
`shadow-trace.slang` 通过原生 heap 访问 RWTexture2D，Slang 生成 Unknown image format，
因此应用和渲染测试启用 `shaderStorageImageReadWithoutFormat` 和 `shaderStorageImageWriteWithoutFormat`。
同一 RGBA32Uint image 的 storage 和 sampled descriptor 各占一个独立 slot。

`resources/ShaderObject` 从文件读取对齐的 SPIR-V words，检查长度、magic 和入口名称，
创建并拥有 `vk::raii::ShaderEXT`。创建使用 `eDescriptorHeap`，descriptor set layout 和
push constant range 均为空；资源索引仍通过原生 descriptor heap 与 push data 提交。
设备需要检查并启用 `shaderObject`，应用、带 surface 的默认设备路径和离屏 heap 测试
均已声明这一要求。动态状态命令使用 shader object 提供的能力，不额外要求整组
extended dynamic state 扩展或无关 feature。

`render/GraphicsShaders` 只拥有一个顶点阶段和可选片元阶段。它以 `bindShadersEXT`
绑定 shader，显式解除未使用的 tessellation/geometry 阶段；深度通道也解除 fragment。
当前设备没有启用 mesh/task shader。阶段接口由现有 Slang 入口约定匹配，shader 创建时
显式传入实际的 `nextStage`，最后一个阶段传入空 flags。它不持有固定功能状态、pipeline 或 layout。

与旧 shader module 不同，shader object 是绘制时直接使用的可执行资源：各 pass 保存它们，
直到全部 GPU 使用结束后才能销毁。Device 仍须比 shader 长寿；应用退出的 GPU 等待不变。
绑定助手属于 render，`resources/CommandBuffer` 不包含或绑定 render 层的 shader 类型。

各 pass 在所属类中持有自己的 `GraphicsState` 配置，与对应的 `GraphicsShaders` 一起保存。
`Renderer` 持有主通道、粒子和色调映射状态，`TextPass` 持有世界文字与界面文字两套状态；
`RayQueryShadows` 持有可见度、时间累积和空间滤波状态。
主通道附件创建和 `sample_count()` 都读取
`Renderer` 的主通道状态中的采样数，避免与录制状态维护两份配置。
这些值描述 pass 所需的状态，不缓存命令缓冲当前状态。

`set_graphics_state` 在每个 pass 开始时应用其配置，显式设置顶点输入、拓扑、剔除、深度、depth bias、
采样数、sample mask、颜色写入及混合状态（默认关闭，文字通道打开直线 alpha 混合）。顶点描述是固定数组，
状态设置不做堆分配。
viewport/scissor 由调用方用 `setViewportWithCount` / `setScissorWithCount` 设置；
网格 draw 保留按模型行列式切换 front face。各 pass 不依赖前一 pass 或 ImGui 留下的状态。

| 通道 | 顶点输入 | 采样 | 颜色附件 | 深度 |
|---|---|---|---|---|
| PBR | 完整 Vertex | 1×/2×/4×，不透明物体可选逐采样着色 | RGBA16F | 测试并写入 |
| 世界文字（并入 PBR 通道） | 完整 Vertex | 同 PBR | RGBA16F，alpha 混合 | 测试并写入 |
| [透明粒子](lighting.md#透明粒子)（并入 HDR 通道） | 无，程序六顶点贴片 | 同 PBR | RGBA16F，alpha 混合 | 测试，不写入 |
| [体积火焰与火星](lighting.md#体积火焰) | 无，局部投影矩形和火星实例 | 1× | RGBA16F，alpha 混合 | 读取最近场景深度，不写入 |
| Bloom 提取/模糊 | 无，全屏三角形 | 1× | 半分辨率 RGBA16F | 关闭 |
| Ray-query 可见度 | Vertex 的 position 和 normal | 1× | RGBA32Uint + RGBA32Sfloat | 测试并写入 |
| 时间累积 | 无，全屏三角形 | 1× | RGBA32Uint + RGBA32Sfloat | 关闭 |
| 空间滤波 | 无，全屏三角形 | 1× | RGBA32Uint | 关闭 |
| 色调映射 | 无，全屏三角形 | 1× | 调用方输出格式 | 关闭 |
| 界面文字 | 完整 Vertex | 1× | 调用方输出格式，alpha 混合 | 关闭 |

格式支持检查、负高度 viewport、HDR resolve、时间历史、TLAS、帧槽 fence 和 resize 同步
沿用现有契约。色调映射的全屏 pass 继续使用原来的正高度 viewport。

## 完整逐采样着色

shader object 没有对应 `sampleShadingEnable/minSampleShading` 的动态状态命令。
Vulkan 规定片元入口静态使用 `SampleId` 或 `SamplePosition` 时启用完整 sample shading，
等价于 `minSampleShading = 1.0`；仅设置多采样附件不能代替这个要求。

MSAA 决定覆盖、深度测试与 resolve 的采样数。默认关闭 Sample Shading，不透明物体使用不读取 SampleId 的入口。
`centroid` 将插值位置限制在图元覆盖范围内，同一像素内不同图元仍分别着色。水面保留逐采样插值，避免在岸边外推水深。
开启 Sample Shading 时，不透明物体的片元入口接受 `SV_SampleIndex`，使用 `EvaluateAttributeAtSample` 在该采样点插值 UV。
这提供实际的 SampleId 读取，避免未使用的参数在优化时被删除。阴影可见度仍单采样计算，
没有按 MSAA 采样点重复 ray query。

`descriptor_heap_shader_interfaces` CTest 除原生 heap 检查外，还检查像素版本带有 Centroid 且没有 SampleRateShading 或 SampleId。逐采样的不透明物体和水面 shader 必须保留
`SampleRateShading` capability、`BuiltIn SampleId` 与对它的 `OpLoad`。
`lc1_descriptor_heap_tests` 增加逐采样 GPU fixture：输出采样编号的一阶、二阶矩，
读取 resolve 后的全部像素并比较解析均值，同时检查公共动态状态可覆盖故意留下的错误状态。

参考：[Vulkan shader object 状态要求](https://docs.vulkan.org/spec/latest/chapters/shaders.html#shaders-objects-state)、
[sample shading 规则](https://docs.vulkan.org/spec/latest/chapters/primsrast.html#primsrast-sampleshading)。

历史结果见[验证记录](../history/shader-objects-validation.md)。运行与测试入口见[构建指南](../../BUILD.zh-cn.md)。
