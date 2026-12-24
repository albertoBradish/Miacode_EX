# Slide 判定时值与亮度补间

## 功能

画面选项中的“显示 Slide 判定时值”默认关闭。打开后，从谱面 star 头拍立即开始，将低亮轨迹沿真实美术路径按弧长匀速恢复为正常亮度。尚未判定消失的轨迹在最早可获得 Perfect 的时刻恰好恢复正常亮度。默认从 star 头拍开始时，初始等待计入动画时长；原引导星星仍按谱面时序移动。

普通、Each、BREAK 及第三方皮肤保留原材质和透明轮廓；低亮为正常 RGB 的 25%，不降低轨迹 alpha。亮度补间附加在当前渲染模式保留下来的轨迹上，照常复用常规擦除、逐区消失以及无理检测的实际判定完成时间。已消失区域不因补间重新出现。关闭开关恢复原渲染。新功能不改变音符判定、正解音、SFX 或无理检测策略。

Hand Order 版本中，低亮与补间作用于原有手序染色之后的 RGB；手别、换手点、WiFi 双扇区裁剪和透明度保持不变。启动拍依据原生时间和起点识别，不受手序标注或自动推断结果影响。

视频导出提供独立开关，默认取预览值，导出试听结束后恢复预览值。设置通过导出快照传给 worker。缺少新字段的旧快照默认关闭。

预览设置与普通视频导出共用“特效设置”页，其中“星星时间”提供“始终从头拍渐变”，默认关闭。开启后，无论是否有启动拍，轨迹都从原 star 头拍开始渐亮，在最早 Perfect 时全亮。若头拍时已进入 Perfect，则在头拍直接全亮。此时“有启动拍时从启动拍开始”暂时不可用，关闭强制渐变后恢复之前的选择。关闭“显示 Slide 判定时值”时，两项都不生效，选择保留。

模板使用布尔字段 `slideTimingAlwaysGradient`，预览偏好和视频快照使用 `slide_timing_always_gradient`。缺少该字段时按关闭处理。旧版“从头拍全亮”字段不启用渐变。

“有启动拍时从启动拍开始”默认关闭，只在亮度辅助开启时生效。开启后，以正式起滑时刻、同一起点 A 区上的 star、tap、hold 头、A 区 touch（含可解析的 A 区 touch hold）作为启动拍。没有匹配时仍从原 star 头拍开始。隐藏头、mine、hold 尾或已经按住的 hold 本体不作为启动拍。时间匹配只容忍浮点计算误差（1 微秒），不采用无理检测的宽松碰撞窗口。

未开启“始终从头拍渐变”时，若匹配到启动拍且最早 Perfect 已到达，整条轨迹沿用游戏设置的原生淡入，包括恰好在启动拍全亮的情况。星头被击打前也按原生透明度绘制。该规则对两种补间起点都生效，替代旧的“启动拍前已进入 Perfect 时，从头拍全亮”子选项。

片段导出的启动拍索引来自完整谱面，与范围内实际绘制的音符列表分开保存；范围之外的候选不会因画面裁剪而丢失。

## 计算

`h` 为头拍，`s` 为起滑，`e` 为几何终点，末段移动时长为 `D_last`，末段形状系数为 `p_last`：

```text
T = D_last × (1-p_last)
c = e-T
开启“始终从头拍渐变”时，忽略启动拍匹配
a = 匹配的启动拍时刻（开启从启动拍开始时），否则为 h
若匹配了启动拍且 PerfectStart ≤ 启动拍（容许 1 纳秒舍入差），沿用原生淡入
否则：b = max(a, PerfectStart)
u(t) = clamp((t-a)/(b-a), 0, 1)  （b>a）
恢复正常亮度的路径长度 = 整条路径弧长 × u(t)
```

单段时 `D_last=e-s`。fes 链使用末段时长计算最终 `c`；亮度按整条累计弧长推进，接点不重置。无头 slide 使用虚拟头拍 `h`。同头分叉各自独立计算。

普通 slide 的参考 Perfect 窗口，`F=1/60 秒`：

```text
H = min(36F,14F+T/4)
PerfectStart = c-max(17F,H)
PerfectEnd = c+H
```

`c` 保留为尾判正解基准，补间终点改用 Perfect 窗口起点 `PerfectStart`。如果该时刻不晚于所选起点 a，则在 a 直接全亮，a 之前保持低亮；不计算零或负时长除法。计算不依赖 Muri 的放宽窗口、24 小时过期或自身收束兜底。WiFi 保留当前资料的独立对称参考窗口 `c±H`；其额外 Fast 区间尚待机台核实，不宣称为所有版本机台规范。BREAK 不设特殊细分区间。

形状系数沿用内嵌 `slide_data.json`，不是按屏幕 A 区碰撞重算。系数与几何入 A 边界有偏差时，以尾判系数为准。系数缺失、非有限时间、无有效弧长或 `c≤h` 时跳过辅助轨迹，并通过 Runtime 调试日志报告，不生成瞬间补间。

## 渲染与缓存

`core/chart/SlideJudgementTiming` 提供纯时间模型。`core/scene/PreviewSlideTiming` 在 prepared scene cache 中保存箭头的累计弧长投影与切线。方向用于区分同路折返；对位置及方向均重合的多圈路径，按完整箭头先后顺序做单调弧长匹配，避免最近点落在另一圈。匹配结果保留真实几何弧长，不用箭头下标代替距离。启动拍候选索引在场景缓存重建时一次生成。

GPU 在每个原皮肤图元内按弧长前沿连续调节亮度，使用屏幕导数抗锯齿。到达 `b` 时，当前仍可见的所有图元（包括美术外伸部分）全部恢复正常亮度。轨迹是否可见由原判定擦除链路决定，补间不另建轨迹生命周期。正常和低亮图元共享纹理与批次，不逐帧生成染色图片。

预览、OpenGL 和 D3D11 导出共用场景状态，按显式 chart time 采样。seek、倍速和片段首帧不依赖先前播放历史。视频帧率仅影响可见帧，不对 `b` 取整。

## 星星淡入时间

游戏设置使用 −1.0 至 +1.0，步长 0.1。负值提前、正值延后滑条轨迹的出现。零值复用原生淡入曲线。预览、WiFi、BREAK 闪光、判定骨架及视频导出使用同一组时间。普通星头的流速和引导星的移动继续由谱面控制。

SEGA 的[公开玩法说明](https://maimai.sega.com/play/howto/)区分星头、箭头和移动引导星。玩家的[机台设置记录](https://titan-np.hatenablog.com/entry/2024/12/12/191015)说明正值延后显示，并提到 BPM 对读谱的影响。[玩家对最大档的说明](https://www.reddit.com/r/maimai/comments/1jw6zfh/)给出 +1.0 为一拍。本实现在普通谱面上按一拍线性插值，对自定义等待时间按该条的实际等待时长计算。尚无 SEGA 公布的逐帧换算表，特殊等待和极端档位需要机台对照。

## CLI

```text
miacode-ex stats --chart maidata.txt --slide-judgement-timing --slide-timing-always-gradient --json
miacode-ex export video --chart maidata.txt --output movie.mp4 --slide-judgement-timing --slide-timing-always-gradient
```

--slide-timing-always-gradient 优先于 --slide-timing-from-launch-beat。结构化请求使用同名布尔字段（去掉前缀 --）。启用渐变时，usesLaunchBeat 和 fullBrightFromHead 均为 false。

stats 的 slideJudgementTimings 提供形状、源位置、Perfect 窗口和亮度起止时间。沿用原生淡入的条目返回 fullBrightFromHead=true，亮度时间按默认流速、零淡入偏移计算。usesLaunchBeat 表示启用了从匹配启动拍开始补间。所有绝对时刻统一应用 &first 一次。

## 验证入口

- `preview_slide_timing_spec`：全 616 条形状、fes 尾判、快速/零等待、窗口上限、折返投影、缓存、精确终点、缺数据处理；启动拍前/恰好/之后进入 Perfect 的分支、淡入滑条的 21 档时间、缓存和三种渲染模式擦除。
- `video_export_visual_aids_spec`：新开关快照、旧快照、用户设置复制、两个导出后端的显式帧状态。
- `miacode_slide_timing_render --skin <目录> --output <目录> --backend opengl|d3d11`：真实 QSG 图元截图，验证 `b` 处剩余轨迹与正常材质逐像素一致、后续擦除一致及 seek 重放一致。

机台入判前导、WiFi 容错与大 V 开头 fes 的跳区特例仍属于单独研究；本功能不模拟这些输入队列行为。
