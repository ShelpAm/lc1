# 文字渲染：FreeType 字形图集与世界／界面文本

世界里的展牌文字和屏幕上的 HUD 都由同一条文字通路绘制，不再用 `stb_easy_font` 生成四边形
再走不透明 PBR 材质。文字只有一处进出 GPU 的方式：一个混合（alpha blending）的文字 pass。

## 三层结构

| 层 | 位置 | 职责 |
|---|---|---|
| CPU 文字层 | `liblc1/include/lc1/text/`、`liblc1/src/text/` | `decode_utf8`、`GlyphAtlas`（FreeType 光栅化 + 图集）、`measure_text`／`append_text`（字距、换行、摆放），完全不依赖 Vulkan |
| GPU 资源 | `liblc1/include/lc1/vk/resources/gpu-font.hpp` | `GpuFont`：CPU 图集 + `GpuTexture` + 钳位采样器设置 |
| 绘制 | `liblc1/include/lc1/vk/render/text-pass.hpp`、`shaders/text.slang` | `TextPass`：布局、逐帧顶点缓冲、世界文字与界面文字两次绘制 |

`GpuFont` 只负责上传：构造参数是一个已经光栅化好的 `GlyphAtlas`（CPU 资源），和
`GpuTexture` 接收 `Image` 的分工一致——路径、字符集、像素尺寸都属于 `GlyphAtlas` 的构造参数。
`WorldPresentation` 在渲染线程直接构造并持有 `GpuFont`，资源借用约束见[资源管理](resources.md)。

## 图集

`GlyphAtlas` 在构造时打开字体文件，用固定像素尺寸（默认 48px em）光栅化**构造时给定的**字符集，
按行货架式打包进一张 RGBA8 位图：RGB 恒为 255，覆盖率放在 alpha。
每个字形记录 `uv_min/uv_max`、位图尺寸、`bearing`（从笔位到位图左上角，y 向上）和 `advance`，
另存 `line_height`、`ascent`、`descent` 以及 `FT_Get_Kerning` 得到的成对字距。

`GlyphAtlasOptions::codepoints` 为空时用 `text::ascii_codepoints()`（可打印 ASCII，U+0020..U+007E）。
图集一旦构造就固定，而布局会**静默跳过**图集里没有的码位，所以"画什么就必须请求什么"是调用方的
责任，不是靠字体覆盖自动兜底：`WorldPresentation` 传入的是 `ascii_codepoints()` 加上存档里会画出来的
角色名、标牌译文、职业、NPC 姓名和[两种语言](dialog.md#台词与翻译)的所有节点台词、选项、动态模板、物品名、HUD 和地名的码位（`font_codepoints`）。重复的码位在光栅化前排序去重，不会占两份图集空间。

- 世界文字在每个像素内按 2×2 取样，每次按半个像素的 UV 梯度选取 mip，在相邻两级之间做线性过滤。
  四次采样的平均覆盖率能减少镜头移动时细笔画的闪烁。`GpuFont` 将采样限制在
  `GlyphAtlas::max_mip_level` 以内。屏幕文字仍单次采样 mip 0。
- 每个字形四周留出最粗可用 mip 的一个 texel，覆盖率为 0。世界文字的 quad 和 UV 向外扩展
  半个这样的 texel，保留细笔画边缘的过滤结果。文字顶点复用 `Vertex::tangent` 传递 quad 的 UV 范围，
  范围外的采样按零覆盖率计算，避免采到相邻字形。字距和排版宽度不变。
- 未映射的码位（字体没有该字形，或不在字符集内）不产生条目，也不占位：布局直接跳过，笔位不前进。
- 空格有度量没有位图，会推进笔位但不产生几何。
- 成对字距是 O(n²) 的（每个字形和每个字形查一次 `FT_Get_Kerning`）。字形数超过
  `kerning_glyph_limit`（4096）时整个 kerning pass 跳过并记一条 debug 日志，此时所有字距返回 0，
  和字体没有 kern 表的行为一致；真正的解法是交给 shaper（HarfBuzz），不在图集里做。

## 布局与摆放

`append_text` 把 UTF-8 文本变成 `lc1::Vertex` 四边形（每个字形 6 个顶点，三角形列表，无索引缓冲），
和网格顶点用同一套顶点布局与卷绕方向：正面朝平面的 +z，逆时针，与旧的展牌四边形一致，
所以背面剔除的行为不变。`TextPlacement` 给出平面原点（x、y 在平面内，z 是平面深度）、目标
`line_height`（调用方单位）、颜色和是否水平居中；`origin` 落在第一行的 ascent 线上，
也就是首行顶部，后续行沿 -y 向下排列——展牌坐标一直是以"文字顶部"为锚点调的，保持这个约定
不用重调数值。布局内部使用 `line_height / atlas.line_height()` 作为“调用方单位 / 图集像素”的
缩放比例，调用方不再直接传 `scale`。

默认平面为 xy 平面（右为 +x、上为 +y），`WorldTextItem::normal` 可以指定任意正面方向：

- 默认 `{0, 0, 1}`，兼容现有展牌；非单位法向在布局时归一化，零向量及非有限值报错。
- 文字上方采用世界 +Y 在平面上的投影；当法向与 +Y 近乎平行
  （归一化后 `abs(normal.y) > 0.999`）时改用 +Z，保证朝上／朝下的文字也有确定朝向。
- `center` 仍是首行顶部的水平中心；高度、宽度限制及换行均沿文字自身平面计算。
- 法向只确定朝向，不支持任意绕法向的滚转；跨过备用方向阈值时方向会切换，
  不适合用作需要连续旋转的朝向插值。


- 世界文字的 `WorldTextItem::line_height`、`max_width` 用世界单位。文字、场景几何和 visibility
  共用当帧的 `CameraData` 和 `world_to_clip`，先变换到 view space 再做 projection。
  预乘 VP 会让大地图坐标下的平移误差进入深度计算，导致牌面错误遮挡近处的字。
- 屏幕文字：`ScreenTextItem::line_height` 用 framebuffer 像素，`position` 的原点在**左上角**，
  +x 向右、+y 向下。绘制时用 `y = H - position.y` 转换到界面 pass 的左下角像素空间；正高度
  viewport 配上 `y_ndc = 1 - 2y/H` 的变换，正好和场景 pass 的负高度 viewport 对应，
  两边卷绕方向一致。

`measure_text(atlas, text, line_height)` 用同一套笔位算术（含字距）直接返回目标单位下的
宽度、行数与高度，因此屏幕居中和展牌 `line_height`/`max_width` 取小都不需要再手算缩放。
如果调用方想用"字号/em"表达，使用 `GlyphAtlas::line_height_for_em()` 换算；不要拿
`GlyphAtlas::em_size()` 当目标行高。

屏幕文字按默认界面缩放下的逻辑像素指定 em。HUD 为 14，调试信息为 13，对话正文和交互提示为 18，选项为 16。`GameUi::screen_labels` 将字号、边距和行间距乘以 `DisplayFramebufferScale.y` 和当前界面缩放相对默认值的比例，再用图集度量定位。切换显示器后按当前帧更新。世界文字仍使用世界单位。

`max_width` 为正时，测量和绘制按相同宽度换行，保留显式换行，英文优先在空格处分行，中文和超长单词可在字形间断行。居中的文字逐行居中。HUD 按实际高度向下排布，对话正文和选项作为一组靠近画面下方，空间不足时整体上移。

[正式对话](dialog.md)的姓名和正文各占一行，选项按最长选项的宽度居中，编号左对齐。
逐字显示时，`ScreenTextItem::visible_codepoints` 限制可见的 Unicode 码位数，包含空格与换行。
`append_text` 始终用整句决定换行和居中位置，再按可见范围生成顶点。HUD 提前给选项留出高度，显示下一字或展开选项时台词不会移动。
对话用 `shadow_offset` 在右下方绘制暗色投影，保证明亮背景上的可读性。其他文字默认没有投影。

## 绘制通路

| pass | 输入 | 输出 | 说明 |
|---|---|---|---|
| HDR lighting（末尾） | — | `hdr.color` | 场景不透明绘制结束后，用同一渲染实例的深度附件混合绘制世界文字 |
| UI text | `output.color` | `output.ui_text` | 色调映射之后，只做混叠，无深度 |

世界文字的片元 shader 丢弃覆盖率低于 0.1 的纹素。世界文字写深度，云层据此不覆盖标签；
但字形四边形比字形本身大，不丢弃透明纹素就会让每个四边形都写深度，在云层上抠出一个
方形的洞，看上去像标签自带的蓝色背景。

世界文字和界面文字均不绘制描边。主场景的角色名、对话气泡与地名使用 0.5 的线性颜色
（不超过 Bloom 软阈值起点，避免文字产生光晕），展牌印刷文字仍用自己的颜色。

世界文字**不单独开一个渲染实例**：HDR 的 MSAA 颜色附件带
`VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT`、`storeOp = DONT_CARE`，规范对这种惰性分配内存的
说明是"渲染通道实例结束后就不再需要"，第二个实例用 `loadOp = Load` 重新打开它并不成立。
留在同一个实例里则不需要第二次 resolve、不需要改 storeOp、不需要跨实例屏障，而且直接复用
场景深度——文字被几何体遮挡，和普通场景内容一样参与色调映射。

界面文字在色调映射之后绘制（和 ImGui overlay 同位置）：先发一条
`COLOR_ATTACHMENT_OUTPUT` 写→读写的内存屏障，再以 `loadOp = Load` 打开输出目标，
变换是像素到裁剪空间的正交矩阵。应用把 ImGui pass 的输入从 `output.color` 改成
`output.ui_text`，两者顺序因此由资源依赖固定，而不是靠注册顺序。

## 描述符与缓冲预算

- 一帧只支持**一个字体**：帧槽的 descriptor heap 里只有一组 atlas 图槽和一个钳位采样器槽。
  `TextFrameInput` 只有一个 `font` 指针，从类型上就写不出同帧两种字体，而不是靠注释提醒。
- 世界文字和界面文字各有一个帧槽内的 host-visible 顶点缓冲（`world_text_vertices`、
  `screen_text_vertices`）。两者不能共用：同一帧录制期间两次上传会覆盖同一块内存，
  而 GPU 要等整个帧录制完才执行。缓冲按当帧顶点数增长，重建发生在帧槽 fence 之后。
- 顶点缓冲不是描述符，不占 heap 容量；heap 的采样器容量从 `5N+1` 提到 `5N+2`（字体采样器），
  图集用原有的图槽余量。

## 字体文件

运行时的字体放在 `runtime/client/assets/fonts/`。构建目录的 `runtime/` 链接到源码树。
`WorldPresentation` 用 `asset_root / font_file` 构造 `GlyphAtlas`，换字体只需改 `font_file` 这个常量。
当前是 `SourceHanSansCN-Regular.otf`（思源黑体 CN Regular，OFL 许可，Latin + 中文覆盖）；
只覆盖 Latin 的字体会让中文名字整段消失（图集里没有对应字形，布局直接跳过），换字体时必须同时
确认它覆盖存档数据可能出现的文字。

ImGui 在 `Application` 初始化时也从同一素材目录加载这份字体，默认字号为 13px。
其独立图集使用 ImGui FreeType loader 读取 OTF/CFF，字形由 ImGui 1.92 与 Vulkan backend
按需光栅化和上传，不需要预烘焙整个中文范围；这不改变上面世界文字图集的固定字符集约定。

字符集在 `WorldPresentation` 构造时定下，所以**之后新增的可绘制文本来源必须加进 `font_codepoints()`**：
目前包含存档里的角色名、地图标签，以及不可变对话目录中的全部节点台词和选项，
因此尚未触发的分支同样可以显示 UTF-8 文字。占位符中的角色名由存档原名与两种语言的角色译名共同覆盖。
其余绘制文本（HUD、调试 UI）都是 ASCII 字面量。
将来做读档/换存档功能时，图集要跟着目标存档重建。

`font_layout.utf8_decoding` 可以独立运行，不需要字体文件。其余 `font_layout` 用例属于
`runtime`，分别用 `LiberationSans-Regular.ttf` 验证图集和布局，用
`SourceHanSansCN-Regular.otf` 验证中文字形、去重和基线字符集。
`runtime_data.dialog_glyphs` 用中英文对话资源构建图集，检查全部可见字符的字形及动态报价的文字布局。
如果字体缺失，依赖它的用例会报错。[CI](development/ci.md) 会下载这两份字体。

`./lc1_pbr_tests --world-text` 用固定的黑色背板在 1× 和 4× MSAA 下检查远离世界原点的文字与前后遮挡，
并在镜头平移一个像素的过程中检查数字和中文横画的亮度变化。

历史结果见[验证记录](../history/text-rendering-validation.md)。运行与测试入口见[构建指南](../../BUILD.zh-cn.md)。
