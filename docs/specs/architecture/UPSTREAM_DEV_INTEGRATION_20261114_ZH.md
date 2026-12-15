# 官方 dev 兼容性合并（2026-11-14）

基线：统一内部 `2b5fb799`，官方 dev `e0e9cf2e`。通过真实双亲 merge 整合历史，不采用保留整树的合并策略。

## 已合并功能去重

- #109 尾帧修复、#111 封面文字效果与原提交 stable patch-id 一致，保留单一实现。
- #117 关闭而未直接合并；采用 #124 的官方编码策略重写，保留内部 CLI、模板和旧配置的读取兼容。
- #113、#116、#118 尚开放，本地键位顺序、导出模板、对象编辑保留。
- #110、#112、#114、#115 已关闭但未直接合并，本地对应能力保留。

## 冲突逐项处理

| 文件 | 处理 |
|---|---|
| `cmake/devtools/specs/ui.cmake` | 保留隔离测试所需平台翻译源。 |
| `resources/shortcuts.json` | 采用官方空格播放注册，保留本地移除 Alt 显示反转的约定。 |
| `src/app/runtime/editor/EditorDisplay.cpp` | 采用完整补全配置对象；不恢复系统 QSettings 迁移。 |
| `src/app/runtime/export/ExportSnapshot.cpp` | 采用官方 encoding；保留 includePv、手序及模拟游玩快照。 |
| `src/app/runtime/media/MediaTools.cpp` | 采用官方异步任务与取消；保留 RuntimePaths 临时目录。 |
| `src/app/runtime/shell/ShellHost.cpp` | 采用官方命令作用域，移除重复硬编码空格；保留禁用单按 Alt 激活菜单。 |
| `src/app/ui/Main.qml` | 合并输入上下文与内部手序快捷键条件。 |
| `src/app/ui/chrome/MainMenuCommands.qml` | 保留规范化、选区播放及官方查找能力。 |
| `src/app/ui/chrome/ShortcutBindings.qml` | 保留内部手序快捷键门控，接入官方预览快捷键组件。 |
| `src/app/ui/editor/EditorPane.qml` | 保留本地元数据对话框，整合官方补全与输入上下文。 |
| `src/app/ui/export/CoverExportPage.qml` | 采用官方调色板。 |
| `src/app/ui/export/ExportSession.cpp` | 采用官方码率策略和统一估算，保留手序、模板、封面及 PV 开关。 |
| `src/app/ui/export/ExportSession.h` | 公开官方 encoding 属性并保留本地 PV、手序与模板属性。 |
| `src/app/ui/layout/MainSplitView.qml` | 保留可停靠布局和模拟游玩面板，补齐分离窗口预览快捷键。 |
| `src/app/ui/layout/MainView.qml` | 采用官方编辑命令上下文，保留规范化、选区播放、分数与 BPM 工具。 |
| `src/app/ui/preferences/PreferencesModel.cpp` | 保留性能设置回调与半角输入配置。 |
| `src/export/cover_export/CoverLayoutModel.h` | 采用官方字体测量说明及旋转模型。 |
| `src/export/video_export/VideoExportAudioRenderPlan.cpp` | 采用官方共享时长算法；旧时长函数仅转发。 |
| `src/export/video_export/VideoExportController.h` | 官方 encoding 取代旧枚举，保留独立 PV 字段。 |
| `src/export/video_export/VideoExportEstimateHistory.cpp` | 采用官方估算历史字段，保留隔离存储。 |
| `src/export/video_export/VideoExportPreparedTask.cpp` | 采用官方编码计划；保留 PV 开关、手序预览及实际文件大小校验。 |
| `src/export/video_export/VideoExportRuntimePolicy.cpp` | 删除重复旧码率策略计算。 |
| `src/export/video_export/VideoExportRuntimePolicy.h` | 删除重复旧枚举和策略接口。 |
| `src/export/video_export/VideoExportSettings.cpp` | 统一迁移旧体积档、整数档、自定义码率；保留模板与手序字段。 |
| `src/export/video_export/VideoExportSnapshot.cpp` | 使用与偏好相同的旧格式迁移，保留手序及 PV。 |
| `src/export/video_export/VideoExportSnapshot.h` | 使用官方 encoding 并保留 PV。 |
| `src/intro/qml/CoverComposer.qml` | 采用官方旋转及软件后端阴影兼容实现，避免重复指针事件。 |
| `src/media_tools/net/NetResourceOperation.cpp` | 合并诊断 includes；保留私有运行目录。 |
| `src/tools/ui/CoverExportSessionSpec.cpp` | 保留合成工作区和隔离运行根；合并官方封面测试。 |
| `src/tools/video_export/VideoExportRuntimePolicySpec.cpp` | 更新为官方策略表示，保留模板、旧配置和 worker 往返验证。 |
| `translations/en_US.ts` | 按 message id 合并；保留内部独有文案，官方新增/修改文案只保留一份。 |
| `translations/ja_JP.ts` | 同上。 |
| `translations/zh_CN.ts` | 同上。 |

## 自动合并后的补充适配

- 官方输入上下文识别本地停靠面板的所属主窗口；浮动面板和分离预览各自装配预览快捷键，普通文本输入仍优先接收字符。
- 官方新策略保留所选分辨率；旧 30/100/200 MB 档迁为体积策略，旧 custom/compact 档迁为指定码率。独立 PV 选择优先于旧隐式默认值。
- 文件大小修正使用官方 planVideoRate 的预算与码率，不再维护第二套初始编码预算。
- 保留 Stage A 已确认的显式暂停显示设置，不重新引入 Alt 按住反转。
- #130 恢复标记领取修复、#129 下载重试、#120 媒体任务调度及音频包络完整纳入；恢复目录和临时目录继续隔离。

验证与安装结果以工作区 `exports/upstream_compatibility_20261114/` 的最终回执为准。未完成前不覆盖固定测试安装。

## 验证

- Windows x64 Release 构建通过，并行上限 4；19 项聚焦测试全部通过。
- 覆盖主窗口、分离预览及所属浮动窗口的实际焦点快捷键；导出页、模板、旧参数迁移、worker 快照、尾帧、封面图层、补全、手序工具、谱库和隔离路径。
- 合成谱面启动实际应用成功，已观察到 `ui/start_ok`，无 QML ReferenceError/TypeError/绑定循环；不是人工交互验收。
- 内部自动手序算法、RuntimePaths、根启动器、拆解模式菜单与三个步骤门控逐文件核对保留。
- 回归还补齐导出页原有判定时序父子选项，并让手序工具测试等待按钮完成布局后再点击。
- 未执行 macOS/ARM64 构建，未修改公开 fork 或上游仓库。

归档实测另发现官方 v2 快照拒绝旧 v1 请求。已增加 v1→v2 读取兼容并统一迁移编码字段；未知协议继续拒绝。新增旧协议回归通过，构建程序的五组实际视频导出与解码通过，最终仍需对包内启动器再次验证。
