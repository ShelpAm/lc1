# 光照

当前使用 metallic-roughness PBR 直接光照：GGX 法线分布、Smith-GGX 遮蔽项、Schlick Fresnel
及 Lambert 漫反射。底色为 sRGB 贴图解码后的线性颜色乘材质 factor、顶点颜色；顶点颜色只表达材质色。

不透明物体默认按像素计算材质与直接光。开启 Sample Shading 后按 MSAA 采样点计算，阴影可见度始终按像素计算。

```text
L = 从表面指向光源的单位向量
V = 从表面指向相机的单位向量
N = 世界空间单位法线
H = normalize(L + V)
alpha = max(roughness, 0.045)²
F0 = lerp(0.04, base_color, metallic)
diffuse = (1 - F) * (1 - metallic) * base_color / pi
specular = specular_weight * D * G * F / (4 * NdotV * NdotL)
color = emissive
      + ddgi_irradiance * base_color * (1 - metallic) / pi
      + Σ visibility * radiance * (diffuse + specular) * NdotL
```

`specular_weight` 默认为 1，只有[干燥草地和泥土](#地表细节)降低直接光的镜面反射。
背光、视线处于表面背侧或半程向量退化时，直接光 BRDF 为零。`sample_light` 已计算点光源的距离衰减和
聚光灯的锥角衰减，这些权重只应用一次。主通道保留最多 4× sample shading，按实际 HDR 和深度格式
选择支持的采样数。主场景通过局部 DDGI 提供漫反射间接光。
关闭 DDGI 时，若场景提供了天空辐亮度，使用均匀上半球近似，漫反射项为
`sky_radiance * (1 + N.y) / 2 * base_color * (1 - metallic)`。天空辐亮度随昼夜变化，
不追踪天空遮挡，封闭空间内也可能收到天空光。DDGI 开启时只使用其 irradiance。
当前没有镜面 IBL，金属不接收 DDGI 漫反射。

`scene::PbrParameters` 保存线性参数，`scene::PbrMaterial` 另带非拥有的 CPU 图像引用。
游戏持有 `MaterialInfo`（参数及 GPU 纹理/采样器借用），`DrawItem::material` 指向它。
多个物体可共享并修改同一份 CPU 材质，不再创建 `GpuMaterial`，也没有独立材质 descriptor pool
或 64 个存活材质的限制。参数使用 glTF 默认值；程序生成的普通表面显式设 metallic = 0、
roughness = 0.8。

`Renderer` 在注册渲染图时校验绘制输入，阴影和光照共用该帧快照。记录命令时将材质参数及 heap 索引复制到当前 `FrameResources`。
每个 draw 独立使用 object 和 frame UBO。frame UBO 保存该 draw 的资源索引。
同一帧内引用同一份 `MaterialInfo` 的 draw 共用一次 material UBO 上传，光栅和 ray hit 使用同一份索引。camera/lights 在同一帧槽内共享。CPU 参数只需活到 record
返回，mesh、纹理和采样器则必须活到对应 GPU 工作完成。

主材质通道使用原生 descriptor heap。每个帧槽持有自己的 heap；buffer 描述符在创建时分配，
纹理/采样器槽位首次使用时分配，后续在等待该槽 fence 后原位写入。因此改变参数、换纹理或
resize 不持续消耗新槽位，也不修改其他在途帧的描述符。buffer 的重复查询通过每个帧槽自己的 `DescriptorHeapCache`；会原位重写的 image 槽位
直接持有索引，不与缓存的资源身份混用。
主材质在一次 command recording 内按 texture 身份复用 image descriptors。下一帧重新读取参数和纹理绑定，
重新建立材质映射，以反映共享材质的修改与替换。

`make_frame_resources` 的 object capacity 决定 frame 所需的最少 image/buffer slot 数量。
每类 heap descriptor 的初始目标为 65,536 个 slot；image/buffer 的实际需求超过目标时按需求分配。
sampler capacity 按 `maxSamplerHeapSize` 裁剪；image 与 buffer 共用 `maxResourceHeapSize`，
计算时包含 reserved range、descriptor stride 和分区 alignment。先保留所需 buffer 的空间，
再为 image 增加余量，剩余空间用于 buffer 余量。所需 image/buffer 无法同时容纳时在分配前明确报错。
AS capacity 保持为 0；heap 不自动扩容，用尽后继续报告对应 heap full。

材质 sampler descriptors 在每个 frame slot 内按 `SamplerCreateInfo` 共享。每次录制重建配置索引，
复用已经分配的 slots；同配置的 draw 数量增长不会增加 sampler 数量，配置随帧变化也不会累积旧 slots。
Renderer 的 sampler heap 预留量遵守 device 的 `maxSamplerHeapSize` 与 reserved range，
实际不同配置超过容量时仍由分配器报错。

阴影、时间累积、空间滤波和 tone mapping 也都使用 native descriptor heap。
Frame uniforms 在当前 frame slot 上传一次 camera、lights 和 object transforms，供 HDR、DDGI 和 shadow pass 读取。
Shadow receivers 每个 draw 的 push data 携带该 draw 的 object 索引、receiver ID 和移动标记。各通道使用 shader object，不创建 graphics
pipeline、pipeline layout 或 descriptor set layout/pool。ImGui 按显式约定继续使用官方 Vulkan
后端，其内部 pipeline 和 descriptor set 是例外。逐采样版本通过实际读取 `SV_SampleIndex`
并在该采样点插值 UV 保持完整 sample shading；实现及验证见 [shader object](shader-objects.md)。

已采样底色、metallic-roughness 和 emissive；MR 的 G 是粗糙度，B 是金属度，分别乘 factor。
`GpuTexture` 上传时必须显式指定 `TextureColorSpace`，由调用方根据贴图用途选择 Srgb 或 Linear。
底色和 emissive 使用 `TextureColorSpace::Srgb`，MR 使用 `Linear`，错误的色彩空间在绘制前验证时报错。
缺少上述贴图时绑定白色替代纹理，因此常量 factor 同样有效。
normal 贴图已接入，必须使用 `TextureColorSpace::Linear`；`normal_scale` 缩放切线空间 XY 分量。
材质 UBO 的 `flags` bit 0 表示贴图存在。没有贴图或强度为零时直接用网格法线，不采样默认法线纹理。
occlusion 仍待 IBL 接入，非空贴图目前明确报未支持。
普通 PBR 材质仍按不透明单面绘制，alpha 不开启混合；参与投影的几何仍视为不透明遮挡物。
火把、炉火和篝火的透明效果独立于普通材质，不将 glTF alphaMode 自动转换为透明材质。

颜色先写入 RGBA16F 附件，在 HDR 空间完成 MSAA resolve，再用单采样全屏通道执行
`mapped = (color * exposure) / (1 + color * exposure)`。渲染器曝光默认 1，主游戏初始曝光为 2，必须有限且大于零。
输出到 sRGB attachment 时由硬件编码；UNORM 显示输出显式传 `OutputEncoding::Srgb`，
线性离屏输出使用默认 `Linear`，避免二次 gamma。超出 half-float 范围的亮度饱和到 65504。

天空背景由场景给出：`scene::Scene::set_sky()` 的线性 HDR 颜色就是渲染器清除到的背景，
未设置的场景保留默认日间蓝（`scene::Sky{}` 的默认值）。主场景按太阳高度在昼间蓝、地平线
暖色和夜间近黑之间插值，因此天空与体积云的照明同步（云的 `ambient_scale` 用的就是同一个
颜色）。体积云在此基础上按层式密度积分渲染，并在色调映射前与 HDR 合成，见
[体积云](volumetric-clouds.md)；它不参与场景几何的光照或阴影。
程序生成的箱体各面拥有独立法线；地面和道路法线朝上。OBJ 保留自带法线，没有法线时使用三角形面法线。顶点法线通过模型矩阵的逆转置变换到世界空间，并在片元阶段重新归一化，因此支持非均匀缩放和镜像变换。零缩放等不可逆模型矩阵会在上传前报错。

### 不透明物体的 shader 选择

没有 `WaterField` 且 DDGI 不使用 mesh emitter 时，Renderer 为不透明物体选择 `opaque-dry.spv`。
它与 `shader.spv` 共享源码，编译时省去岸边、水下和近场发光面查询。默认像素着色时分别使用 `opaque-dry-pixel.spv` 和 `opaque-pixel.spv`。两条路径都保留材质、直接光、
可见度、DDGI probe 和材质自身的 emission。只要场景含有水场（包括已干涸但仍潮湿的河岸）或启用发光面 GI，
就使用完整 shader。水面本身始终使用 `water.spv`。

## 远景距离雾

`scene::DistanceFog` 是可选的场景表现设置，默认关闭。`Scene::set_fog()` 在入口检查
线性 HDR 雾色与距离范围，再随 `FrameScene` 一次性快照进当前帧；不影响碰撞、阴影或 DDGI 光照。
主材质着色按相机到片元的世界空间距离，以 `smoothstep(start, end, distance)` 混合表面 HDR 颜色和雾色，
起点内保持原色，终点外完全融入雾色。雾在 Bloom、曝光和 sRGB 编码之前计算；
雾只作用于场景表面和世界粒子，不覆盖天空底色。[体积云](volumetric-clouds.md) 在独立通道
绘制，不复用地面材质的距离雾，也不叠加统一的全屏雾层。
粒子按中心距离使用同一过渡，保持透明排序、透明度与深度测试；界面和文字不受距离雾影响。

`CameraData` 包含 fog 参数。材质和可见度 shader 使用 `frame_uniforms.slang` 中的同一个定义，布局与 C++ `render-data.hpp` 对应。
相机 buffer 仍只在帧准备阶段上传，不增加纹理、深度读取、渲染附件或后处理通道。
地图默认使用 800～15000 米的距离雾。高空俯瞰时，雾的终点至少为相机海拔的四倍，让整张地图保持可辨。
雾色随日照高度变暗，800 米内的角色与建筑保持清晰；距离范围由地图的 `environment.fog` 指定。
这只是距离空气透视，没有体积散射、光柱或高度雾。

Esc 打开调试面板后，`Fog` 可开关距离雾，`Fog start (m)` 和 `Fog end (m)` 可拖动调整，
Ctrl 点击数值可直接输入。调整在下一渲染帧生效，关闭时保留距离；起点非负且终点必须大于起点。
这些参数属于当前会话的表现设置，不写入 checkpoint，重启恢复默认值。

`lc1_pbr_tests --fog` 在 1×、4× MSAA 下检查近处原色、中距离线性混合、
1500～3500 米的远景过渡、天空保持不变、粒子遮蔽及关闭后恢复，并执行原有粒子/Bloom 回归。

## 切线与法线贴图

`Vertex::tangent` 的 xyz 是物体空间切线，w 是副切线手性（+1 或 -1）；默认全零表示没有切线。
`generate_tangents(vertices, indices)` 使用 Conan 的 `mikktspace/cci.20200325` 生成 UV0 切线，
按每个三角形角点的结果重新索引，因此会拆开 UV 镜像接缝，不能用旧索引覆盖不同切线。
`Model::generate_tangents()` 是当前 CPU 几何的便捷入口，在交给 `GpuModel` 或构造 `GpuMesh` 之前调用。
不使用法线贴图或使用世界坐标 triplanar mapping 的网格不需要执行这一步。

生成过程拒绝退化 UV、退化三角形、非法索引和非有限数据，失败时保留原网格。
对于已经烘焙好的法线图，应在非均匀导入修正之前准备匹配的切线；已有的切线会随模型修正变换、
正交化，并在镜像时翻转 w。绘制使用 UV 法线贴图却没有有效切线的网格时，会在 Vulkan 绘制之前报错。

顶点阶段用模型矩阵的线性部分变换切线，用逆转置变换法线，并将模型的镜像符号乘入切线手性。
片元阶段重新正交化 T、归一化 N，按 `B = cross(N, T) * sign` 构造副切线，再把采样法线转换到世界空间。
法线图采用切线空间 +Y 约定；Vulkan viewport 的 Y 翻转不需要额外翻转法线图的绿色通道。
阴影射线偏移、时间历史和空间滤波继续使用未扰动的表面法线；背向该表面的光不会因法线图而漏光。
这不改变轮廓、碰撞或实际几何高度。

## 球形面积光与阴影

`SphereLight` 用 `position` 表示球心，`radius` 表示半径，`shadow_sample_count` 控制阴影采样上限。
它与点光源一样，以中心位置计算方向和距离衰减。遮挡则在朝向着色点的光源圆盘上采样多个位置，
把未遮挡射线的比例作为 `visibility`。半径为零退化为点光硬阴影。
这是面积光阴影近似，PBR BRDF 仍以球心方向求值，不能表现光源面积对高光的完整影响。

进入阴影预算的方向光、点光和聚光灯投射 ray query 硬阴影。每个像素的光源可见度先进行时间累积，再供主通道读取。默认每帧 1 条射线、最多 32 帧历史；
材质、高光和光照衰减遵循 Sample Shading 设置，阴影射线数量不随 MSAA 倍增。
采样、缓冲布局和已知限制见 [Ray query 阴影](ray-query-shadows.md)。

### Clustered Forward+

Scene 可持有超过 256 盏灯。Renderer 每帧最多上传 256 盏，方向光优先，其余按与相机的距离选取。
前 10 盏使用 [Ray Query 阴影](ray-query-shadows.md)，其余仍计算直接光，visibility 为 1。
`LightsData` 的前 16 字节保存光源数、阴影光源数和 cluster mask 的 device address。

10 盏及以下直接遍历。更多灯光时，GPU compute pass 将视锥划分为 16 × 9 × 24 个 cluster，
深度每翻倍划分两层，首尾两层覆盖剩余深度。每个 cluster 用最多 8 个 32-bit mask 保存候选灯。
方向光覆盖所有 cluster，局部光源按 range 球体与 view-space AABB 相交测试。HDR 和水面直接光
按 fragment 的 clip XYW 查表，再执行精确衰减。DDGI 和水面二次射线可能命中屏外位置，
这些命中点遍历本帧上传的灯光，仍遵守阴影预算。

`lc1_pbr_tests --clusters` 对比带有 32 盏范围外光源时的 HDR 输出与单灯参考，
检查偏离中心的遮挡物、强弱光采样和 shadow slot，
并输出 1200 × 800、1× MSAA 下 10、64、256 盏灯的 CPU record 和 GPU timestamp 中位数。
每档预热 5 帧，测量 19 帧，不含图像读回。

点光、聚光和球形光使用独立的 `range`（米）。距离小于等于 0.8 × range 时保持 inverse-square 衰减，
最后 20% 乘以 `1 - smoothstep(0.8 * range, range, distance)`。达到范围时直接返回零，跳过遮挡查询。
直接光、DDGI 命中点和水面反射折射共用 `sample_light`。方向光不受范围影响。
局部光源默认 32 米，地图 `sphere_lights` 在 `runtime/client/presentation/maps.yaml` 中逐灯指定正值。
`Light` 的最后 4 字节（offset 60）保存 `range`，stride 仍为 64 字节。

## PBR 独立展示测试

启用 `BUILD_TESTING` 并构建 `lc1_pbr_tests` 后，在 build 目录运行 `lc1_pbr_tests --showcase`。游戏启动和读档均不创建展区。

独立展台固定使用不含巡逻房屋的 prototype 布局，以保持 LED 遮挡与探针参考场景稳定。普通 prototype 仍加载巡逻房屋。
展台与背板使用相同的 `ContinentBlock` 数据绘制并参与碰撞，中间保留 11 米通道。

| 位置（相对展区中心） | 展示内容 |
|---|---|
| 左前方 | 3×5 金属度／粗糙度矩阵；其前方增加 NORMAL OFF／x1／x2 三块相同表面的对照 |
| 右前方 | 程序生成的底色纹理、同图乘 tint、线性 MR 图；金／铜／银／铁色导体与蓝色涂漆 |
| 两侧中部 | 同功率点光／球形光、匹配的栏杆和球形遮挡物，比较硬阴影与软阴影；右侧有移动遮挡物 |
| 左后方 | 0.25／1／4／16／64 发光强度阶梯、发光贴图与曝光响应 |
| 右后方 | 使用轻微细节法线的镜像彩色方块、非均匀缩放椭球和旋转方块 |

光源支架使用开放框架，避免封闭的灯泡网格遮住自己的光源。发光表面只增加自身亮度，
显式开启 DDGI 自发光积分时也照亮附近表面；球形光仍是中心光照加软阴影近似。
展区使用共享网格、共享贴图及创建后不变的材质，动画只更新对象矩阵。
强波纹仅用于 NORMAL OFF／x1／x2 对照台；普通变换展品采用低幅度的细节法线，避免像深褶皱或穿孔。
标牌文字作为印刷内容，通过[文字渲染](text-rendering.md)的混合文字通道绘制：它在光照 pass 末尾
与场景共享深度，因此仍会被遮挡，但不参与 ray-query 投影，也不再走不透明材质通道。
ray-query 遵守此标志，切换投影资格时会重置阴影历史。

游戏中的灯光与曝光操作仍通过 Gameplay 输入路由。

| 按键 | 操作 |
|---|---|
| F10 | 全部 → 方向光 → 点光 → 聚光灯 → 球形光 → 仅发光材质 |
| PageUp / PageDown | 曝光增减半档，范围 1/32～16 |

窗口标题显示当前灯光模式与曝光。关闭直接光可以检查纯发光图案，降低曝光可以分辨高亮色阶。

`lc1_pbr_tests` 是需要显示/GPU 的显式测试目标，普通 CPU CTest 不运行它：

```bash
cmake --build --preset linux-x86_64-debug --target lc1_pbr_tests -j 4
cd build/linux-x86_64/Debug
. ./generators/conanrun.sh
./lc1_pbr_tests
```

测试实际 shader 的 BRDF 参考值、默认纹理、MR 通道、色彩空间、发光、粗糙度边界、各类光源、
HDR 读回、曝光、sRGB 输出、MSAA 后色调映射、resize、共享 CPU 材质修改、逐 draw 数据隔离及纹理切换。
还检查展区中央道路畅通、展台碰撞、动画矩阵更新、主场景斜视与地面视角。
CPU `tangent_space` 测试覆盖平面 UV、旋转 UV、镜像接缝和退化输入；模型测试覆盖烘焙的切线变换。
GPU 测试另检查默认法线、强度零、缺失切线、错误色彩空间、镜像 UV、镜像／非均匀实例变换，
并与直接写入世界空间参考法线的结果对照。
输出 `artifacts/pbr-showcase.ppm`、`artifacts/pbr-emission.ppm`、`artifacts/pbr-normals.ppm`、`artifacts/pbr-transforms.ppm` 和地面近景 `artifacts/pbr-ground.ppm`、路边装饰近景 `artifacts/pbr-roadside.ppm`，
地表与草密度专项可运行 `./lc1_pbr_tests --showcase`；`--player-models` 同时检查表现层密度切换不改变帧容量。
`artifacts/pbr-grass-zero.ppm` 与 `artifacts/pbr-grass-full.ppm` 提供密度两端的画面对照。
验证与同步验证均开启。
## Native heap 的字段读取约定

heap `ConstantBuffer` 中的矩阵与 `Light` 都**逐字段读取**，不整块传给 `mul` 或函数：
矩阵按 GLM 存储的列逐列读取后求线性组合（镜像手性用三列混合积），灯光逐字段读进局部
`Light` 再传给 `sample_light`。这不是风格偏好，而是绕开两个外部缺陷——NVIDIA 驱动对整块
矩阵加载的处理，以及 Slang 对 heap 嵌套数组的寻址。现象、触发形状、最小复现、外部链接与
复测方法见[外部缺陷记录](external-defects.md)第 1、2 条。[世界文字](text-rendering.md)
与场景几何共用 `frame_uniforms.slang` 中的相机变换，遵守同一读取约定。

PBR GPU 测试覆盖投影、物体平移、逆转置法线、镜像/非均匀缩放、镜像 UV，以及不同光源。
保留这些数值检查；升级 Slang 或改变 heap 读取写法时需重新运行，不能只检查编译成功。

各阶段的实机结果与未验证范围见[历史验证记录](../history/lighting-validation.md)。

## 手持手电筒

聚光灯由角色已装备的手电筒及开关状态驱动，不再固定绑定观察者；镜片位置与观察方向决定光束，
卸下或死亡后关闭。使用与存档契约见 [资源与穿戴](equipment.md#手电筒)。

## 地图环境

[maps.yaml](../../runtime/client/presentation/maps.yaml) 的每项通过 `continents` 指定适用的大陆 ID。每个 ID 只能匹配一项。
`present` 和 `prototype` 共享村庄布局和环境配置。要分别调整两张地图，可以把它们分成两项。

- `environment` 指定日光、月光、天空和距离雾。颜色与辐亮度使用线性 RGB。同一时刻，全图共用相同的日光颜色、强度和天空辐亮度，角色和相机的位置不影响这些值。
- `zones` 只控制循环环境音。按最终相机的 listener 到区域中心的 XZ 距离计算音量权重，半径单位为米。内圈权重为 1，外圈以外为 0，两圈之间用 smoothstep 过渡。每个区域可配置多个循环音源，`sounds: []` 表示无音源。
- `sphere_lights` 和 `effects` 使用 `anchor` 加世界空间 `offset`。`World` 和 `Spawn` 分别表示世界原点和出生点，音源还可使用 `Listener`。地图布局提供 `Hearth`、`Chimney` 和 `Tower`。可在 maps.yaml 的地图条目中添加与 `zones` 同级的 `anchors: {Waterfall: [5, 0, 0]}`，再用 `anchor: Waterfall` 引用该世界坐标。加载时解析名称，不能覆盖已有地标。
- `effects` 中的 `Furnace` 和 `Smoke` 可放置多次。[effects.yaml](../../runtime/client/presentation/effects.yaml) 中的 `furnace.scale` 决定炉火的三轴缩放，`smoke` 控制烟雾的数量、漂移、大小和透明度。

## 昼夜时间

`Environment` 消费[固定步长模拟](code-layout.md#固定步长模拟与线程交换)已经推进的游戏时间。默认 09:00 开始，跨午夜循环。
默认倍率 1× 对应现实 24 分钟一昼夜；调试面板同一行提供数值输入框和对数滑动条，
倍率范围 0.01～100，输入在 UI 入口校验并限制范围。面板显示当前小时和分钟。
`Game speed` 同时控制物理、角色、AI、水文和昼夜。展品、动画、云、粒子和动物使用相邻表现快照的游戏时间差，不再叠乘倍率。环境循环音按倍率改变播放速度和音高；音乐播放器、输入、相机和 UI 使用现实时间。打开菜单时世界继续推进。
时间和倍率不写入存档。读档时从 [gameplay.yaml](../../runtime/server/gameplay.yaml) 的 `world.initial_hour` 开始，`world.seconds_per_hour` 决定一个游戏小时的长度。初始倍率为 [simulation.yaml](../../runtime/server/simulation.yaml) 的 `world.time_scale`。

太阳在世界 +X 方向于 06:00 升起，12:00 位于头顶，18:00 在 -X 方向落下。
方向光沿此轨道连续旋转，强度按太阳高度角的正弦从零升至正午的 `daylight.intensity`，再降为零。
日落后同一个 Directional Light 沿相反方向提供月光，颜色和峰值强度取自地图的 `moonlight`，午夜最亮。两者都遵守 F10 的灯光模式选择。

`maps.yaml` 的 `wall_torches` 列出安装壁挂火把的建筑模型。火把按地基朝向固定在正门旁，建筑坍塌后隐藏。
黄昏点火，黎明熄灭。100 米内的火把显示火焰并提交 SphereLight，
每盏照明范围 16 米。熔炉独立常亮。
天空根据太阳高度混合 `sky.day`、`sky.twilight` 和 `sky.night`。当前不模拟季节或天气演变。

## DDGI 漫反射间接光

`scene::Scene::set_diffuse_gi()` 可选启用局部探针体积，传入世界中心和线性天空辐亮度；
默认关闭，因此独立材质测试和没有环境设置的场景仍可验证纯直接光。
主场景的探针体积以玩家脚底上方 6 米为中心。天空辐亮度正午取 `daylight.sky_radiance`，
随太阳高度降低而衰减，日落前后渐变到 `moonlight.sky_radiance`，F10 禁用方向光时为零。
主场景当前只启用天空和灯光的间接光，优先验证太阳直射、反弹与遮挡；材质自发光仍显示自身亮度，
默认不照亮周围。`DiffuseGi::emissive_lighting` 仅供显式启用自发光积分，已有 LED 专项测试保留。
天空背景使用[昼夜时间](#昼夜时间)中的颜色变化。

`Ddgi` 和 Shadow visibility 共用当前 frame slot 的 `RayQueryScene`。它只收录 `casts_shadow` 为真的 draw，
即使 mesh 在相机外也参与 ray query。DDGI 用这份 instance 列表建立 geometry 表，并从中选出 emitter。
instance custom index 始终是原始 draw index，跳过一个 draw 会在表中留下空位。shader 用该索引和 GPU 地址读取网格
索引、顶点色、法线与 UV，再使用同一份材质 heap 数据读取底色、金属度和自发光纹理。
命中点计算有遮挡的 Lambert 漫反射直接光；未命中采样天空。
自发光三角形使用下述显式积分，不再依靠球面射线偶然命中，也不在命中点重复计入自发光。
这是一次漫反射反弹，不递归采样探针；间接采样不包含法线贴图或镜面反射。
球形光在该采样阶段使用光心硬阴影，主直接光仍使用原有软阴影。

可以用 `./lc1_pbr_tests --ddgi` 在 GPU 上验证。用例分别关闭和恢复离屏 emitter 的投影资格，
检查 receiver 的间接光随它退出和重新加入 TLAS 而变化。另一个用例在 spatial shadow filter 之前读取
DDGI resolve，检查三角形边缘、背景和 packed normal 恰好为零的 receiver。

采用四级嵌套探针体积，每级 16×8×16 个探针；中心按该级间距对齐并分别滚动。

| 层级 | 间距 | 水平覆盖 | 垂直覆盖 | 每帧更新探针 | 完整轮换 |
|---|---:|---:|---:|---:|---:|
| 近级 | 4 米 | 60 米 | 28 米 | 64 | 32 帧 |
| 中级 | 16 米 | 240 米 | 112 米 | 32 | 64 帧 |
| 远级 | 64 米 | 960 米 | 448 米 | 16 | 128 帧 |
| 最远级 | 256 米 | 3840 米 | 1792 米 | 16 | 128 帧 |

每探针 64 条旋转 Fibonacci 球面射线，方向每帧在 CPU 生成一次，由所有层级共享。
稳定帧总计更新 128 个探针、8192 条主射线，命中点另需灯光遮挡射线。
首次更新所有层级的 8192 个探针，初始化开销单独测量，不等于稳定帧预算。
射线长度随该级间距变化（间距的 16 倍），避免远级仍只查询近处遮挡。

### 小型自发光与近场照明

参与 TLAS 的发光网格在帧槽内列出三角形，不把它们改成点光源。GPU 每帧先将各三角形
等分为四个子三角形，保存世界坐标和中心 UV 处的线性自发光颜色；随后复用预处理结果。
预处理同时保存原三角形的包围球；近场查询先剔除完全超出 8 米或位于接收面背后的三角形，
通过测试的三角形才执行四个子样本。这是保守剔除，不减少相关样本或改变光源亮度。
近场查询复用与现有四级 DDGI 覆盖对齐的空间分块候选缓存：每级 16×8×16 个单元，
每个 RGBA32Uint 像素保存 128 个发光子样本的候选位。GPU 保守筛选距单元包围盒八米内的
样本，包围盒包含射线原点偏移。查询选择包含接收点的最细一级，只遍历置位样本，保留原有
积分顺序与实时遮挡检查；四级之外仍完整查询，不因缓存覆盖而丢光。
每个帧槽只在覆盖原点、发光网格/变换或列表发生变化时重建；候选生成不按颜色过滤，材质
或纹理亮度变化仍从当帧预处理结果读取。移动遮挡物不影响空间候选，遮挡射线每次照常查询。
候选缓存不存最终亮度，因此能跨帧复用，也能用于 MSAA 边缘的独立表面查询。
这借鉴了 [Lumen 的共享计算与跨帧复用思路](https://www.unrealengine.com/tech-blog/unreal-engine-5-goes-all-in-on-dynamic-global-illumination-with-lumen)，
并不是 Lumen 的完整辐亮度缓存或重要性采样。生成后通过显式屏障供查询读取；资源由帧槽拥有。
每个子三角形以精确立体角乘中心方向余弦近似辐照度，并向中心发射遮挡射线。
采样点固定在几何上，几何、材质或遮挡改变时重新计算，不冻结旧画面；小 LED 不再因
每帧旋转的 64 条球面射线漏采而突然熄灭。镜像实例保留材质法线的朝向。

仅靠 4 米探针不能表达 LED 与接收面之间不足一格的空间，因此自发光积分分为近场与远场：
子三角形中心距接收点 4 米内由半分辨率表面查询直接计算，4～8 米用 smoothstep 将权重
逐渐交给探针；8 米以外由探针提供。两条路径使用互补权重，球面射线不再计入同一份发光能量。
表面查询在深度/法线边缘仍沿用几何拒绝，无法复用邻域时对当前表面直接查询。
距离权重分别在接收面和探针位置计算，远场仍有探针插值误差，不保证解析面积光精度。

这是有遮挡的面积光积分近似：每个子三角形只检查中心射线与纹理，部分遮挡边界或高频发光
纹理仍会受四点采样精度限制。源三角形数量增加时，射线、近场查询和初始化开销相应增加；
没有发光面的场景不执行这些积分。每帧预处理、射线图片与发光索引表由帧槽拥有；稳定阶段
射线图片只保留该帧更新批次需要的高度，首次初始化使用完整探针数。

每个探针以 6×6 八面体方向纹理保存辐照度和距离一、二阶矩，外加一圈镜像边界用于双线性采样。
四级打包进两组 512×1024 RGBA32F 历史附件，由 `Ddgi` 跨帧拥有；每个帧槽有独立射线附件、geometry 表与 UBO。
更新与采样在同一队列显式排序，不因窗口 resize 重建固定尺寸探针图。

半分辨率通道复用阴影表面的位置和几何法线，读取邻近 8 个探针，结合三线性、法线朝向和距离矩可见度权重。
主材质按位置和法线边界重建间接光，再乘底色与非金属比例；没有有效邻近样本的细小边缘直接查询探针。
间接光方向使用几何法线，法线贴图仍影响原有直接光。半分辨率结果由帧槽拥有，resize 时只需等待该槽 fence。
超过四分之一射线命中背面的探针视为位于几何内部，不参与照明；尚未实现探针重定位。
按近到远顺序选择覆盖当前位置的层级，边缘一格使用 smoothstep 平滑过渡到下一层，不叠加重复能量。
每级按自己的间距滚动，只复用该层中世界位置相同的历史；新区域在分帧填充前可使用更远一级。
探针 alpha 区分未初始化（-1）、位于几何内部（0）和有效（1）：已分类的暗区不因没有有效探针而改用远级照明。
可见探针的合计权重接近零时，从接收点沿法线偏向上方查询一次天空可见性，按可见性混入半球天光，室内遮挡仍由 TLAS 判定。
最外层边缘渐变到无探针时的半球天光近似，体积外没有局部遮挡和反弹信息。
历史保留权重为 0.5，快速昼夜、移动光源和遮挡变化仍有延迟；薄墙、小房间、稀疏探针及
体积外区域仍有限制，不能当作无漏光或全大陆 GI。没有探针重定位或自适应更新。

资源准备位于材质上传和 TLAS 准备之后、HDR 光照之前；契约见 [渲染图](render-graph.md)。
`lc1_pbr_tests` 在实际 GPU 上检查天空能量、双帧槽、滚动、自发光/太阳反弹、遮挡及关闭/重新启用，
还检查原 30 米边界至 800 米处的受光、各层边界及跨层滚动，输出 DDGI 开关和零天空的场景对照，并用 GPU timestamp 分别记录初始化与稳定帧耗时。
运行命令见上文。编译、验证层、GPU 数值和实窗观感分别验收，未测量时不承诺毫秒预算。

## 透明水面

HDR 先绘制不透明几何，再用 `water.slang` 绘制双面水面。水面直接输出反射和透射合成的线性颜色，
启用深度测试和深度写入，让同一视线上的多层水面由最近一层决定。相机在水面以上时，普通材质只在湿岸效果开启时查询水场。

MSAA 下，水深、岸边权重、位置、法线和颜色均在覆盖的 sample 处插值，避免在细小三角形外推得到负水深。
水面用波纹扰动后的法线计算反射和折射方向。空气和水的折射率分别取 1 和 1.333。
Schlick Fresnel 决定反射占比，从水下观察时超过临界角会全反射。水下光程按 RGB 分别衰减，
红光衰减最快。相机在水面上方时使用折射命中距离，未命中时按水柱深度和折射方向估计。
相机在水下时，CPU 每帧按相机 XZ 查询包含相机高度的水柱，排除干岸和其他洞穴层。
直接命中不透明物体的视线按相机到物体的距离计算水体吸收和散射。若中途穿过水面，
水面 pass 覆盖原像素并只计算相机到界面的水下光程，避免重复衰减。
水下相机直接看到的湖底与水上折射命中共用砂石材质，直接可见的地表按当地水柱底部判定。急流沿坡向下时，按下坡流速和浪峰估算表层 40 cm 内的气泡散射，仅影响透射光。最后再叠加水面白沫。

水下折射命中带地表遮罩的地形时，按入水处水深和命中坡度混入砂石、泥沙和世界坐标固定的卵石纹理。
陡壁和薄层积水保留原材质。该效果只改变光学射线的着色，不改变地形采样或碰撞。
直射光的 GGX 高光在水面单独合成，不随湖底光程衰减。空气中的倒影射线未命中时与天空共用天顶到地平线的颜色渐变。

水面和 DDGI 在 `scene_trace.slang` 中共用 TLAS、三角形和材质查询。水面自身不在 TLAS 中，
反射和折射射线从零距离开始查询，避免跳过紧贴水面的岸坡。每条场景射线最多追踪 1024 m，
未命中时使用场景天空色。体积云、粒子、世界文字以及排除在 TLAS 外的物体不出现在倒影里。

只有水面需要 ray query 时，Renderer 在 view space 合并视锥内水面页的 AABB，向各方向扩展一条射线的长度，
每多一次界面穿越再预留 10 m，覆盖搜索距离和起点偏移。仅排除包围盒完全在范围外的 caster，
保留可能被反射或折射射线命中的屏外物体。水面页缺少边界、启用阴影或场景使用 DDGI 时保留完整的 caster 集合。

### 水体效果与调整入口

在 **Graphics → Water** 调整后选择 **Apply & save**。这些设置只影响显示，水量、流速和天气照常推进。
河床和泉眼流量由[地图参数](map/README.md)指定。旧画质文件未设置水面选项时使用默认值。

| 设置 | 实现与限制 |
|---|---|
| Water interfaces | 1–3 次界面。首次查询反射和折射，后续在不透明命中之前从 0.2 m 步长开始自适应搜索，最多 14 步、9.6 m，离开湿区即停止。再次穿越水位时按 Fresnel 分配能量，继续追踪较强的分支，另一支只查询一次场景。薄水层或很远的界面可能漏过。 |
| Scattering samples / Scattering | 在水下光路前 12 m 内取 0–8 个中点，积分第一盏方向光的单次散射。启用阴影时在采样点查询遮挡，0 个采样关闭散射。 |
| Absorption | 按比例缩放 Beer–Lambert 吸收系数。吸收只衰减透射光，不额外混入固定水色。 |
| Ripples | 控制多尺度波纹幅度。[水面细节](../../shaders/modules/water_detail.slang)按世界坐标生成缓慢起伏的长波，长波使细纹弯曲。模拟风斑在水面上缓慢移动，局部流速来自 `Hydrology`，决定细纹漂移的方向和速度。远处随像素覆盖范围增大依次淡出细纹、短波和长波。波纹只扰动法线，不改变水位或流量。 |
| Foam | 控制浅滩、急流白沫和急流中的气泡散射。陡坡用高度和水平坐标驱动下落波纹，按屏幕像素覆盖的世界距离滤掉远处的细波。岸线角点按邻列干湿分布调整形状。 |
| Caustics | 水上折射命中和水下直接可见的地表共用波纹时钟，按相邻太阳光线折射后落点的面积变化估算汇聚程度。随水深增加滤去短波，在 5.5 m 处淡出。 |
| Wet banks | 岸边地形变暗、粗糙度下降。退水后旧水线在 24 秒模拟时间内干燥，湿痕不写入存档。 |
| Spray mist | 瀑布下泄水量与水头差达到阈值时，在下游落点生成沿抛物线散开的水滴和逐渐膨胀、漂移、消散的水雾。使用局部风向近似。 |

用 `lc1_terrain_gpu_tests --water` 检查浅水透光、深水衰减、洞内分层、升降、倒影、折射、全反射、二次界面和焦散。
`terrain.spring_source` 检查水流速度、补给和封泉后的湿痕。

## 地表细节

`ContinentView` 生成三张 512² 无缝贴图。每四米的基础纹理包含土块、细颗粒和成簇的碎石。
碎石轮廓同时写入底色、粗糙度和高度场，法线由高度场的中心差分得到。
MR 的 R 和 A 通道保存两种尺度的噪声。HDR 和 DDGI 在世界坐标中斜向采样这些通道，
扰动细节贴图坐标，并按植被色差和坡度调整干湿色调。湿土的粗糙度低于干土。

`GroundPaint` 将草地和泥土的覆盖率写入 `UV.y`，土路、岩石、积雪和铺装边缘按底色相同的权重过渡。
挖填处按露出的地层材质更新覆盖率。HDR 在干草地和干土上减弱直接光的 specular，保留 diffuse 和原有 roughness。
泥土的干湿噪声与 roughness 共用，草地不受泥土湿斑影响。开启 Wet banks 时，岸边和退水湿痕按湿润程度恢复反光。
完全湿润的地面和水下可见的河床保留完整的 specular。

`Stone` 铺装有独立的程序材质。地形用 `UV.x` 传递[石板覆盖率](world-map.md#road-与-groundpatch)，
HDR、DDGI 和水面反射按世界坐标 XZ 生成同一套错缝石板。石板只复用 MR 的两路噪声来表现颗粒和边缘磨损，
底色、接缝和倒角斜率由 [stone_paving](../../shaders/modules/triplanar.slang) 生成。HDR 按像素覆盖范围过滤窄缝和倒角。
干石板使用高 roughness，泥地的干湿噪声不降低它。开启 Wet banks 时，只有 `WaterField` 中的水线和退水湿痕
会降低石板的 roughness，湿痕消退后恢复。用 `lc1_terrain_gpu_tests --water` 检查干石板、退水和干燥过程。

地形材质通过 `MaterialInfo::triplanar_scale` 指定每米重复次数，零值沿用 mesh UV。
HDR 和 DDGI 按平滑法线各分量的四次方归一化后混合三个世界坐标投影，避免坑沿相邻三角形切换投影时出现色块。
HDR 将各投影的法线贴图斜率混合并投影到切平面。
地形轮廓附近，插值法线或 normal map 可能越过视线切平面。对已经通过背面剔除的地形三角形，HDR 使用世界位置的屏幕导数恢复面法线，掠射时从扰动法线平滑过渡到面法线。朝光判断仍用 visibility pass 对应的未扰动法线，避免照亮背光面。用 `lc1_pbr_tests --materials` 检查两种法线越界情形，用 `lc1_terrain_gpu_tests --benchmark` 的 `crest` 和 `snow-ribs` 机位检查山脊和岩壁。
三维表面的顶点法线通过边两端 Density Field 的中心差分插值得到，跨 Brick 读取邻点。导入模型的 MikkTSpace 规则不变。
路沿过渡与噪声规则见[世界地图](world-map.md)。原有棋盘明暗替换为世界坐标连续色差；建筑使用独立的原始材质，不接收地表贴图。
这些细节不增加几何起伏，不改变碰撞；DDGI 继续使用几何法线计算间接光。

## 体积火焰

`ParticleSystem` 汇集角色、建筑和地图的 [Fire](../../liblc1/include/lc1/scene/fire.hpp)，
每帧通过 `Scene::set_fires` 一次提交所有火源和累计游戏时间。火焰和火星不写入深度，不进入 TLAS，
也不改变世界模拟或存档。环境照明和反弹来自显式光源。

每个 `Renderer` 在首个火源进入视野时创建一份 GPU 流场，直到重置渲染历史或销毁 Renderer 才释放。
四类火源共用局部空间的速度、热量和火星轨迹。每个火源按自身位置、朝向、缩放和拖尾变换射线，
按稳定的相位扰动细节。剔除视锥外和投影宽高均不足一个像素的火源，没有剩余火源时跳过两个 pass。

[fire-flow.slang](../../shaders/fire-flow.slang) 按游戏时间以 60 Hz 更新流场。热量在木柴表面产生，
随速度平流和冷却。浮力、侧风、涡量约束和压力投影共同决定气流，火星随气流运动。
同一时刻重复绘制不会推进模拟。长帧、加速或重新进入视野时，每帧最多推进三步，丢弃多余积压。

[fire.slang](../../shaders/fire.slang) 只在火源投影范围内做 ray marching。射线在最近场景深度处终止，
沿途累计辐亮度和透射率。火星根据投影速度拉伸，使用同一份场景深度判断遮挡。
随相对距离增加，逐步增大步长、减少高频扰动，远处省略火星。
距离雾衰减火焰和火星的可见度。合成在 MSAA resolve 和可选的 Cloud composite 之后、Bloom 之前执行，详见 [RenderGraph](render-graph.md#当前通道)。

在 Release 构建目录运行 `./lc1_pbr_tests --campfire` 验证 1×/4× MSAA 下的遮挡、暂停、跨帧槽显示和移除。
`LC1_FIRE_BENCHMARK=1 LC1_VALIDATION=0 ./lc1_pbr_tests --campfire` 用相同的场景和机位对比推进与冻结时的 GPU 耗时，
覆盖视锥外、单堆和多堆篝火、手持火把、12 支壁挂火把及炉火。测试排除木柴模型、场景光照变化和窗口呈现。

## 篝火

[玩家建造的篝火](construction.md#显示与验证)完工后，观察者 100 米内的火堆提交暖色 `SphereLight`、
位置和朝向。木柴与热源共用 [fire_logs](../../liblc1/include/lc1/scene/fire.hpp) 定义的局部坐标。
石块和木柴参与普通 PBR 绘制，木柴裂隙通过 emissive map 发光。

## 火把

手持和壁挂火把使用 `effects.yaml` 的 `torch.tip` 和 `torch.scale`，从共享流场上部取样，
火焰根部收拢到燃烧头。每支火把按角色或建筑 ID 确定局部朝向和闪烁相位。
点燃后首次推进游戏时间时出现火焰。手持火把跟随手部挂点，木柄保持竖直。
`TorchEmitter` 根据燃烧头的水平速度平滑调整拖尾，暂停时保持，卸下或死亡时清除。
壁挂火把按[昼夜时间](#昼夜时间)同步调节火焰和照明强度。

手电筒与手持火把共用角色的 SceneLight。两类火把均使用暖色 SphereLight，半径 0.08 米，
每个接收像素每帧最多两条阴影射线。亮度由连续正弦叠加轻微调制，
手持和壁挂分别使用 `torch.light.intensity` 和 `torch.light.wall_intensity`。
F10 的 All / Sphere 模式启用照明，Emission Only 仍显示火焰自身。

## 炉火

地图的 `Furnace` 常亮，从共享流场较宽的下层取样。村庄炉火与暖色 SphereLight 共用 `Hearth` 地标，
火焰与灯光的位置偏移在 `maps.yaml` 中分别指定。烟囱的 `Smoke` 独立提交。

## 透明粒子

烟雾、水花和降水等使用 `scene::Particle`，在入口校验尺寸、颜色、透明度和有限数值。帧注册复制粒子列表。
Renderer 在同一 HDR 渲染实例的不透明物体和世界文字之后，按相机空间深度从后到前绘制面向相机的六顶点贴片。
排序前按贴片的完整宽高在裁剪空间保守剔除屏幕外粒子，为旋转和越过屏幕边缘的贴片保留余量。
排序后的粒子按每项 48 字节直接写入帧槽独立、按需增长的映射缓冲。一次实例绘制生成所有贴片，
相机矩阵与基向量每帧只计算和推送一次。缓冲仅在该槽 fence 完成后覆盖或扩容。
程序 shader 生成软边，使用直线 alpha 混合，开启深度测试但关闭深度写入。
粒子不参与阴影、TLAS 或 DDGI，不受展品暂停开关影响。

## Bloom

OutputSettings::bloom_strength 默认为零，独立材质测试和工具不改变输出；主场景启用 0.12。
HDR resolve 后以半分辨率提取高亮，线性 HDR 1 附近使用软阈值，再进行横向、纵向 Gaussian 模糊。
两张 RGBA16F 图片由 [SceneAttachments](render-graph.md#逻辑资源与同步) 持有，heap 索引仍按帧槽独立分配。每阶段显式同步写入与读取。
Bloom 在色调映射前加回颜色，不修改原始 HDR 图，不影响 UI；关闭时跳过通道和图片分配。
采样使用 clamp-to-edge 和线性过滤，奇数尺寸及 1×1 输出均支持。它是屏幕空间光晕，不替代照明或体积散射。

GPU 专项：`./lc1_pbr_tests --particles` 检查透明混合、顺序、遮挡、1×/4× MSAA、双帧槽和 Bloom resize；
`./lc1_pbr_tests --torch` 同时验证火把装配，输出 `artifacts/torch.ppm`。实机结果需与编译、CPU 测试分开记录。
