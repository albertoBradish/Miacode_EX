# 当前预览与导出渲染契约

## 当前路径

- 谱面场景数学与 layer/frame state 位于 `src/core/scene/`，不依赖 GPU 实现。
- 实时预览通过 `PreviewRuntime` 与 `src/preview/quick_scene/` 的 Qt Quick/QSG 场景绘制；
  两者同属 `miacode_preview_quick`，并以 QML 模块 `MiaCode.Preview 1.0` 提供 `PreviewQuickSceneRoot` 和 `PreviewQuickHudLayer`。
  PV/BG 视频由 `src/preview/stage_media/` 的 `PreviewStageMediaHost`（`miacode_stage_media`，QtAVPlayer）解码，
  帧以不透明句柄 `PreviewVideoFrameHandle` 进入场景状态，场景数学不依赖 QtMultimedia。
- 导出复用 QSG 场景、资源解析和渲染语义，以显式帧时间推进。
- 特效共用 `PreviewEffects`。实时设置、视频模板的 `effects` 和 worker 的 `render.effects` 使用 `trail`、`judge`、`beat`、`dropSpectrum`、`dropFlash` 五组 `enabled`、`style`、`intensity`。强度为 0 或关闭时走原绘制路径。画面由谱面秒数及节拍位置确定，悬停示例的独立时钟只驱动缩略图。外圈光效位于皮肤下方，几何边界避开判定圈及其抗锯齿边缘。
- 节拍背景的 `effects.beat.trigger` 取 0、1、2、3、4，依次为按节拍、按绝赞、按 Drop、按谱面、默认（智能）。新配置和缺少触发方式的模板默认取 4，界面将它排在首位。明确保存的 0–4 仍按原值加载。智能模式在各段 Drop 起点开始按四分音符触发，段外根据绝赞、星头、烟花 Touch、双押、留白和节奏变化选择重音，同刻或过近的重音合并。`interval` 为四分音符拍的倍数，允许 0.5、1、2、4，默认 1。只有按节拍、按 Drop 使用该频率。Drop 以媒体秒数为准，开始时刻计入、结束时刻不计入，只取各难度正文中的有效配对。导出 worker 从快照中冻结的谱面正文重建，忽略旧的 `beat_drop` 和 `second_beat_drop` 秒数。片头只在明确选择跟随时读取 Drop，手动指定的片头区间优先。双谱各自计算事件和 Drop，共用一条原曲频谱。
- 特效页只展开已开启项目的强度、样式和触发选项。关闭后保留所选参数，缩略图停止加载。窄窗把强度移到开关下方。节拍背景的「音频光栅」和「Drop 上下频谱」可以独立使用。
- 「Drop 上下频谱」和「Drop 入场闪光」默认关闭。前者在各段 Drop 内复用原曲频带，入场 80 毫秒、离场 160 毫秒渐变。`effects.dropSpectrum.style` 的 0 为光柱（原样式及缺省值），1 为相邻频带连接的波带，2 为仅显示各频带顶端的峰值短线。满强度下峰值不透明度分别为 52%、42%、58%。静音、无音轨或没有 Drop 时不画频谱。
- 画面自下向上依次为背景媒体及亮度遮罩、Drop 频谱、Drop 入场闪光、节拍背景、玩法和信息层。频谱与入场闪光在同一批几何中按此顺序提交。入场闪光样式固定为 0，从每段起点开始衰减，最长 360 毫秒，边缘峰值不透明度最高 26%，相邻起点间隔不足 750 毫秒时抑制后一次闪光。两项均避开判定圈，拖动、选区导出和并行渲染按媒体秒数取样。
- 单谱预览片头的 Drop 上下频谱、入场闪光和 Vig 黑场覆盖整幅背景。频谱和闪光避开右侧实际判定圈，节拍光环仍以判定圈为中心。卡片位于特效上方，玩法和 HUD 限于右侧。双谱保留各自的特效区域和时序。纯 PV 片头在卡片与背景之间用主谱的 Drop 区间，片段起点与正片共用原曲时间。静态片头和转场停帧不触发入场闪光。
- 节拍背景的音频光栅读取原曲 56 个对数频带的强度，镜像为 112 根光柱。分析结果按媒体秒插值，静音段和轨外不显示，不跟随 BPM、绝赞、Drop、谱面密度或播放帧率。设置页缩略图可用示例频带，实际渲染仅使用音轨分析结果。
- 视频背景转换由 FFmpeg 分配对齐的 RGBA 平面。QImage 使用实际行步长，保持逻辑尺寸并持有对应帧，最后一份图像释放时再释放该帧。覆盖 300×300 视频解码、跳转、末帧保持和解码器销毁后的图像访问。
- 双谱同屏仅用于单次 MP4 或 MP4 与 WAV 导出。A 是当前难度，B 使用同文档另一难度或单独文件。B 的路径、难度和冻结文本放在 v2 快照可选的 `second_chart` 中，不保存到偏好和模板。两侧独立计算谱面偏移、判定、分析与 HUD。视频共用 A 的 PV、音乐、片头与倒数，两侧音效合并调度。按全曲导出时以较晚结束的谱面和音乐确定长度，手动截止时沿用 A 的选区。
- 两个后端均通过 `chartPairLayout` 分配整数视口。宽或方形画布左右分屏，竖画布上下分屏。谱面预览片头将左侧留给卡片，右侧的剩余区域重新分屏。每侧背景亮度遮罩、判定圈和 HUD 共用同一局部坐标系。普通片头和 PV 片头只绘制一份。
- Windows headless 导出保留 D3D11/QRhi 会话 `PreviewQuickD3D11ExportSession`，以及
  `PreviewQuickExportSession` 的 OpenGL 路线（均在 `src/export/session/`）；后端选择见 `src/app/main.cpp` 与导出 backend。

## NVENC 画质优先的体积估算

导出页和 worker 通过 `videoRateInputsForTask` 取同一组帧数、音频设置和画面参数。界面按选定的 AAC 码率估计音频，worker 在混音完成后计入实际音频字节数。两边均计入 MP4 封装开销。

- H.264 与 HEVC NVENC 的高、标准、精简三档使用独立的显示估算。优先读上次硬件探测结果，Windows 没有历史结果时根据 NVIDIA 适配器预估。导出结束后刷新探测缓存。最终编码器仍由 FFmpeg 探测决定。
- 以 1080×1080、60 fps 的合成谱实测为基准，按谱面区域、帧率、选区内的音符及持续动作估计画面变化。双谱分别计算两个区域。视频背景单独计算，关闭 PV 时去掉这部分。片头区分普通卡片、PV 和谱面预览，后者取实际片头区间。
- `qualityEstimateKbps` 只用于预计字节数。原来的参考码率用于恒定画质不可用时的回退，指定码率、文件体积限制及手序发布和审核档沿用原策略。预估不会运行试编码，也不会修改画质或偏好。
- 低码率 PV 的额外开销按原文件字节数和实际输出的正片时长做保守修正。仅查询文件大小，不读取或解码帧。短选区、动静差异大的 PV 和不同驱动仍可能有偏差。估算值不构成文件大小上限。

## 共享契约

| 行为 | 单一复用入口与同步面 |
| --- | --- |
| 场景层级 | `PreviewLayerOrder.h`、PreviewQuickSceneRoot；渲染 slot 顺序与 layer mask 对应 |
| 同时刻物件排序 | PreviewMarkerDrawOrder 与 prepared scene cache；preview、timeline、export 核对相同语义 |
| timing 与动画 | core/scene 的纯时间函数；离线帧不依赖事件循环 Timer |
| 皮肤与素材 | scene selectors、AssetPaths、ChartAssetPaths、scene asset loader；预览/导出解析一致 |
| 烟花范围与遮挡 | 烟花覆盖完整圆形画布，半径为逻辑画布宽度的一半；烟花层位于皮肤层下方，皮肤按素材透明度遮挡；预览与导出共用范围和层级 |
| SFX | PreviewSfxTimeline / PreviewSfxTiming；运行时音频与 VideoExportAudioRenderPlan 使用相同事件语义 |
| 导出光效合成 | 背景、亮度遮罩、光效与片头在同一 QSG 场景合成；GPU 读回不透明成品帧，FFmpeg 负责编码；PV 按导出时间选帧，支持预滚冻结和末帧保持；各码率控制方式共用此路径 |
| 导出质量与后端 | 画质优先、限制体积、指定码率和发布码率上限共用 `planVideoRate`。自动选择先探测硬件，再探测软件。普通限制体积导出超出目标时保留文件，手序审核和发布仍分别执行成品大小和视频码率检查。 |
| MP4 色彩与细线 | 探测和实际编码共用 `videoEncoderOutputArgs`。全范围 RGBA 转为有限范围 BT.709，按 4:2:0 采样，亮度平面用 3×3 轻度锐化并限幅至 16–235。需要 NV12 的后端在此后转换布局，VAAPI 最后上传。 |
| 视频模板特效 | v1 模板保存烟花样式和亮度、判定样式及 Slide、Tap、Break、Touch 四项判定开关。旧模板缺项沿用当前选择，简洁版关闭无理分析时仍抑制判定叠层。 |
| 导出配置 | QML session / preferences → runtime snapshot → VideoExportSnapshot JSON → worker task |
| 封面合成 | QmlCoverExportWindow/Session 与 `src/export/cover_export/`；窗口拥有自己的 engine 和捕获资源 |
| HUD 字体与导出设置 | `PreviewHudState` 与导出页经偏好端口 `miacode::preferences` 读写 `app.video_export`；GUI、CLI 导出和导出 worker 在入口安装 `PreferenceDocumentProvider` |

封面布局与通用外观复用全局偏好，输出文件及背景素材设置归当前谱面项目的 `coverExport` 字段。
切谱前写回旧项目，随后读取新项目；缺少项目背景时只复用不带自定义素材路径的外观。
谱面帧渲染器在同一封面会话中保持单调内容版本，切谱时取消旧 PV 解码并清除旧帧；
文件选择结果按发起时的来源代次接收。画布透明与帧内图像背景独立。

谱面信息、物量统计和调试 HUD 共用按字号计算的 1.25 倍基线步进；字形轮廓、
栅格覆盖余量、阴影和至少 0.12 倍字号的留白共同兜底，不依赖字体内置行高。
物量统计保留标题/数值及段落间距，紧凑双列布局使用相同规则；空间不足时仍缩字或紧凑显示。
HUD（含中央显示）在短边 1080、96 DPI 的统一逻辑画布上完成字号、行距和自适应布局，
再按实际画布等比缩放绘制。同一宽高比下，预览面板尺寸、屏幕 DPI 和输出分辨率只影响
栅格清晰度，不改变布局比例；预览窗口实际宽高比改变时才重新适配几何。
预览与导出始终使用该布局。
