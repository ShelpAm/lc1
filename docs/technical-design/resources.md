# 资源加载与借用生命周期

当前游戏表现对象直接构造并持有资源，其成员 `ModelResources` 按资源定义和纹理路径缓存资源；见[模块依赖图](module-dependencies.md)。音频资源由 WorldPresentation 内的 AudioPresentation 持有，Soundscape 只描述逻辑声音；生命周期见[代码边界](code-layout.md#本地会话的职责)。
本页规定资源接口的所有权与卸载约束，应用成员顺序见[代码边界](code-layout.md#生命周期与资源)。

- `ContinentView` 在加载时准备首批地形。后续 streaming 由 worker 生成 geometry、分配 Buffer 并用独立 command pool 录制 copy。
  只有渲染线程向 graphics queue 提交。提交后即可替换 Scene 实例，同一队列上的 copy barrier 保证后续绘制能读到新数据。
  每次最多一批上传在途。旧地面、建筑、植被、staging 和 command pool 保留到该批 fence 完成，帧内只轮询，析构时等待未完成的上传和后台任务。
  固定实例由 WorldPresentation 注册。动态地形和建筑由 ContinentView 在同一个 Scene 内增删，切换时借用的 GPU 资产随上传批次退役。见[地形区块](continent.md#地形区块)。
- `ModelResources` 进场时只同步准备当前玩家的角色模型和共用的临时模型。其他角色由 [CharacterPresentation](#持久渲染场景) 根据距离请求。场景物品和地形仍按各自的规则装配。
  每批选择距离最近的至多四种未加载资产，同一 `ModelAssetConfig` 合并请求。没有路径的程序模型还需匹配原始体型。
  Worker 持有配置和体型副本，借用 Device 和已就绪的纹理，读取 GLB 及外部贴图，在独立 command pool 内录制网格、蒙皮、纹理和 mipmap 上传。它不操作 Scene、graphics queue 或主线程的资源缓存。
  渲染线程用零超时轮询任务，提交整批命令，等后续帧确认 fence 完成才将资源转入会话缓存。任务和上传共用一个批次额度，下一批按最新位置重新选择。
  `[model] prepared` 记录资产准备时间，不包含批次提交后的 GPU 执行。退出会话时等待在途上传及 Worker 结束，随后释放资源。
- `TreePresentation` 按[砍伐阶段](#野外树木)切换同一近景模型的 mesh variant。每个树种首次加载时上传全部部件，去枝后才为尚未分离的木段创建独立实例。
- CPU 资源按类型加载，GPU 资源接收对应的 CPU 数据并完成上传，例如 `GpuTexture` 接收 `Image`、
  `GpuFont` 接收 `GlyphAtlas`。GPU 资源由表现对象持有，地形和角色 streaming 在 Worker 构造待提交资源，其余由渲染线程构造。
- 存档与材质配置中的路径按 UTF-8 保存；进入 `std::filesystem` 前统一经 `path_from_utf8()`
  转换，避免 Windows 使用 ANSI 代码页解释中文资源名。
- 销毁资源前，必须停止使用相关借用，并等待使用它的 GPU 工作完成。RAII 销毁本身不等待 GPU。
- `scene::Scene` 中的实例、`DrawItem`、`scene::Object`、`RenderTarget` 借用资源；资源在成员声明顺序中先于使用者。
  材质所有者保持纹理存活到 GPU 使用结束，Device 比所有 GPU 资源长寿。
- `GpuBuffer::upload` 必须执行所需 VMA flush；描述符使用前完整初始化，绘制容量溢出显式失败。
- 每帧改写的 frame uniform buffer 与动态 vertex staging 使用 persistent mapping；
  直接写入映射后通过 VMA flush，映射随 allocation 释放。写入仍须等待对应 frame slot 的 fence。

坐标采用右手系、Y 向上；glTF 无需轴转换，Z-up 数据需要导入校正（教程房间绕 X 轴 −90°）。
校正通过模型根节点变换表达，CPU 几何保持导入坐标；法线、镜像与绕序见[角色与模型校正](character.md#模型校正)，
切线与法线贴图见[光照](lighting.md)。

## 资源版本管理（Git LFS）

`.gitattributes` 将 `runtime/client/assets/` 下参与版本管理的文件，以及 `docs/` 下的 PNG、JPEG、GIF、WebP、
AVIF、BMP、TIFF、ICO 和 SVG 图片交给 Git LFS（扩展名不区分大小写）。其他文档和代码继续由普通 Git 保存。
资源按用途分类：

| 目录 | 内容 |
|---|---|
| `runtime/client/assets/models/` | 被配置引用的模型，以及生成这些模型所需的 GLB／Blender 源文件 |
| `runtime/client/assets/textures/` | 被材质和渲染代码引用的贴图 |
| `runtime/client/assets/audio/` | 被场景引用的音效和环境音，以及其离线生成脚本对应的派生 WAV |
| `runtime/client/assets/fonts/` | 游戏和字体测试使用的字体 |
| `runtime/client/assets/unused/` | 没有代码、种子存档或生成脚本引用的本地备用资源；由 `.gitignore` 排除 |

`unused/` 是本机备用资源目录。构建目录的 `runtime/` 链接到源码树，游戏直接读取其中的 assets。

新增资源照常 `git add` / `git commit`；本地 Git LFS 过滤器生成指针，推送钩子先上传资源内容。
更换机器前安装 Git LFS，已有工作区使用 `git lfs install` 和 `git lfs pull` 补齐资源。

本次接入不重写历史：既有文档图片从新提交开始使用 LFS，旧提交中的普通 Git blob 保留。
原始资源与运行时派生资源一并跟踪。修改角色 GLB 时，一并更新对应的 [`.glb.clips` 清单](#模型资源与实例)。
CI 在检出后下载测试所需的 LFS 文件。

### GLB 压缩与编辑

仓库中的运行时模型按文件使用 zstd 无损压缩，扩展名为 `.glb.zst`。存档、YAML 和代码沿用 `.glb` 路径。
加载器优先读取同名 `.glb.zst`，不存在时读取普通 GLB。也可以直接传入 `.glb.zst`。
Client 在内存中解压，再交给 TinyGLTF。贴图路径相对于模型所在目录，解压后的模型无需写入磁盘。

离线生成脚本通过 [glb.py](../../tools/assets/glb.py) 读写模型，需要 PATH 中有 `zstd`。
手动修改时可在模型目录执行以下命令，在两步之间编辑解压的文件。重新压缩后只提交 `.glb.zst`，角色还要更新 `.glb.clips`。

```sh
zstd -d knight.glb.zst
# Edit knight.glb and keep the relative image paths.
zstd -19 --single-thread -f knight.glb
```

[`knight.glb.zst`](../../runtime/client/assets/models/characters/runtime/knight.glb.zst) 是 Knight 和 Bandit 共用动作的源文件。编辑 Sprint 时同时检查骨盆轨迹、脚掌着地和起停片段的衔接。更新后在仓库根目录运行 `python3 tools/assets/bandit_motion.py`，按骨架比例将共用片段同步到 Bandit 并更新其清单。Bandit 自己的 Idle 保留。

## 居民模型

[`builtin:resident/<职业>/<编号>`](character.md#聚落居民) 把 [residents](../../runtime/client/assets/models/characters/residents/) 中的静态 GLB 接到 `Head` 节点。动作由职业模型生成，头模没有独立的动画片段。
`ModelConfig::asset()` 为居民补齐未指定的 base color、normal 和 metallic-roughness 贴图。所有职业复用同一套 4 × 4 atlas，前三行按编号放置头部，最后一行依次放置亚麻、皮革、金属和手部贴图。手部格按三列四行排列，依照头模编号匹配脸颊肤色。马匹保留独立材质。

[生成脚本](../../tools/assets/residents.py) 从 [Microsoft Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox) 的 [GLB 转换版](https://huggingface.co/datasets/rxr1/rocketbox-avatars-glb) 提取头模、手部和贴图，随资源保留 [MIT 许可](../../runtime/client/assets/models/characters/licenses/Rocketbox-MIT.txt)。
亚麻和皮革来自 Poly Haven 的 [Rough Linen](https://polyhaven.com/a/rough_linen) 和 [Fabric Leather 01](https://polyhaven.com/a/fabric_leather_01)（CC0）。金属取自 `runtime/villager.glb` 的 `Darkened_iron`。

`hands.glb` 存放由同一只右手生成的放松和握持两个静态 mesh。生成时将手指弯向直径 38 mm 的参考握柄，运行时镜像放松姿态得到左手。右手节点通过[实例的备用网格](#模型资源与实例)切换姿态。

在仓库根目录运行以下命令可重新生成资源。首次运行下载缺少的源文件，之后可以复用本地缓存。游戏运行时只读取生成结果。

```sh
uv run --python 3.12 --with numpy --with pillow --with meshoptimizer==0.2.30a0 tools/assets/residents.py ~/.cache/lc1/residents
```

## 建筑模型

[buildings.yaml](../../runtime/client/presentation/buildings.yaml) 将地基的模型名映射到 GLB，共用一套 PBR 贴图。建筑实例在场景装配时注册一次，地形 LOD 切换不会替换 GLB 或丢掉 UV。可见性由[距离与地基状态](continent.md#地形区块)控制。
`BuildingModels` 按地基边界、朝向和檐高放置实例。模型正面为局部 +Z，墙体在 XZ 平面覆盖单位方形，底部为 Y=0。
`Roof` 从 Y=1 的檐口起算，按屋脊高度独立缩放。`Door` 的原点随正立面移动，门框、门扇和店铺门廊以米建模，
节点抵消整栋楼的缩放。水车使用 `MillWheel` 锚点。建筑碰撞与坍塌见[建筑支撑](continent.md#建筑支撑)。

`BuildingLibrary` 为静态建筑与[石墙工地](construction.md#显示与验证)共享一份模型目录。城防模型以米为单位，原点在底面中心。墙身沿局部 X 缩放到工地长度，垛口位置取自同一段墙的碰撞盒。[layout.cpp](../../liblc1/src/game/continent/layout.cpp) 中的 `GateArch` 标记固定石拱，附属 Block 标记为 `Part`。箭塔、闸门、登城梯和其他军事设施由 `BuildSite` 实例化，按开闭与警情更新闸板、钟体和火光。模型由 [village.py](../../tools/assets/village.py) 生成。

墙顶、箭塔平台和登城梯最后一级共用 8 m 的行走高度。水平铺面在各自的占地边界对接，石檐只在铺面下方外挑，避免相邻模型的共面三角形产生 Z-fighting。修改城防模型后用 `runtime_data.wall_walk_joints` 检查铺面与碰撞边界。

在安装 NumPy 的 Python 环境下运行 `python tools/assets/village.py` 可从仓库内的 Modular Village ZIP 重建模型和 YAML。重建贴图另需 Pillow，运行 `python tools/assets/village_materials.py <缓存目录>` 从 Poly Haven 获取原始贴图。正常构建直接读取 Git LFS 中的生成资源。

## 野外树木

[trees.yaml](../../runtime/client/presentation/trees.yaml) 为各树种指定近景 GLB、远景 LOD 和合批模型，另列出各类林下植物的模型。五种树共用一组 variant 名称。`standing` 依次列出完整树和各档切口，`falling`、`stump` 和 `sections` 分别选择倒木、树桩和三段木材。树种和环境的对应关系见[地表装饰](continent.md#野外植被)。

`WorldPresentation` 加载一次配置。`TreeModels::forest` 对各树种的 `model` 选择 `standing[0]` 作为最近一档，与未砍伐的树共享 `ModelResources` 中的模型、材质和 BLAS。后台地形任务生成放置数据和远景合并网格，渲染线程按观察点距离增删 Scene 实例，按镜头距离选择细节。卸载 Chunk 时同时移除对应树木。

近景按 64 m 方格管理。观察点到方格中心的水平距离在 `distances` 最后一档范围内（当前 500 m）时，按树实例化，离开时保留 5% 回差。按镜头到每棵树的距离选择该树种的原始 GLB 和后续 `forest_lods`。各档距离随实例等比缩放，相邻 LOD 有 8% 回差。

离开逐树范围后，后台从各树种的 `forest_batch` 读取单 Mesh 静态模型，按树根、旋转和缩放在同一网格中混合不同树种，保留法线和顶点色。更远的 Quadtree 节点沿用地形、植被密度、水面和道路分布来采样林冠，采样间距随节点跨度放大，按 512 m 方格合并。观察点到组中心超过 3 km 后不再显示。

首次砍伐时 `TreePresentation` 根据[存档树种](save-data.md#树木与倒木)和砍伐进度选择 variant。`ContinentView` 立即移除原有逐树实例，并重建相交的合批节点。重新加载时根据 Terrain 中共享的树根索引排除已有记录的树。远景仍按区域近似林冠。

同一树种在直立、切口和倒下阶段共用树冠 mesh。白桦、云杉、松树和垂柳共用各自未改变的上部树干，切口只保留差异三角形。倒下时，树冠和上部树干由 `Fall pivot` 下的节点引用，树桩固定在树根。橡树的直立叶片和倒下叶片引用同一 mesh，仅倒下节点绑定原有的柔性骨架；三个切口共用未改变的枝干。去枝后各段独立采样 `Fell`，按存档应用位移与地面高度。

植被资源随 Git LFS 提交，正常构建直接读取压缩的 GLB。在仓库根目录按需重建，材质导出需要 NumPy 和 Pillow。

- 运行 `python tools/assets/oak_leaves.py` 更新 `oak.glb` 内的共享叶片底色、粗糙度和顶点色。生成远景时脚本会还原原始叶片颜色。

- 更新 `oak.glb` 后运行 `uv run --with numpy --with pillow --with meshoptimizer==0.2.30a0 tools/assets/oak_lods.py`。脚本简化树干和枝条，将树皮颜色烘入顶点，按原树冠中的叶片位置、朝向与颜色选取样本，并补偿稀疏采样损失的叶面积。最远一档将叶簇边界限制在原树冠内。
- `oak.glb` 是橡树的源模型。更新倒木后运行 `python tools/assets/prune_oak.py`，原地重建其中的三个木段。运行 `python tools/assets/trees.py` 从橡树提取主干、切口和木段，重建其余四种树的近景 GLB 和远景 LOD。新树的倒木和木段沿用原来的 `Fell` 枢轴运动，枝冠随主干刚性倒下。
- 运行 `python tools/assets/understory.py` 重建灌木和草本植物。每株使用以根部为原点的单个静态网格，枝、果和种穗通过贴图上的中性色块保留原有顶点色。

[树皮材质脚本](../../tools/assets/bark.py)首次运行时把 CC0 素材缓存到 `build/vegetation-sources/`。白桦使用 [TextureCan 的 Wood 0027](https://www.texturecan.com/details/221/)，云杉使用 [ambientCG 的冷杉树皮 Bark 014](https://ambientcg.com/view?id=Bark014)，松树和垂柳分别使用 Poly Haven 的 [Pine Bark](https://polyhaven.com/a/pine_bark) 和 [Bark Willow 02](https://polyhaven.com/a/bark_willow_02)。这四种树各自保留主干的 UV 与切线，完整树、切口、倒木、树桩和木段共用同一套内嵌的 1K 底色、法线和粗糙度贴图。远景使用顶点色，游戏运行时无需联网。

[叶片材质脚本](../../tools/assets/leaves.py)共用上述素材缓存，沿实物图中主脉的走向采样，叶片轮廓和阴影仍由不透明几何决定。顶点色控制同种植物的明暗与色差。白桦、云杉、松树和垂柳的近景及六种林下植物内嵌底色、切线空间法线和粗糙度贴图。四种树的第一档简化模型只保留半分辨率底色和粗糙度。橡树沿用原有叶片法线，其简化模型及所有树种的更远档使用顶点色。

叶片和花瓣取自 [ambientCG](https://docs.ambientcg.com/license/) 和 [Poly Haven](https://polyhaven.com/license/) 的 CC0 素材，根据叶型选取相近样本。以下是游戏模型与原素材的对应关系。

| 游戏模型 | 贴图来源 |
|---|---|
| 橡树、白桦、垂柳 | [LeafSet016](https://ambientcg.com/view?id=LeafSet016)、[Leaf001](https://ambientcg.com/view?id=Leaf001)、[LeafSet022](https://ambientcg.com/view?id=LeafSet022) |
| 松树 | [Pine Sapling Medium](https://polyhaven.com/a/pine_sapling_medium) |
| 云杉、匍匐刺柏 | [Fir Sapling Medium](https://polyhaven.com/a/fir_sapling_medium) 的针叶 |
| 榛树、银叶蒿 | [LeafSet024](https://ambientcg.com/view?id=LeafSet024)、[LeafSet014](https://ambientcg.com/view?id=LeafSet014) |
| 蕨丛、芦苇 | [Fern 02](https://polyhaven.com/a/fern_02)、[Grass Medium 02](https://polyhaven.com/a/grass_medium_02) |
| 金雀花 | [LeafSet018](https://ambientcg.com/view?id=LeafSet018) 叶片和 [Flower Empodium](https://polyhaven.com/a/flower_empodium) 花瓣 |

## 持久渲染场景

`scene::Scene` 是引擎层的持久 CPU 表现状态，由 `WorldPresentation` 拥有；不再是每帧的借用包装。
Scene 通过 `unordered_map<T const*, unique_ptr<T>>` 独占拥有灯光参数和模型实例，不使用字符串标识。
`add_light()` 和 `add_model()` 返回非空借用指针；`remove_light()` 和 `remove_model()` 按指针删除，平均 O(1)，
空指针或不属于当前 Scene 的有效指针显式失败。删除后不得继续使用对应指针。
地形、展示物和角色统一使用模型实例；单网格使用只有一个网格节点、没有动画的模型定义。
Scene 不拥有 GPU 资产，也不认识角色等玩法类型。
返回的指针在对应条目删除或场景销毁时失效；添加、rehash 或删除其他条目不使其失效。

`WorldPresentation` 在装配时注册地形和展示物。`CharacterPresentation` 注册角色及装备实例并选择动画。
`Character` 和 `Weapon` 不保存模型实例借用，模拟线程不访问 Scene。
`CharacterPresentation` 按角色 ID 保存角色/武器实例关联，从主线程快照单向提交姿态，
并在攻击序号变化时播放武器动作。Scene 继续独占实例，GPU 资源与材质仍由表现层拥有。
角色的显示距离取 500 m 和该角色站立身高三倍中的较大值。模型实例在显示距离外 20 m 内装配，超过显示距离 50 m 后移除。
预取在装配距离上加上观察者朝该角色方向两秒的水平行程，上限为额外 500 m。只预取资源，不提前创建远处角色实例。

角色进入显示范围时若资源尚未就绪，Scene 用共用的临时模型跟随当前身高、位置与朝向。正式模型就绪后按最新快照接入动画、挂点和装备。角色在加载中离开显示范围会立即移除临时实例。
远处角色的面板预览共用同一加载队列，在独立场景中按需装配，不改变世界可见集合。
`WorldPresentation::update` 在地形和本帧请求的角色模型都就绪后返回 true。交互帧始终继续绘制，离屏采集可据此等待。
GPU 资产保留至会话结束，以供尚在执行的帧读取。物品定义在会话内固定，主手关联可随快照切换。
Scene 的 `Model` 从同一资产初始化姿态并取得 GPU 网格，表现层将世界矩阵与显示标记写入 `Model::state`。
`visible` 控制整个实例是否提交；`view_visible`、`use_view_indices` 与节点掩码只控制相机光栅绘制，仍提交完整投影几何。
大陆静态网格另带局部包围盒。视锥外区块跳过主视图与阴影接收面光栅绘制，保留稳定绘制编号与完整的阴影和 DDGI 几何。只有水面使用 TLAS 时按[水面射线范围](lighting.md#透明水面)筛选。
蒙皮的可选 `view_index_count` 表示身体索引前缀；DrawItem 的同名字段为空时绘制全部，为零时只保留阴影/GI。
索引范围在资产构造与渲染输入入口校验；颜色和阴影接收面光栅通道读取相同前缀，TLAS/BLAS 和 DDGI 使用完整索引。
切换相机可见性会使阴影时间历史失效，帧容量不变。上述借用在条目删除前必须存活且不移动。
每次世界更新后，表现层提交角色最终世界矩阵，Scene 通过 `update_animations()` 推进所有模型动画，
通过 `Model::node_world_matrix()` 查询最终挂点，在 `draws()` 中展开模型节点。
角色变换仍是 GameWorld 的权威状态，Scene 中的世界矩阵只是单向提交的表现副本，不能反向修改玩法位置。

相机由 `PlayerView` 持有，渲染调用显式指定相机；Scene 没有全局 active camera。
`lights()` 生成启用灯光的值快照，`draws()` 从可见实例生成 DrawItem，集合遍历顺序不作保证，模型内部按节点顺序展开；
禁用／隐藏不会删除条目，`draw_count()` 按全部模型（含隐藏模型）的带网格节点总数计算帧容量。Renderer 在注册渲染图时生成这些列表，
与相机值一起放进不可变帧快照；随后修改 Scene 不改变已生成的矩阵和灯光。
材质和 GPU 资源仍按借用约束存活，Scene 的删除操作不等待 GPU，也不释放借用的资产。

## 物品模型

[items.yaml](../../runtime/client/presentation/items.yaml) 为资源目录里的每个 `keyid` 提供一个默认模型。每项指定 `path`，可选 `material` 使用 [ModelConfig 的材质字段](save-data.md#角色与武器的-model)。路径相对 `asset_root`，`builtin:` 前缀选择程序生成的几何。存档里的武器定义提供模型路径时，优先使用它的完整 `ModelConfig`，让手持、预览和地面实例共享同一份资产。

`keep_upright` 可让高于宽度和深度的物品落地时保持直立。`preview_yaw_degrees` 只调整预览朝向。铁盔的佩戴尺寸保存在掉落物记录中，预览与掉落物分别拥有自己的 `ModelState`。木材和生铁的采集实例也复用对应物品的模型。

## 模型资源与实例

在场景中操作 `Model`。它借用 `asset` 和可选的材质覆盖，自己持有 `state`。
同一份 `ModelDefinition` 可供多个 `ModelState` 使用。每份状态都有自己的节点姿态、动画进度、世界矩阵、可见性、阴影标记与局部包围盒。

```cpp
auto source = ModelDefinition::load_from_file(path);
GpuModel asset{device, std::move(source)};
Scene scene;
auto *model = scene.add_model({.asset = &asset, .material = &material});
model->state.world_transform = world;
if (auto idle = model->state.definition().find_animation("Idle"))
    model->state.play_animation(*idle, true);
```

`ModelDefinition::Source` 是导入和预处理时的临时数据，与加载入口一起声明在 `scene/model-definition.hpp`。
它持有 CPU 几何、嵌入材质、蒙皮数据和定义。上传后，场景只需要借用 `GpuModel`。
OBJ 加载器先收集顶点与索引，再通过同一个单网格构造入口生成模型，不先创建空模型再修改其内部数组。
`ModelDefinition` 只拥有运行时共享的节点层级、默认姿态、网格索引和动画片段，不包含 CPU 几何或 GPU 资源。
表现层通过 `GpuModel{device, model}` 一次创建运行时资源：参数按值接收 `ModelDefinition::Source`，依网格索引上传全部几何，
然后移入共享定义，构造结束释放参数中的 CPU 顶点和索引。临时模型直接传入，已完成预处理的局部模型可用 `std::move(model)` 转交；
需要保留 CPU 几何时传入左值，显式承担模型复制成本。
`GpuModel` 拥有共享定义和 GPU 网格数组，提供只读 `definition()` 与 `meshes()` 借用；
它禁止复制和移动，以保持定义及网格借用稳定。Device 必须比它长寿，销毁前须等待相关 GPU 工作完成。
CPU 测试可直接使用 `ModelDefinition::Source` / `ModelDefinition` / `ModelState`，无需构造 GpuModel。
`source.definition()` 在左值上返回只读借用，右值上返回拥有数据的值；不得在实例借用期间移动共享定义。节点通过索引引用父节点和网格，允许多个节点
复用同一网格，也允许没有网格的挂点和多个根节点。构造要求父节点先于子节点，
因此自引用、环和越界父节点均被拒绝。节点数量和顺序在构造后固定，名称不要求唯一。

`ModelState` 只借用存活、未移动且不再修改的 `ModelDefinition`，不可借用临时定义；
加载用的 `ModelDefinition::Source` 无需与实例同时存活。
实例的局部姿态数组与模型节点等长、同序，每个实例独立保存；重置恢复模型默认姿态。
节点姿态使用平移、四元数和缩放，按 `T × R × S` 组合，要求有限且可逆。
模型空间矩阵只取决于节点局部姿态。移动整个模型时，蒙皮仍能复用原有结果。
最终绘制矩阵为 `Model 世界矩阵 × 节点模型空间矩阵`，Scene 在绘制展开与挂点查询时使用同一份已提交变换。

OBJ、程序化顶点/索引构造生成一个引用网格 0 的单位根节点，多网格构造保留调用者提供的节点变换。
`vertices` 和 `indices` 必须显式传入网格索引；GPU 上传由 `GpuModel` 负责。
单独上传几何时使用 `GpuMesh{device, model.vertices(index), model.indices(index)}`，
需要完整模型资源时使用 GpuModel。GPU 模型和材质继续由表现层持有，Scene 只借用它们。
单网格资产可通过 `GpuModel{GpuMesh{...}}` 接管已上传网格；已有网格数组与定义可一起转交构造，构造时检查节点网格索引。
`Model::asset` 必须非空，默认姿态从其定义初始化；注册及绘制时检查姿态定义与资产一致，禁止拼接不同资产。
地形和 PBR 展示同样持有 GpuModel，向场景提供模型实例，而非将裸网格重新包装。

`ModelDefinition` 拥有只读 `AnimationClip` 和通道。通道按节点索引驱动平移、四元数旋转或缩放，
当前支持 STEP 和 LINEAR；旋转 LINEAR 使用归一化四元数的最短弧球面插值。
构造模型时校验目标、严格递增的非负有限时间、值类型、关键帧数量和数值；
同一片段不能重复写同一节点的同一属性。尚不支持 CUBICSPLINE，骨骼蒙皮见下文。

`ModelState::play_animation()` 必须显式指定是否循环，从默认姿态开始播放指定片段；播放索引、秒数和循环标记
保存在独立的 `AnimationPlayback` 中。片段时长为所有通道最后关键帧时间的最大值，通道范围外保持首/末值；
循环按整个片段时长取模，单次播放在末尾保持，零时长片段保持唯一关键帧。
可选的 `start_seconds` 按同一规则确定首帧。受模拟时间驱动的动作只采样一次，后续更新仍使用实例播放速率。
更新要求有限且非负的时间，零时间仍可重新采样；`reset_pose()` 停止播放并恢复默认姿态。
`ModelState::overlay_animation()` 按指定秒数采样，只混合该 clip 写入的通道，保留其他通道和主动画的播放进度。权重在 0 到 1 之间，默认 1 表示完全覆盖。
角色备用层的触发规则见[动画与蒙皮边界](character.md#动画与蒙皮边界)。
采样在候选姿态上完成，验证后才提交姿态与播放时间；无效输入或插值产生奇异变换时保留旧状态。

`ModelState::mesh_placements()` 为每个带网格的节点生成网格索引及最终世界矩阵，
跳过纯挂点，重复网格引用分别输出。输出的 `MeshPlacement` 是本次计算的值，不持有 GPU 资源。
带默认网格的静态节点可指定 `alternate_mesh_index`。实例启用 `use_alternate_meshes` 时，
`ModelState::mesh_index(node)` 为这些节点选择备用网格。其余节点保留原状，蒙皮节点不支持切换。
同一节点的两套网格共用节点姿态和挂点，切换时共享定义的 `draw_count()` 仍按带网格节点数计算。
`find_node(name)` 返回首个同名节点索引，找不到时返回空；挂点使用稳定索引查询。
`node_world_matrix(index)` 同样支持无网格节点，显式拒绝越界索引或非法最终矩阵。
占位角色的 `Eyes` 节点挂在头部下。表现层保存挂点索引和静止姿势下的变换，在动画更新后向 Scene 查询挂点，
按[第一人称规则](character.md#动画与蒙皮边界)计算相机眼位与朝向。

GLB 按 primitive 保留 PBR 材质，使用 `TEXCOORD_0`。内嵌贴图在导入时从 `bufferView` 解码为 RGBA8，`GpuModel` 按图片索引和色彩空间共享 GPU 纹理。
外部贴图的 `images[].uri` 使用相对 GLB 所在目录的本地路径，使用正斜杠，不支持上级目录、URL 或百分号编码。
导入时只解析路径，上传时才读取文件。`ModelResources` 通过 `ModelTextures` 按规范化路径和色彩空间缓存 GLB 和 YAML 引用的外部贴图，独立构造的 `GpuModel` 自行持有纹理。
`Scene` 按网格选材质。程序装配仍可通过
`Model.material` 指定整模材质。GLB 当前沿用不透明绘制和默认采样器，材质扩展与 AO 不参与绘制。

`ModelConfig::asset()` 提取 `ModelAssetConfig`，供 `ModelResources` 加载和复用 GPU 资源。路径、变换、材质、节点、动画定义和 `first_person_hidden_nodes` 参与比较，后者会改变蒙皮索引排列。
相机偏移、挂点名、动作绑定和 `motion_profile` 属于实例使用的绑定信息，不影响资源共享。

`GameWorld` 按 `movement_profile` 缓存 [Server 动作配置](save-data.md#角色与武器的-model)，每次 load 清空缓存。
Simulation 不读取 GLB 或 `.glb.clips`。Client 用实际模型的 clip 时长将 Gameplay 进度换算成采样时间。

`lc1_export_animation` 可离线导出和核对 GLB 的 `.clips` 清单。清单包含格式版本、磁盘上模型文件的字节数、片段名和时长。压缩模型仍使用 `.glb.clips` 文件名。

在仓库根目录运行以下命令，可在末尾追加更多 GLB 路径。

```sh
cmake --build build/linux-x86_64/Release --target lc1_export_animation
. build/linux-x86_64/Release/generators/conanrun.sh
build/linux-x86_64/Release/lc1_export_animation runtime/client/assets/models/characters/runtime/villager.glb
build/linux-x86_64/Release/lc1_export_animation --check runtime/client/assets/models/characters/runtime/villager.glb
```

角色各自保存播放进度，按 [`model.motion_profile`](save-data.md#角色与武器的-model) 选择骨架动作。
显式 nodes 替换了文件中的层级，使用记录自身的 clips，不按文件路径共享。

占位几何另外按[原始站立尺寸](character.md#角色比例调整)区分，YAML 外部贴图按规范路径和色彩空间共享，并逐槽覆盖 GLB 贴图。
刚性模型的 CPU 几何在 GpuModel 构造返回前释放；蒙皮资产保留绑定姿态几何和权重；
在 Scene 中为每个角色创建独立 `ModelState`，游戏层只保存借用指针。
占位内容由 `make_character_model()` 构造，身体和头部是两个网格节点，共享定义中有[待机呼吸和主动点头](character.md#动画与蒙皮边界)；
角色与武器的模型路径、节点、局部变换、材质及动画字段见[模型配置](save-data.md#角色与武器的-model)，
占位角色保留 `Nod`，配置了待机片段的角色使用独立相位的循环动画。角色世界位置从 `WorldSnapshot` 读取，更新末尾将角色世界矩阵提交给 Scene。
帧容量按每个角色实际展开的绘制项数量计算并检查 uint32 上限。
角色可配置待机、移动、身体攻击、死亡与点头动作片段；移动根据表现位置变化切换，单次动作结束后回到移动或待机。动画不驱动 gameplay 位移（无 root motion）；表现时间与渲染帧一致；固定模拟与线程交换见[代码边界](code-layout.md#固定步长模拟与线程交换)。

`ModelDefinition::load_from_file()` 支持 OBJ、glTF 和 GLB。glTF 导入默认场景（未指定时选第一个场景）；
没有 scene 时推导所有根节点。默认只导入选中场景的节点及其动画通道，按父先子后重排并重映射动画目标。
若默认 scene 的 `extras.lc1_alternate_scene` 指向另一个 scene 的整数索引，导入器合并两者的根节点。
同一个根节点只导入一次，共用骨架、挂点和动画。独有根节点的子树（含各 primitive）随实例的
`ModelState::use_alternate_layer` 切换，初始显示默认层。未选中的网格不参与 skinning、绘制和光线查询。
两层都计入帧容量，切换时保留动画播放进度。
共享网格不重复存储；每个 primitive 形成独立网格，多 primitive 节点通过单位子节点展开。

带 mesh 的 glTF 节点可在 `extras.lc1_variants` 中列出所属的 variant 名称，如 `["Intact", "Cut01"]`。该列表作用于本节点的所有 primitive，不传播给其他子节点。未声明的 mesh 在所有 variant 下共享。未选择 variant 时只显示共享 mesh。`ModelDefinition` 为每个名称准备可见节点表，按最大同时绘制数预留容量。`ModelState::select_mesh_variant` 只改变当前实例的选择，保留动画姿态。选择结果同时作用于光栅、阴影和 GI，参与 skinning 缓存匹配。纯刚性 variant 只求可见节点的变换，无需遍历休眠骨架。
相邻的平面着色 primitive 可复用同一组 accessor 的解码结果。带法线的索引网格在校验后只保留引用到的顶点，
同步重排权重和索引，保留三角形顺序。配置角色层级时转移导入数据的所有权，避免复制整份几何和动画。
支持 TRIANGLES、索引及非索引几何、交错缓冲、accessor/view 偏移、8/16/32 位无符号索引、
浮点 POSITION/NORMAL/TANGENT、浮点或归一化无符号整数 UV0/颜色；缺少法线时生成平面法线。
保留 TRS 以及可分解为 TRS 的 matrix；有剪切或透视的矩阵明确拒绝。
导入器保留一个单位根节点；需要轴向或单位校正时，在文件层级中提供校正父节点，
原始几何与动画通过同一层级变换，不使用额外 correction 参数。
动画导入 translation/rotation/scale 的 STEP 和 LINEAR，继续使用运行时的完整校验与独立实例播放。
缓冲范围、步长、属性数量、索引和节点拓扑均在返回模型前检查。

带贴图的模型使用 GLB。Bandit、Knight、Villager 的材质通过相对路径引用同一组 [PNG](../../runtime/client/assets/models/characters/runtime/textures/)，分发和离线编辑时要保留该目录。
稀疏 accessor、必需扩展、压缩 primitive、非三角形、额外顶点属性、透明顶点色、
CUBICSPLINE、morph 和额外权重组（如 JOINTS_1）明确报错，不产生声称支持这些特性的模型。

### 骨骼蒙皮

`GpuModel` 按非零权重收集关节局部空间的顶点包围盒。每帧在构建 palette 前用当前关节姿态、世界矩阵和相机投影检查这些包围盒。
只有所有包围盒都在同一个裁剪平面外，才能判定加权后的蒙皮也在视锥外。此时跳过不参与 ray query 的蒙皮计算和顶点上传，
保留 draw index，未蒙皮的节点仍独立绘制。光栅绘制再按每个 mesh 的局部 AABB 和当前节点变换检查六个裁剪平面。
刚性 mesh 使用上传时的边界，蒙皮 mesh 在 GPU 路径使用按关节变换后的保守包围盒，在 CPU 路径使用实际顶点边界。水面的顶点由 shader 移动，仍使用水面页边界。
这些检查只设置 `outside_view`，阴影、DDGI 和水面反射所需的离屏 caster 仍保留完整几何。

Scene 按 model entry 缓存最近一次 skinning 的模型空间矩阵与不可变结果（GPU 用的 joint palette 或 CPU 的顶点）。模式、所选层、GPU asset identity
及矩阵完全一致时复用结果；世界平移/旋转不属于 skinning cache key，仍在 draw 的 model matrix 中处理。
姿态或 asset 改变时生成新结果，旧 DrawItem 的 shared ownership 保证已提交 snapshot 不受修改。
缓存随 scene entry 删除而释放；frame snapshot 可继续持有 CPU 顶点，GPU borrow 生命周期规则不变。
发生变化的 mesh 在同一次 draws() 调用中批量计算；达到 32768 个顶点时使用最多四个 CPU worker，
其中调用线程也参与计算，Scene 按需创建并复用最多三个后台 worker；小型 preview 保持串行。
worker 由 Scene 独占拥有，Scene 销毁时停止并 join；Scene 移动不改变 worker 对象的地址。
每个 worker 只读取已提交的姿态，写入独立的蒙皮结果；所有任务结束后才更新 cache
并生成 DrawItem，不跨帧保留任务，也不在 worker 上调用 Vulkan。异常经 future 传回调用线程。
每批任务先全部完成，再传播其中的异常，确保失败也不会留下借用本次局部数据的后台任务。
同一任务提供 bounds 和 tangent availability，并随不可变 snapshot 交给录制阶段；
GPU recording 不再重复扫描顶点计算这些属性。

GLB/glTF 支持一个顶点最多四个关节的线性混合蒙皮。加载器读取 `skin.joints`、可选
`inverseBindMatrices`（缺省单位矩阵）、`JOINTS_0` 和 `WEIGHTS_0`；支持 8/16 位关节索引、
浮点或归一化 8/16 位权重，在导入入口校验并归一化正权重总和。
节点重排、primitive 展开和 ModelConfig 校正父节点插入都会重映射绑定节点与关节。
缺失法线展开为平面三角形时，权重跟随顶点同步展开。

`ModelDefinition::Source` 保存经过校验的 `SkinnedMesh`：网格节点、关节调色板、逆绑定矩阵、绑定顶点、索引和权重。
`GpuModel` 对蒙皮资产额外保留这些 CPU 数据；刚性资产继续在上传后释放 CPU 几何。
`ModelState` 使用独立的节点动画姿态，在 CPU 计算
`inverse(mesh_node) × joint_node × inverse_bind`，GPU 路径在提交前对每种不同的关节索引与权重组合检查一次混合矩阵的可逆性。
每次 Scene 绘制展开只计算一次实例的模型空间累计矩阵，网格实例与所有蒙皮网格共用这份局部快照，
`ModelState` 不缓存模型空间矩阵；Scene 按上述规则复用相同姿态的蒙皮结果。蒙皮调色板仅保留参与顶点变换的前三行，混合时跳过零权重。
法线方向由混合线性变换的余因子矩阵与行列式符号计算，归一化后等价于逆转置，复用余因子避免再次求逆。
切线重新正交化并保留镜像手性。零缩放和奇异变换继续明确失败，不降低现有可逆变换约束。

`Scene::draws()` 默认生成 CPU 顶点快照，用于数值参考和显式 CPU 查询。`Renderer` 请求 `Skinning::Compute`。
`GpuModel` 为每个绑定顶点一次性上传四个 32 位关节索引和四个 float 权重，复制屏障覆盖顶点和计算着色器。
绑定几何与源网格一致时复用已上传的网格。手工构造的绑定如果使用不同顶点或拓扑，则单独上传。
按关节收集有非零权重的 bind-space AABB；每帧用当前 palette 变换这些 AABB 并取并集，
利用非负归一化权重覆盖混合位置。
`DrawItem` 共享不可变的 joint palette，借用的静态 GPU 数据由资产持有直至 GPU 完成。

单关节刚性部件可直接使用原网格。要求绑定顶点和索引与源网格一致，全部顶点以相同的单位权重跟随同一关节，
且局部变换保持朝向、没有剪切或非均匀缩放。此时 mesh 节点矩阵与 palette 中的逆矩阵抵消，
光栅与 TLAS 均使用 `world × joint × inverse_bind`，保留原索引前缀与完整的静态 BLAS。
其余部件根据当前帧的射线查询需求选择蒙皮路径。CPU 顶点快照始终保留原有局部空间语义。

每个 skin binding 在 GpuModel 上传一次只读 index buffer，所有实例和帧槽借用到 GPU 使用结束。
Renderer 在每个 FrameResources 内独立拥有参数缓冲、动态顶点缓冲和 BLAS，仅在对应帧槽 fence 完成后复用。
同一槽再次使用同一不可变 palette 时可以复用变形结果。纯光栅帧释放动态几何，恢复 ray query 时重新构建 BLAS。
地形加载或实例增减改变 draw 顺序时，当前帧槽按相同 skin binding 重新分配已有资源，保留对应的索引拓扑。
同一帧内，同一个 SkinnedMesh 绑定、mesh 节点及参与非零权重的关节的模型空间矩阵逐位相同时，共用一次变形和一个 BLAS。
实例的 world transform、材质、draw ID 和 TLAS instance 保持独立。姿态分离后各自更新，原有快照保持有效。
`Skinned geometry` 集中上传本帧需要更新的 joint palette。每个关节占 48 字节，shader 按顶点权重混合关节矩阵。纯光栅帧由顶点着色器直接变形，跳过视锥外及相机隐藏的绘制。
启用阴影、使用 DDGI 或水面射线可能命中蒙皮网格时，Compute 通过同一变换函数写入帧槽顶点缓冲，
再批量构建或更新 BLAS，随后更新 TLAS。详见 [Shader objects](shader-objects.md)。
水面只需查询静态几何时，角色沿用 vertex shader 蒙皮，当前帧槽释放动态几何和对应的 BLAS。
每个动态 mesh 在各帧槽首次需要 ray query 时以 `ALLOW_UPDATE | PreferFastBuild` 构建 BLAS，之后用 in-place `UPDATE`；
vertex/index format、顶点数、triangle 数和 index buffer 保持不变，rasterization 与 ray query 使用完整原始几何。
任务表与 palette 的参数缓冲请求 VMA 的顺序 host write 和持久映射。可映射时在 frame slot fence 完成后直接写入，
通过 VMA flush 非 coherent 内存，由队列提交建立 host write 的可见性。VMA 选择不可映射的内存时使用 staging copy。
每个 mesh 拥有独立 BLAS storage。帧槽内的并行构建从 scratch 缓冲取得互不重叠的对齐区间，
后续批次经过读写屏障后可复用这些区间。扩容时旧缓冲保留到该槽 fence 完成。
光栅、ray-query 阴影和 DDGI 读取相同的变形几何，不使用绑定姿态阴影，也不逐帧等待队列空闲。
阴影历史使用原始资产身份，避免不同帧槽缓冲导致全场景拓扑失效；变形接收面本身拒绝历史。
角色 BLAS 更新沿用初次构建时的 flags，静态几何仍以追踪性能优先。

角色的步态混合、动作绑定与挂点见[动画与蒙皮边界](character.md#动画与蒙皮边界)。
已有存档保留各自的 [`model` 配置](save-data.md#角色与武器的-model)。删除旧资源前，需同步更新这些存档中的路径、挂点和动作绑定。

CPU 导入测试覆盖权重混合、逆绑定矩阵、网格局部空间、独立实例和非法绑定；
在构建目录可执行 `./lc1_model_loading_tests runtime/client/assets/models/characters/runtime/villager.glb` 逐段采样真实资源。
GPU `lc1_pbr_tests --player-models` 覆盖真实模型的变形绘制、帧槽一致性及生产装配路径。

`lc1_model_tests` 在无窗口、无 Vulkan 设备的情况下验证父子变换、实例隔离、非法拓扑和导入校正。
`lc1_model_animation_tests` 覆盖平移/旋转/缩放采样、STEP 边界、循环和单次播放、
零时长及巨大时间步、反号四元数、非法片段与失败不提交、多节点展开、角色占位尺寸及 CPU 模型销毁后的动画、绘制展开和姿态重置。
GPU 目标 `lc1_pbr_tests` 增加共享网格的多节点动画回读，检查运动后的覆盖变化、实例隔离和重播。

可按构建指南编译 `lc1_pbr_tests` 后，在构建目录加载 Conan 环境并运行
`./lc1_pbr_tests --model-animation` 单独验证模型节点动画；不带参数运行完整 PBR 用例。
单项通过不代表完整 PBR、主程序或其他平台通过，GPU 结论还要求干净的 validation 输出。

`lc1_model_loading_tests` 通过临时 glTF/GLB 文件验证实际解析、交错缓冲和偏移、层级重排、
多 primitive 与共享网格、平面法线、matrix 节点、无 scene 根推导、动画目标重映射与导入校正顺序，
并检查越界缓冲/索引、非法拓扑及不支持特性的失败路径。

运行期主手切换复用会话构造时加载的武器定义资源和每个角色的显示实例，未选中的实例隐藏；
帧容量包含这些实例，切换不在 GPU 在途时销毁资源，也不动态扩展帧容量。手电筒的程序模型与光束见 [资源与穿戴](equipment.md#手电筒)。

### GI 网格读取

`GpuMesh` 暴露已有顶点/索引缓冲的只读 GPU 地址、索引步长和三角形数，供 DDGI 与水面命中着色使用，
不复制网格或延长 CPU 几何寿命。上传屏障同时覆盖片元阶段的物理地址读取。
16 位索引缓冲分配到四字节边界，shader 以 32 位字读取并取半字，避免要求额外的 shaderInt16 feature；
三角形索引和光栅绘制数量不变。地址和借用的有效期与对应 mesh 一致，必须活到提交完成。

`GpuMesh` 上传静态顶点、更新帧槽蒙皮顶点时同时保留局部空间包围盒，不保留整份静态 CPU 顶点。
人物面板用各网格包围盒与当前节点变换计算人物及装备的整体范围，自动取景；预览资产仍借用原有 GPU 模型。

静态 mesh 的 BLAS 延迟到首个 ray-query consumer 录制时构建。共享 mesh 只加入一次，分批并行构建，
批间用 barrier 复用 scratch，全部完成后再构建 TLAS。阴影和 DDGI 都关闭且没有可见水面时，
当前帧槽释放动态蒙皮网格及其 BLAS、TLAS 和 scratch，静态 BLAS 仍随资产存活。设置与 pass 依赖见
[RenderGraph](render-graph.md#graphics-settings)。

## 水面资源

`ContinentView` 在加载地形时一并上传一张固定 Grid。全部水面实例借用它，水位变化不创建 Mesh，也不单独提交或等待 graphics queue。
`Scene` 和 `DrawItem` 共享只读的 `WaterGrid`，保存前后水位、水深和带露天标记的柱底。显示层分块规则见[河流与积水](continent.md#河流与积水)。
大陆河湖只为有水的 Chunk 分配区域水面，每个 256 m 的 Chunk 对应一张 32 × 32 的 Grid。区域采样点位于格子顶点，岸边保留水深为零的端点，使水面延伸到挖开的沟口。细网格水柱仍按中心采样。初次加载缓存每个水面采样点对应的河床高度、区域格索引和双线性插值权重。

快照变化时只更新受影响的页。与显示焦点周围 7 × 7 个 Chunk 相连的河湖立即更新，远处页面分四帧轮转，取最新快照。相邻页面在同一帧开始插值，确保共用边的水位一致。区域页的第四分量用两个 12 位数存水平速度，`ObjectData.regional_water` 区分两种布局。顶点阶段插值速度，片元阶段直接用它驱动波纹。没有细网格水柱时，水场查询返回空采样，不访问空的 GPU 地址。

`FrameResources` 在自身 fence 完成后复用可见水块的 mapped Buffer。相同数据仍在该位置时跳过上传，容量不足时仅替换当前 slot 的 Buffer。
`ObjectData` 携带 Buffer device address、层号、行宽、层数、插值进度和波纹时间。普通物体行宽为零，不读取水位数据。
`WaterField` 是跨块的只读水位表。以 0.25 m 格点 XZ 为键，线性探测同一列内离查询位置最近的水层。
每项保存水位、湿度、水平速度、水深和底面。退水痕迹仅参与岸边着色。每个 frame slot 在快照变化时上传一次并复用 Buffer。
水面查询场景但自身不加入 TLAS。DDGI 和水面共用当前帧的 `ray_geometry`，表项按 TLAS 的原始 draw ID 查找顶点、索引和材质。visibility pass 保留水下的不透明 receiver，HDR 阶段调用 `frame_uniforms.slang` 计算水面位置、法线和水深。
