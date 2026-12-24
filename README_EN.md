# Miacode EX

**Miacode EX is an unofficial community fork maintained independently by albertoBradish.** Team-MiaCode develops the original [MiaCode](https://github.com/Team-MiaCode/MiaCode). Please report EX issues [here](https://github.com/albertoBradish/Miacode_EX/issues).

**2.2.0-ex.25** is based on MiaCode 2.2.0 dev. Edit and preview charts, assign hands, simulate play, manage a chart library, and export two charts in one video.

[中文](README.md) · [Latest release](https://github.com/albertoBradish/Miacode_EX/releases/latest) · [Release source](https://github.com/albertoBradish/Miacode_EX/tree/v2.2.0-ex.25) · [Issues](https://github.com/albertoBradish/Miacode_EX/issues)

## Download 2.2.0-ex.25 for Windows and macOS

Choose **Windows x64** for most Intel and AMD PCs or **Windows ARM64** for Windows on Arm. Choose **macOS ARM64** for a Mac with Apple silicon.

| Platform | Download | Checksum |
|---|---|---|
| Windows x64 | [Download 7z (136.9 MiB)](https://github.com/albertoBradish/Miacode_EX/releases/download/v2.2.0-ex.25/Miacode_EX_2.2.0-ex.25_win_x64.7z) | [SHA-256](https://github.com/albertoBradish/Miacode_EX/releases/download/v2.2.0-ex.25/Miacode_EX_2.2.0-ex.25_win_x64.7z.sha256) |
| Windows ARM64 | [Download 7z (113.9 MiB)](https://github.com/albertoBradish/Miacode_EX/releases/download/v2.2.0-ex.25/Miacode_EX_2.2.0-ex.25_win_arm64.7z) | [SHA-256](https://github.com/albertoBradish/Miacode_EX/releases/download/v2.2.0-ex.25/Miacode_EX_2.2.0-ex.25_win_arm64.7z.sha256) |
| macOS ARM64 · Apple silicon | [Download 7z (127.0 MiB)](https://github.com/albertoBradish/Miacode_EX/releases/download/v2.2.0-ex.25/Miacode_EX_2.2.0-ex.25_mac_arm64.7z) | [SHA-256](https://github.com/albertoBradish/Miacode_EX/releases/download/v2.2.0-ex.25/Miacode_EX_2.2.0-ex.25_mac_arm64.7z.sha256) |

On Windows, extract the entire archive to a writable folder and run `MiaCode.exe` from its root. Before updating, close the app and keep `runtime/`, `exports/`, and `logs/`.

On Apple silicon, extract the archive and open `MiaCode.app`. The macOS app is ad hoc signed and has not been notarized by Apple.

[Release notes](https://github.com/albertoBradish/Miacode_EX/releases/tag/v2.2.0-ex.25) · [All releases](https://github.com/albertoBradish/Miacode_EX/releases)

## What's new in ex.25

### Side-by-side export and synchronized playback

In **Export Video → Output**, enable **Export two charts side by side (A/B)**. A uses the current difficulty. For B, select another difficulty from the same file or import a second `maidata.txt`. Scrub the preview to check both charts and their scores.

| Separate scores · Master and Expert | Combined score · up to 202% |
|:---:|:---:|
| [![Orbit Relay with independent achievement values](docs/images/ex25/duo.png)](docs/images/ex25/duo.png) | [![A and B finish with a combined 202.0000%](docs/images/ex25/combined.png)](docs/images/ex25/combined.png) |

Synchronized previews and dual-chart exports use the main chart’s music and video, with note sounds from all linked charts. Both charts keep their own timing offsets. The export shares A’s intro and time range and supports the original and EX layouts.

### Effect settings

Slide trails, soft judgements and the outer beat background are off by default. Pick a style and intensity for each effect, hover to preview it, and save your choices in a video template. The example uses Ribbon, Glow and Waves triggered by chart activity.

[![Effect settings with live previews of crossing slides](docs/images/ex25/effects-en.png)](docs/images/ex25/effects-en.png)

### Timeline comments

Right-click a beat to add, edit or remove a comment. Hover over the ruler to read the full text. Typing `|Cross` in the chart adds the Cross marker shown below.

[![Break, Cross and Chorus aligned with the corresponding beats](docs/images/ex25/timeline.png)](docs/images/ex25/timeline.png)

## Auto Assign Hands and Simulated Play

In Hand Order mode, select a section or leave the selection empty to process the current difficulty. Press **Ctrl+Alt+H** to assign hands. Existing annotations are preserved. Press **Ctrl+Z** to undo the assignment in one step.

Use Simulated Play to inspect hand movements. When saving a marked chart for the first time, confirm the creation of a separate `maidata_sticking.txt` file. The original `maidata.txt` stays free of hand annotations. The built-in watermark is optional and off by default.

## EX information style

In Preview Settings or Video Export, open **Skin Settings → Information style** and choose **Miacode EX (automatic version)**. The editor matches each difficulty to one of 28 built-in version logos from the original maimai through MAGiCAL. All logos work offline. Choose **Default** to restore the original layout.

These sample frames come from the public build. **16:9** places information on either side of the playfield, **4:3** uses the corners, and **1:1** keeps the logo, BPM and timestamp. Select a frame to open it at full resolution.

[![PRiSM PLUS in 16:9 with chart information, BPM and meter on the left and the version logo, achievement and note counts on the right](docs/images/ex18/prism-plus-16x9.png)](docs/images/ex18/prism-plus-16x9.png)

| 4:3 · PiNK PLUS | 1:1 · BUDDiES |
|:---:|:---:|
| [![PiNK PLUS in 4:3 with chart details and FiNALE RATE in the upper corners](docs/images/ex18/pink-plus-4x3.png)](docs/images/ex18/pink-plus-4x3.png) | [![BUDDiES in 1:1 with the logo, BPM and timestamp](docs/images/ex18/buddies-1x1.png)](docs/images/ex18/buddies-1x1.png) |

### Choose what appears in the video

| Content | Video Export setting |
|---|---|
| Title, difficulty, artist and chart designer | Output → Show chart information |
| Version logo, achievement and note counts | Output → Show object stats |
| BPM, meter, CPS and Mods | Output → More Display Options |
| Timestamp | Visual Settings → Show bottom-left timestamp |

**Missing logo?** Select an EX style and enable **Show object stats**. This switch also controls the logo in single-chart square videos, which omit the achievement and count table.

**Unexpected version?** Automatic detection reads the `version` field in `&metadata` first, then `&version`. For example, `&version=maimai PiNK PLUS` selects the logo in the 4:3 example. When neither field identifies a version, the editor infers the earliest version that supports the notes in that difficulty.

You can also pin one of 15 styles from DX through MAGiCAL. The judgment line and **Achievement display** have separate settings. **Auto detect** shows FiNALE RATE through FiNALE and DELUXE RATE from DX onward.

## Selection & editing

1. **Line navigation and selection playback.** Jump from line numbers and pause, including blank/comment lines; play selections with note lead-in and long-note tails.
2. **Linked object selection.** Synchronize source, timeline, and preview selections; Shift-select visible objects, with separate Slide heads and tracks.
3. **Non-contiguous object editing.** Apply copy, cut, delete, and existing transforms to selected note objects without changing intervening notes; undo each operation.
4. **Context-aware note clipboard.** Preserve BPM, subdivisions, HS, meter, and rests; align pasted fragments and restore the destination timing context.

## Timeline enhancements

5. **Continuous zoom.** Zoom continuously with Alt+wheel while retaining existing custom shortcuts.
6. **Independent note size.** Enlarge note symbols up to 300%, independently of the time scale.
7. **Vertical timeline.** Place it beside either edge of the editor, choose falling or rising flow, and keep the playhead near the corresponding edge.
8. **Four lane orders.** Choose 12345678, 56781234, 87654321, or 43218765.

## Workspace controls

9. **Docking and tab groups.** Rearrange and group panels without adding duplicate headings to single panels.
10. **More detachable panels.** Manage the editor, outline, timeline, syntax, and Muri panels independently, including visibility and floating windows.
11. **Named layouts.** Save, switch, and reset named workspaces, with layout presets in one menu.
12. **Workspace shortcuts.** Open Workspace with Alt+W; maximize or restore the active panel with the backtick key.

## Visual aids & rendering

13. **Measure guides.** Choose automatic detection, custom beats per measure, or source line starts.
14. **Slide judgement skeletons.** Display judgement regions for chained Slides and WiFi branches.
15. **Slide judgement timing.** Reveal tracks by the earliest Perfect instant, with an option to start the gradient at the head regardless of the launch beat.
16. **Debug rendering and layer controls.** Add black-background debug rendering and no-guide mode, with debug settings isolated from normal rendering.

## Preview information & metadata

17. **Additional HUD information.** Toggle BPM, CPS, meter, and mods independently, with arbitrary-aspect preview layouts.
18. **CPS and cleaner previews.** Count simultaneous Touch groups once in CPS and remove duplicated object statistics from the editor canvas.
19. **Advanced metadata forms.** Enable advanced metadata in Preferences → Advanced to edit IDs, version, level constants, demo windows, dates, and creator comments in dedicated fields.
20. **DX score-loss allowances.** Calculate SSS/SSS+ budgets and Tap Great allowances, including Break details and EX constraints.

## Drop & pressure analysis

21. **Drop recommendations.** Analyze audio and chart data to suggest preview regions.
22. **Manual region editing.** Adjust regions, set them from source selections, clear them, and undo or redo edits.
23. **Persistent regions.** Save regions in maidata, prioritize manual choices, and share them across markers, intros, and export ranges.
24. **Seekable pressure heatmap.** Estimate movement, context, and sustained effort; keep rests at zero and click or drag to seek.

## Video export enhancements

25. **Video templates.** Save, apply, rename, import, and export .miatemplate files with legacy JSON compatibility.
26. **Size and bitrate control.** Choose quality, target file size or bitrate and toggle PV independently.
27. **More resolutions.** Add 360p, 480p, 540p, and 4K across the existing export aspect ratios.
28. **Chart-preview intro.** Place the information card beside the chart, inherit normal preview backgrounds, and hide editing overlays.

## Covers & BPM tools

29. **Multiple companion covers.** Combine built-in, saved, and layout presets; batch output defaults to the current chart directory.
30. **Cover text effects.** Add configurable outlines and shadows, including color, width, opacity, blur, and offsets.
31. **BPM import and application.** Import audio-time lists or empty maidata, preview the result, preserve note timing, and undo changes.
32. **Three BPM export formats.** Preview, copy, or save ordered BPM values, audio-time lists, and empty maidata.

## Editing workflow safeguards

33. **Automatic formatting and backups.** Enable automatic formatting in Preferences → Editor to format charts on first open, when packaging a ZIP, or when rendering. Originals are backed up in `.autosave`.
34. **Empty-difficulty warning.** Warn before ZIP packaging charts with empty difficulties; default to Cancel, with a preference to disable the warning.
35. **Spacebar guard.** Use a single press for playback; triple-press to unlock text spaces and relock when focus leaves the editor.
36. **Low-performance mode.** Prioritize basic 60 Hz preview and reduce effects and automatic timeline updates during playback.

## Automation & reliability

37. **Better command line.** Run statistics, video, cover, and BPM tasks with JSON requests and progress output.
38. **Isolated runtime data.** Keep settings, caches, sessions, and logs separate from upstream MiaCode and HandOrder.
39. **Fox rhythm animation.** Blink and nod outside Drop regions; dance with closed eyes during Drop, with smooth transitions.
40. **Export and save fixes.** Fix lost final frames and CRLF save checks; preserve existing output on failure or cancellation.

<details>
<summary>Earlier feature overview</summary>

![Miacode EX updates](resources/demos/better11/updates-overview.png)

</details>

## Use

Enable command-line integration in Preferences → Advanced to install `miacode-ex` and its `better-miacode` alias. Automatic chart formatting, advanced metadata, and low-performance mode are off by default. The spacebar guard and empty-difficulty warning are on by default.

Preview supports arbitrary aspect ratios. Video presets remain 1:1, 4:3, and 16:9; command-line video width must be at least its height. Pressure is an estimate, not an official level constant.

Check complex handoffs before relying on the proposed sequence.

## License

Based on Team-MiaCode/MiaCode; this is not an official Team-MiaCode release. Code uses GPLv3. See `LICENSE`, `THIRD_PARTY_NOTICES.md`, and `ACKNOWLEDGEMENTS.md` for licenses and credits.
