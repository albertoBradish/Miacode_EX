# 手序保存与水印

自 2026-12-15 起，手序标记、自动拆解和模拟游玩直接可用。程序不再读取口令凭据。打开谱面或切换渲染模式不会写入标记，模拟游玩的临时动作也不会保存到谱面。

编辑 maidata.txt 时，手序先留在编辑器中。保存含标记的修改前询问是否创建 maidata_sticking.txt。取消后保留草稿。已有同名文件时可以另存，或者打开已有手序谱继续编辑。仅打开原谱、自动保存其他字段或撤销所有标记不会生成副本。

在「首选项 → 高级」开启「显示 Miacode EX 水印」后，预览和导出可显示底部版本水印，默认关闭。普通画面和手序画面都可使用。视频模板中的 allow_hand_order_watermark 为 false 时仅本次导出不显示。此选项与下方的斜向文字水印分别保存。

## 视频导出水印

“首选项 → 高级 → 视频导出水印”可单独启用斜向防盗水印。默认关闭，初始文字为 `Miacode EX`，字号为 48 px。字号可在 16–120 px 之间调整，以视频短边 1080 px 为基准等比缩放。空白文字不绘制，超出画幅的长文字在末尾以省略号收起。

开启后，半透明文字向右上倾斜 30°，交错重复覆盖片头和正片。普通谱面和手序视频均可使用。水印仅写入 MP4 画面。

设置保存在隔离偏好的 `app.video_watermark`。单个和批量导出在启动时记录设置，worker 按任务快照渲染。旧快照缺少此项时视为关闭。CLI 直接导出读取同一份偏好。

## 官方导出策略

按用户同日补充要求，体积与码率功能采用官方 [PR #124](https://github.com/Team-MiaCode/MiaCode/pull/124) 及 [PR #128](https://github.com/Team-MiaCode/MiaCode/pull/128)，核对基线 `e0e9cf2e`。

- 三种策略为画质优先、限制体积、指定码率；编码计划、编码器及配置实现与官方相同，仍优先使用硬件编码器。
- 体积上限是目标值，不是绝对保证。移除本地旧 30/100/200 MB 档、二次重编码、超额成品删除及旧码率预算计算。
- 已有偏好仅按官方规则迁移到画质档，不恢复旧体积行为；独立 PV 选项继续保留。
- CLI 使用 `--rate-mode quality|file_size|bitrate`、`--quality high|standard|small`、`--size-limit-mb 5..1000`、`--video-bitrate 0.1..100`。旧 `--size-preset` 和旧画质参数不再执行。
- worker 使用 `rate_mode`、`quality_level`、`size_limit_mb`、`video_bitrate_kbps`。旧容器格式可以读取当前字段，但包含旧 `preset`、`size_preset`、`target_video_bitrate_mbps` 编码字段的任务明确拒绝，避免无声改变体积预期。
