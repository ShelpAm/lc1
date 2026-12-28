# 体积云

层式体积云：天空由可平铺的三维形态、独立细节噪声和一个水平高度区间定义，逐像素沿视线积分
密度、消光与散射，再在色调映射之前合成进 HDR 画面。云层不是实体、不进入 ECS、不参与
物理或存档；渲染模块只读取相机、方向光和场景深度。

支持从云底下方、云层内部和云顶上方观察。云隙仍可透视远景。暂不支持云体独立管理、
降雨/雷暴、地面云影或天气模拟。

## 模块与资源

| 组件 | 位置 | 职责 |
|---|---|---|
| `CloudSettings` | `liblc1/include/lc1/vk/render/volumetric-clouds.hpp` | 高度、覆盖率、密度、风、光学与步进参数 |
| `make_cloud_shape_noise()` | `src/cloud-noise.cpp` | 生成可平铺的 Perlin-Worley R8 体数据，纯 CPU、确定性 |
| `VolumetricCloudRenderer` | `liblc1/src/vk/render/volumetric-clouds.cpp` | 持有形态、细节体纹理与两个 shader，注册并录制两个 pass |
| `shaders/cloud-march.slang` | 两个 pass 共用的积分 | 密度、视线和日光步进、MSAA 最近深度 |
| `shaders/clouds.slang` | 生成云层图 | 输出 `float4(辐亮度, 透射率)` |
| `shaders/clouds-composite.slang` | 合成 | 输出 `cloud.rgb + cloud.a * scene.rgb` |

两张噪声体纹理属于 `VolumetricCloudRenderer`。步进图按帧槽分配，合成图与场景深度遵守 [SceneAttachments 的复用规则](render-graph.md#逻辑资源与同步)。

| 资源 | 格式 | 用途 |
|---|---|---|
| `shape_noise_` | `R8_UNORM` 128³ | 云层形态与覆盖阈值，重复寻址采样 |
| `detail_noise_` | `RG8_UNORM` 64³ | 独立 Worley 的中频翻卷与高频侵蚀；增加 512 KiB 体素数据 |
| `FrameResources::cloud_image` | `RGBA16F` | 视线步进结果：rgb 累积辐亮度，a 累积透射率 |
| `SceneAttachments::hdr_cloud` | `RGBA16F` | 合成后的 HDR，Bloom 与色调映射读它 |
| `FrameResources::cloud_buffer` | UBO | 每帧云参数，布局与 `CloudData` 一一对应 |
| 场景深度 | 现有深度附件 | 限制积分终点 |

`GpuImage` 新增三维构造，`extent()` 仍按二维返回，`extent_3d()` 保留深度；二维 mipmap
生成拒绝多层体数据，而不是把深度当高度展平。

Depth attachment 带 `SAMPLED_BIT`。两个 Cloud pass 都声明读取 `scene.depth`，由 RenderGraph
保留它并准备 fragment sampling。关闭 Cloud 后，是否保留 depth 取决于本帧的其他 reader。[RenderGraph](render-graph.md)

## 密度场

两张噪声体在首次启用云层时一次性生成并上传，Debug 构型下有可见的启动开销；
之后常驻显存，不会逐帧重算。生成算法是确定性的整数哈希，因此同一尺寸每次得到相同字节；测试据此校验。

`sample_cloud_density` 是视线步进和光照步进共用的密度定义。以下省略天气场的坐标变换。

```text
p        = worldPosition - windVelocity * time
h        = (worldPosition.y - CloudBottom) / (CloudTop - CloudBottom)
profile  = smoothstep(0, 0.3, h) * (1 - smoothstep(0.55, 1, h))
q        = p / NoiseScale * (1, 2, 1)
weather  = ShapeNoise.Sample(WeatherUV(q.xz), 0.37) - 0.5
q.xz     = Warp(q.xz, weather)
mass     = ShapeNoise.Sample(q) + weather * 0.88
apron    = 0.085 * smoothstep(-0.04, 0.14, weather) * (1 - smoothstep(0.36, 0.7, h))
u        = q * DetailScale + 偏移 + (mass - 0.5) * (0.7, -0.5, 0.6)
fields   = DetailNoise.Sample(u)
billow   = lerp(0.5, smoothstep(0.2, 0.8, fields.r), BillowWeight)
detail   = lerp(0.5, fields.g, DetailWeight)
mass     = saturate(mass + (billow - 0.5) * 0.095 + (detail - 0.5) * 0.12)
coverage = max(Coverage, 0.001)
remapped = saturate((saturate(mass + apron) * profile - (1 - coverage)) / coverage)
erosion  = DetailStrength * (1 - detail) * 0.25
bodies   = smoothstep(0, 0.68, saturate((remapped - erosion) / (1 - erosion)))
density  = bodies * Density
```

形态体决定大云团的位置；独立细节体的 R 通道保存 2 格周期 Worley，G 通道保存 8、16 格
周期 Worley 按 0.75、0.25 权重合成的结果，亮值靠近胞元中心。一次 RG 采样同时获得
中频翻卷与高频侵蚀：前者扰动云团形态，后者切掉胞元间的薄边缘。每次密度求值最多三次
三线性采样。形态体另按倾斜的低频坐标采样一次，用于控制成片云带的位置、形变和云团间的薄层。细节坐标受低频形态场扰动，避免形成整齐、等大的小泡。
当高度包络本身就不超过覆盖阈值时，密度必为零，可以跳过所有纹理读取。读取天气和形态后，
如果两个细节通道都取最大值仍无法越过阈值，就跳过细节采样。这两个判断保留原有采样位置与步数。
视线与太阳射线共用密度定义，并按各自积分步长估计采样足迹：中频/高频超过可解析范围时，
`BillowWeight` / `DetailWeight` 平滑减小到零，噪声回到均值 0.5，减少远处的颗粒走样。
这属于振幅滤波近似，不是完整的体纹理 mip 预滤波。

- 世界坐标采样，不是相机相对坐标：相机移动不会带动云层，云层形态只由世界位置与时间决定。
  采样距离受最大追踪距离限制，float 精度足够。
- 覆盖率移动阈值而不是缩放任一常数，因此 0 附近密度必为零、1 时保留噪声原始形态。
- 高度包络先作用于形态场，再做覆盖率阈值：弱云团在更高处才形成密度，强云团向下鼓出，
  云底不再只是所有云团共享的一张水平渐变面。垂直形态频率为水平的两倍，让云团在层内有起伏。
- 细节通过减法和重映射切掉低密度边缘，再做 `smoothstep`，而不是仅乘系数变暗；
  `DetailStrength` 越大，薄边缘越容易消失，厚实内部保留。
- 风把采样位置按 `windVelocity * time` 平移，时间来自场景 `Sky::elapsed_seconds` 的游戏秒数，
  与帧率无关。高度包络仍使用世界高度，与视线和光照求交的固定云层范围一致；
  垂直风只平移层内噪声，不会把整层密度移出求交范围。
- 两张体数据都在首次启用时由 CPU 确定性生成并上传，之后常驻；没有逐帧噪声生成。
  天气分布图尚未实现。

## 视线步进

1. 由像素构造 NDC，使用 inverse projection 和相机旋转的转置还原相机相对向量。用 near plane 上的向量确定射线方向，步进时再加相机位置。这样远距离俯视时，改变 far plane 不会因大数相减带动云层。
2. 场景深度取当前像素所有 MSAA samples 的最近值。清除值（1.0）表示没有几何体，用最大追踪距离截断。
   高空半分辨率路径在合成时按场景深度确定每个像素的积分终点。
3. 求交云底与云顶两个高度平面，得到进入/离开距离；`|dir.y|` 小于 1e-6 时按水平射线处理，云层内从相机位置开始积分，层外跳过。
4. 有效追踪距离 `D = max(max_trace_distance, 4 × (相机高度 − 云顶高度))`。高空俯视时，俯角至少 30° 的射线在渐隐开始前就能抵达云顶。云层下方和内部沿用配置值。积分从入云处开始，到 `min(层离开距离, 场景距离, D)` 结束，空程不消耗采样步数。
5. 固定 `ViewSteps` 步，分段边界在均匀分布和三次分布之间插值。相机在云内且射线较长时优先采样近处，短射线或远处云层趋于均匀采样。消光和细节过滤均使用每段实际长度。短步长从段中点采样，随步长增加逐渐采用固定的
   分层采样偏移，打散相邻射线同步采样产生的等高线条带；偏移不随帧变化。
6. 采样距离接近 `D` 时按 0.5～1.0 区间渐变到零，避免云层在远距离被切成
   平面；超出追踪距离的视线直接回到“无云”。

透射率按 Beer-Lambert 逐段累加：

```text
segment     = exp(-Extinction * density * stepLength)
radiance   += viewT * (1 - segment) * source
viewT      *= segment            # 低于 0.005 时提前结束
```

密度为零的采样点跳过光照计算；`viewT` 足够低时终止积分。

## 光照

每个有密度的采样点沿太阳方向做短距离光照步进，采到云顶或 `LightMarchDistance` 为止：

```text
source = ScatteringAlbedo * (sunRadiance * (single + multiple) + ambientRadiance)
single = exp(-Extinction * opticalDepth) * HenyeyGreenstein(cos(视向, 日光), Anisotropy)
```

太阳射线在完整可追踪路径上使用二次分层：靠近着色点的间隔小，越远的间隔越大，
每段按真实长度累计光学深度。默认追踪上限为 420 m，约为云层厚度的三倍。低太阳高度或更厚的云层仍可能被该上限截断。

单散射相函数混合 90% 配置的 HG 前向瓣与 10% 的 HG(-0.2) 后向瓣，避免只剩一个强烈
朝向太阳的亮点。`multiple` 为两段经验多散射近似：消光倍率为 0.2、0.04，初始能量为 0.5，
下一段乘以 `0.5 * ScatteringAlbedo`，最后按 `1/pi` 归一化。较低消光近似光在云内重新分布后
仍可照亮内部，同时保留太阳方向光学深度带来的遮挡层次；它不是能量守恒的完整多次散射求解。

太阳取场景中最亮的**方向光**（`Light.type == 0`），方向取传播方向的反向；没有方向光时
太阳辐射为零。直射项再乘 `RadianceScale`：单次散射加两段多散射仍低估真实云散射的能量，
而场景的光度学光强远低于它的绘制天空，`1.0` 会让云比它所在的背景更暗；这个系数就是常规的
云亮度控制。

环境项取 `AmbientScale * 场景天空颜色 * lerp(0.45, 1, h)`，其中 h 是归一化世界高度。
这是上部接收更多天空光、底部更少的近似，没有额外追踪天空方向。天空颜色与渲染器清除用的背景是同一个值
（`scene::Scene::set_sky()`，主场景按太阳高度在昼间蓝/暖色/夜间黑之间插值），所以云和背景
永远同步变化，不会出现“背景换色而云没换”的不协调。没有设置天空的场景使用默认日间蓝。

所有计算在线性 HDR 空间完成；`CloudResult.a` 是透射率而不是不透明度。

## 合成与顺序

```
场景不透明几何 + 深度
  → HDR 光照（hdr.color、scene.depth）
  → Cloud ray marching（cloud.result）
  → Cloud composite（hdr.cloud）
  → Fire volume（可选，原地混合）
  → Bloom（可选）
  → Tone mapping
```

合成 pass 以场景分辨率读取 `hdr.color` 和深度，为未被几何覆盖的像素计算天空与太阳，
再将 `radiance + transmittance * background` 写入 `hdr.cloud`。
可见的[体积火焰](lighting.md#体积火焰)叠加在天空合成结果上，Bloom 和 Tone mapping 共用最终的 HDR 图。

当相机到云顶的垂直距离至少等于云层厚度，且相机在云顶上方时，普通视图的 `cloud.result` 宽高各减半并向上取整。
步进 pass 积分完整云层，避免把某个地形像素的深度带到相邻射线。
双线性插值时，一个云层 texel 最多影响 4×4 个场景像素。若这些像素的射线都在到达云底前遇到几何，
就跳过该 texel 的积分。合成 pass 逐像素处理遮挡。

- 云底以下的地面和天空使用双线性插值后的辐亮度与透射率，采样位置限制在边缘 texel 中心以内。
- 云顶以上的几何直接显示原场景颜色。
- 云层内部的几何使用原始像素的射线和深度，重新积分到表面为止。

其余视角和所有调试视图都以场景分辨率步进，直接按像素读取 `cloud.result`。
两种路径都沿用当前 GraphicsSettings 的视线与光照步数。

`CloudSettings::enabled` 默认为 false：引擎不为关闭云层的场景生成形态体、中间图和 pass。
游戏在 `GameSession` 构造时显式启用，GPU 测试与工具保持单张 HDR 图。

## 参数

| 参数 | 默认值 | 说明 |
|---|---:|---|
| `enabled` | false | 是否注册云层 pass |
| `bottom` / `top` | 1200 / 1340 m | 云层高度区间 |
| `coverage` | 0.45 | 覆盖率，必须 > 0 |
| `density` | 1.0 | 密度倍率 |
| `noise_scale` | 980 m | 云团特征尺度（形态噪声瓦片的世界大小） |
| `detail_scale` / `detail_strength` | 6 / 0.35 | 细节采样倍率与边缘侵蚀强度 |
| `wind_velocity` | (5, 0, 2) m/s | 云层移动速度 |
| `extinction` | 0.08 /m | 单位密度消光 |
| `scattering_albedo` | 0.9 | 散射反照率 |
| `anisotropy` | 0.55 | Henyey-Greenstein 各向异性 |
| `view_steps` / `light_steps` | 48 / 6 | 视线与太阳方向采样数 |
| `light_march_distance` | 420 m | 太阳方向累计追踪距离上限 |
| `max_trace_distance` | 16 km | 基础追踪距离，高空按相机到云顶的高度差扩展 |
| `ambient_scale` | 0.45 | 环境光占场景天空颜色的比例 |
| `radiance_scale` | 4.0 | 太阳直射项增益（1.0 为与场景灯光一致） |
| `debug` | Off | 关闭 / 密度 / 太阳透射率 / 视线透射率 / 步数 |

参数在 `Renderer::add_passes` 注册时校验一次：区间必须有厚度、覆盖率必须大于零、步数必须
在 1 以上，非法值以 `lc1::Error` 报错而不是除以零或死循环。游戏调试面板直接编辑同一份
`CloudSettings`，并把编辑结果夹到合法范围，尤其是保证 `top > bottom`。

调试视图输出到 `cloud.result` 并令 alpha 为 0，因此合成后看到的就是调试值本身：密度视图
显示该射线**最大**密度（层底首个命中永远接近零，没有诊断价值），太阳透射率与视线透射率
为灰度，步数视图显示实际步进数与总步数之比。

## 性能

GPU 测试使用固定地面视点、1244×1516、无风场景，在三十对预热帧后交错测量十五对无云/有云帧，
报告整帧 GPU 时间的中位数及有云范围。计时循环不读回图像，避免 CPU 逐像素检查之间的空闲期
影响显卡频率；截图和数值检查仍单独读回。Debug shader 为 `-O0` 且验证开启，结果不能当作
Release 性能预算。每个有密度的视线点按 `light_steps` 沿太阳方向采样，
更长的光照路径不增加步数，实际成本仍取决于云覆盖、提前终止和 GPU 状态。

后续阶段与已知限制：

- 固定步数在接近地平线的长路径上仍有走样与斑驳；当前的采样偏移和细节振幅滤波只能缓解，
  自适应步进与时间重投影尚未实现。
- 只做单次散射加近似多散射，不含完整多次散射能量守恒。
- 地面云影、天气分布图。

## 验证

```sh
ctest --test-dir build/linux-x86_64/Debug --output-on-failure --no-tests=error
cmake --build --preset linux-x86_64-debug --target lc1_cloud_tests -j 4
cd build/linux-x86_64/Debug && . ./generators/conanrun.sh && ./lc1_cloud_tests
```

`lc1_cloud_noise_tests`（CPU）校验形态体的尺寸、确定性、直方图、范围与**环绕连续性**，并校验独立细节体的确定性、对比度和三个轴的接缝：
最后一个体素到第一个体素的落差必须与体数据内部相邻体素同量级，否则重复寻址会露出网格。

`lc1_cloud_tests`（GPU）在 1× 与 4× MSAA 下校验：云层改变天空像素、地面像素因深度限制
保持不变、覆盖率增大时光学厚度上升、零密度不改变前景几何、各调试视图有内容、
关闭 pass 后恢复无云画面，以及非法参数在注册期被拒绝。测试另外输出
`artifacts/clouds.ppm`、`artifacts/clouds-clear.ppm`、`artifacts/clouds-density.ppm` 供人工查看。
高空用例检查 6 km 俯视仍有云和空隙，在奇数尺寸下比较云底以下、云层内部和云顶以上的地面遮挡，
并确认山峰轮廓外的云层保持不变。
完整场景性能对照使用 [Release benchmark](../../BUILD.zh-cn.md) 的 `--view aerial`。
另有固定无风、960×540 的 `artifacts/clouds-ground.ppm` 与 `artifacts/clouds-underside.ppm`，
分别从地面和云下仰视，检查底部轮廓；`artifacts/clouds-sunlit.ppm` 从反方向观察受光面。
这些画面使用与游戏相同的曝光 2，并给 UNORM 输出显式编码 sRGB；HDR 数值检查不受影响。
GPU 测试同时要求细节侵蚀能把薄边缘切成空隙、长太阳路径能包含更多云内遮挡，
以及没有太阳和天空光时多散射不能凭空发光。

编译、CPU 测试、GPU 数值与实窗观感分别验收；本地结果不构成远端 CI 或性能预算的保证。

## 可见太阳

体积云通路同时绘制角直径 0.53° 的太阳圆盘，与云照明使用同一方向光，随主场景日照时间移动。
圆盘仅出现在没有几何覆盖的天空像素，按云层累计透射率衰减，在地平线下或无日光时消失；
边缘使用角距离的屏幕导数抗锯齿；本体的线性 HDR 辐亮度为方向光辐亮度的 800 倍。
本体周围叠加紧凑亮晕与更宽的柔和散射尾部，以角距离定义，随视场角保持稳定；约 8° 到 14° 之间
淡出。太阳高度越低，用近似光程增加蓝光吸收，圆盘与亮晕一起转暖。这是太阳附近的艺术化散射近似，
并非完整的大气散射解算。圆盘和亮晕共用几何遮挡与云层透射率，随后参与 Bloom 和色调映射。
白天启用距离雾时，靠近地平线的天空颜色平滑过渡到远景雾色。
天空合成读取同一组相机／太阳参数，背景从天顶偏蓝过渡到地平线亮雾；低太阳高度在向阳地平线
加入暖色散射。只替换没有几何覆盖的背景，再计算 `云辐亮度 + 云透射率 × 天空`，保留遮挡关系。
共享的 uniform 定义与逐列坐标重建放在 `shaders/cloud-data.slang`，避免云步进和天空合成各自维护布局。
云诊断视图保留原背景，不绘制圆盘或天空过渡；关闭体积云通路也会关闭这层天空效果。

`artifacts/solar-day-clear.ppm`、`solar-day-clouds.ppm` 与 `solar-sunset.ppm` 使用正常 55° 视场角、
960×540、曝光 2、Bloom 0.12 与 sRGB 输出，供检查正常视角的太阳／天空关系。
GPU 数值检查额外覆盖圆盘外的亮晕与没有方向光时不产生太阳。

Cloud view/light step budgets for the game are applied through GraphicsSettings. The Cloud debug
panel retains weather/shape and debug-view controls. Presets do not replace authored cloud density,
coverage or lighting. See [Graphics settings](render-graph.md#graphics-settings).
