# 手序拆解导出与发布资料

在视频导出的「Miacode EX」中勾选「导出手序拆解」，即可为当前已标注的难度选择输出文件夹。一次导出依次生成 P1「简洁手序版」和 P2「样式版」，并附一份 ZIP。两段视频使用相同谱面、音轨和导出区间。

ZIP 命名为 `【曲名】 【难度】 【定数】 【手序拆解】.zip`，例如 `【Song】 【ReMaster】 【13.9】 【手序拆解】.zip`。定数取对应难度的 `&level_constant_N`，也接受 `&lv_N` 中明确填写的旧式定数。缺失定数时显示「未标注」。

ZIP 收入当前难度的 `maidata_sticking.txt`、关联音轨、曲绘、PV 和已有的对应拆分信息。导出的谱面写入 `&sticking_designer=` 和 `&sticking_time=`。前者取「高级 → Miacode EX」的「拆解人」，默认 `albertoBradish`，后者使用本机日期和 UTC 偏移，例如 `2026/12/10, UTC-8`。

P1 使用基础判定线并关闭信息样式、无理检测、小节线和 Slide 时值显示。P2 根据谱面版本选择信息样式与边框，并按无理预检结果选择渲染模式。两段视频均关闭片头和手序版本水印。

内置视频模板依次为 `templates/hand-order-simple.miatemplate` 和 `templates/hand-order-styled.miatemplate`。专用 ZIP 可用 `chart_library_spec --hand-order-zip` 验证。
