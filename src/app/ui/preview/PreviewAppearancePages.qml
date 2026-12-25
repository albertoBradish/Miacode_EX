import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MiaCode.UI

// Shared 视频 / 玩法 / 皮肤 form. Preview Settings and the export page both
// host this and write the same PreviewSettingsModel.
AppTabPages {
    id: root

    required property var previewSettings
    property var structure: null
    property var dropSource: structure
    property var workbenchSettings: null
    property var comparisons: null

    readonly property var values: root.previewSettings ? root.previewSettings.values : ({})
    readonly property var labels: root.previewSettings ? root.previewSettings.labels : ({})

    function put(key, value) {
        if (root.previewSettings)
            root.previewSettings.setValue(key, value)
    }

    component EffectRow: ColumnLayout {
        id: row
        required property string group
        required property string title
        required property var options
        readonly property var setting: root.values.effects?.[group] ?? ({})
        readonly property bool expanded: setting.enabled === true
        readonly property int strength: setting.intensity ?? 70
        Layout.fillWidth: true
        spacing: Theme.settingsRowSpacing

        function change(field, value) {
            const patch = {}
            patch[field] = value
            root.previewSettings.setEffect(row.group, patch)
        }

        GridLayout {
            Layout.fillWidth: true
            columns: width >= toggle.implicitWidth + 330 ? 2 : 1
            columnSpacing: 22
            rowSpacing: 4
            AppSwitch {
                id: toggle
                objectName: "effectToggle_" + row.group
                Layout.minimumWidth: implicitWidth
                sectionTitle: true
                indicatorOnRight: false
                text: row.title
                checked: row.expanded
                onToggled: row.change("enabled", checked)
            }
            LabeledSlider {
                objectName: "effectIntensity_" + row.group
                visible: row.expanded
                label: qsTrId("effects.strength")
                labelWidth: Math.min(78, Math.ceil(labelMetrics.width) + 4)
                value: row.strength
                onMoved: function(v) { row.change("intensity", Math.round(v)) }
                TextMetrics {
                    id: labelMetrics
                    text: qsTrId("effects.strength")
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.uiFontSize
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: row.expanded && row.options.length > 0
            spacing: 8
            Repeater {
                model: row.options
                delegate: AbstractButton {
                    id: tile
                    required property int index
                    required property string modelData
                    readonly property bool selected: (row.setting.style ?? 0) === index
                    objectName: "effectStyle_" + row.group + "_" + index
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.minimumWidth: 0
                    implicitHeight: 102
                    padding: 3
                    hoverEnabled: true
                    Accessible.name: row.title + " " + modelData
                    Accessible.role: Accessible.RadioButton
                    Accessible.checked: selected
                    onClicked: row.change("style", index)
                    background: Rectangle {
                        color: Theme.colors.background.surface
                        radius: Theme.controlRadius
                        border.width: tile.selected || tile.visualFocus ? 2 : 1
                        border.color: tile.selected || tile.visualFocus ? Theme.colors.accent.primary
                                    : tile.hovered ? Theme.colors.border.control : Theme.colors.border.normal
                    }
                    contentItem: ColumnLayout {
                        spacing: 0
                        Rectangle {
                            id: crop
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            color: "#101924"
                            clip: true
                            Loader {
                                id: thumb
                                active: tile.visible && !!root.previewSettings?.effectRuntime
                                source: Qt.resolvedUrl("EffectThumbnail.qml")
                                width: Math.max(174, Math.min(352, crop.width * (row.group === "trail" ? 1.32 : 1.5)))
                                height: width
                                x: Math.round((crop.width - width) / 2)
                                y: Math.round(crop.height / 2 - height * (row.group === "trail" ? 0.5 : 0.09))
                                onLoaded: {
                                    item.sourceRuntime = Qt.binding(() => root.previewSettings.effectRuntime)
                                    item.sample = Qt.binding(() => ({
                                        group: row.group, style: tile.index, intensity: row.strength,
                                        interval: row.setting.interval ?? 1
                                    }))
                                    item.animating = Qt.binding(() => tile.hovered || tile.visualFocus)
                                }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.max(26, implicitHeight + 4)
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            text: tile.modelData
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.uiFontSize
                            font.weight: tile.selected ? Font.DemiBold : Font.Normal
                            color: tile.selected ? Theme.colors.accent.primary : Theme.colors.text.primary
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }

    function flowSpeedLabel(speed) {
        const oneDecimal = Math.round(speed * 10) / 10
        return Math.abs(speed - oneDecimal) < 0.001 ? speed.toFixed(1) : speed.toFixed(2)
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: false
        Layout.alignment: Qt.AlignTop
        spacing: Theme.settingsRowSpacing

        LabeledSlider {
            objectName: "previewBrightnessOuterSlider"
            label: root.labels.brightnessOuter || ""
            from: 0
            to: 100
            value: root.values.brightnessOuter || 0
            onMoved: function(v) { root.put("brightnessOuter", Math.round(v)) }
        }
        LabeledSlider {
            objectName: "previewBrightnessInnerSlider"
            label: root.labels.brightnessInner || ""
            from: 0
            to: 100
            value: root.values.brightnessInner || 0
            onMoved: function(v) { root.put("brightnessInner", Math.round(v)) }
        }
        LabeledSlider {
            objectName: "previewLayoutSquareScaleSlider"
            label: root.labels.layoutSquareScale || ""
            from: root.values.layoutSquareScaleMin || 50
            to: root.values.layoutSquareScaleMax || 100
            stepSize: root.values.layoutSquareScaleStep || 5
            value: root.values.layoutSquareScale || 95
            onMoved: function(v) { root.put("layoutSquareScale", Math.round(v)) }
        }
        LabeledCombo {
            objectName: "previewScaleModeCombo"
            label: root.labels.scaleMode || ""
            options: root.previewSettings ? root.previewSettings.scaleModeOptions : []
            currentValue: root.values.scaleMode
            onPicked: function(value) { root.put("scaleMode", value) }
        }

        AppSwitch {
            objectName: "previewSmoothBrightnessSwitch"
            text: root.labels.smoothBrightness || ""
            checked: root.values.smoothBrightness === true
            onToggled: root.put("smoothBrightness", checked)
        }
        AppSwitch {
            objectName: "previewShowTimestampSwitch"
            text: root.labels.showTimestamp || ""
            checked: root.values.showTimestamp === true
            onToggled: root.put("showTimestamp", checked)
        }
        AppSwitch {
            objectName: "previewForceLabeledJudgeLineSwitch"
            text: root.labels.forceLabeledJudgeLineWhenPaused || ""
            checked: root.values.forceLabeledJudgeLineWhenPaused === true
            onToggled: root.put("forceLabeledJudgeLineWhenPaused", checked)
        }
        AppSwitch {
            objectName: "previewShowDebugInfoSwitch"
            text: root.labels.showDebugInfo || ""
            checked: root.values.showDebugInfo === true
            onToggled: root.put("showDebugInfo", checked)
        }

        SettingsSection {
            Layout.fillWidth: true
            title: "Miacode EX"

            LabeledCombo {
                visible: !!root.structure
                label: qsTrId("preview.heatmap")
                options: [
                    { value: "overlay", label: qsTrId("preview.heatmap_overlay") },
                    { value: "youtube", label: qsTrId("preview.heatmap_youtube") },
                    { value: "off", label: qsTrId("preview.heatmap_off") }
                ]
                currentValue: root.structure?.heatmapStyle ?? "off"
                onPicked: value => root.structure.heatmapStyle = value
            }
            AppSwitch {
                objectName: "previewNoteStatisticsSwitch"
                visible: !!root.workbenchSettings
                text: qsTrId("preview.show_note_statistics")
                checked: root.workbenchSettings?.previewNoteStatisticsVisible !== false
                onToggled: root.workbenchSettings.previewNoteStatisticsVisible = checked
            }
            AppSwitch {
                objectName: "previewShowBpmHudSwitch"
                text: root.labels.showBpmHud || ""
                checked: root.values.showBpmHud === true
                onToggled: root.put("showBpmHud", checked)
            }
            AppSwitch {
                objectName: "previewShowCpsHudSwitch"
                text: root.labels.showCpsHud || ""
                checked: root.values.showCpsHud === true
                onToggled: root.put("showCpsHud", checked)
            }
            AppSwitch {
                objectName: "previewShowMeterHudSwitch"
                text: root.labels.showMeterHud || ""
                checked: root.values.showMeterHud === true
                onToggled: root.put("showMeterHud", checked)
            }
            AppSwitch {
                objectName: "previewShowModsHudSwitch"
                text: root.labels.showModsHud || ""
                checked: root.values.showModsHud === true
                onToggled: root.put("showModsHud", checked)
            }
            AppSwitch {
                objectName: "previewTouchPadAuthoringSwitch"
                text: root.labels.touchPadAuthoringShortcut || ""
                checked: root.values.touchPadAuthoringShortcut === true
                onToggled: root.put("touchPadAuthoringShortcut", checked)
            }
            AppSwitch {
                objectName: "previewShowStageMediaWhenPausedSwitch"
                text: qsTrId("preview.show_stage_media_when_paused")
                checked: root.values.showStageMediaWhenPaused === true
                onToggled: root.put("showStageMediaWhenPaused", checked)
            }
            AppSwitch {
                objectName: "synchronizeComparisonPreviews"
                visible: !!root.comparisons
                text: qsTrId("preview.comparison.sync")
                checked: root.comparisons?.synchronize ?? true
                onToggled: root.comparisons.synchronize = checked
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: false
        Layout.alignment: Qt.AlignTop
        spacing: Theme.settingsRowSpacing

        LabeledSlider {
            objectName: "previewTapFlowSpeedSlider"
            label: root.labels.tapFlowSpeed || ""
            from: root.values.flowSpeedMin || 0
            to: root.values.flowSpeedMax || 12
            stepSize: root.values.flowSpeedStep || 0.25
            value: root.values.tapFlowSpeed || 0
            suffix: ""
            decimals: 2
            readout: root.flowSpeedLabel(root.values.tapFlowSpeed || 0)
            onMoved: function(v) { root.put("tapFlowSpeed", v) }
        }
        LabeledSlider {
            objectName: "previewTouchFlowSpeedSlider"
            label: root.labels.touchFlowSpeed || ""
            from: root.values.flowSpeedMin || 0
            to: root.values.flowSpeedMax || 12
            stepSize: root.values.flowSpeedStep || 0.25
            value: root.values.touchFlowSpeed || 0
            suffix: ""
            decimals: 2
            readout: root.flowSpeedLabel(root.values.touchFlowSpeed || 0)
            onMoved: function(v) { root.put("touchFlowSpeed", v) }
        }
        LabeledCombo {
            objectName: "previewSlideStackOrderCombo"
            label: root.labels.slideEarlierOnTop || ""
            options: root.previewSettings ? root.previewSettings.slideStackOrderOptions : []
            currentValue: root.values.slideEarlierOnTop
            onPicked: function(value) { root.put("slideEarlierOnTop", value) }
        }
        LabeledCombo {
            objectName: "previewCenterDisplayCombo"
            label: root.labels.centerDisplay || ""
            options: root.previewSettings ? root.previewSettings.centerDisplayOptions : []
            currentValue: root.values.centerDisplay
            onPicked: function(value) { root.put("centerDisplay", value) }
        }
        LabeledCombo {
            objectName: "previewTapJudgeTextDistanceCombo"
            label: root.labels.tapJudgeTextDistance || ""
            options: root.previewSettings ? root.previewSettings.tapJudgeTextDistanceOptions : []
            currentValue: root.values.tapJudgeTextDistance
            onPicked: function(value) { root.put("tapJudgeTextDistance", value) }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                font.family: Theme.uiFont
                font.pixelSize: Theme.uiFontSize
                Layout.preferredWidth: 120
                text: root.labels.judgeEffect || ""
                color: Theme.colors.text.secondary
                wrapMode: Text.WordWrap
            }
            Repeater {
                model: root.previewSettings ? root.previewSettings.judgeEffectOptions : []
                delegate: AppCheckBox {
                    required property var modelData
                    text: modelData.label
                    checked: root.values[modelData.value] === true
                    onToggled: root.put(modelData.value, checked)
                }
            }
            Item { Layout.fillWidth: true }
        }

    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: false
        Layout.alignment: Qt.AlignTop
        spacing: Theme.settingsRowSpacing

        RowLayout {
            Layout.fillWidth: true
            Text {
                font.family: Theme.uiFont
                font.pixelSize: Theme.uiFontSize
                text: qsTrId("dialog.render_settings.video.skin")
                color: Theme.colors.text.secondary
                Layout.preferredWidth: 120
            }
            AppComboBox {
                id: previewSkinCombo
                objectName: "previewSkinCombo"
                Layout.fillWidth: true
                model: root.previewSettings ? root.previewSettings.skinOptions : []
                textRole: "label"
                currentIndex: root.previewSettings ? root.previewSettings.skinIndex : -1
                Accessible.name: qsTrId("dialog.render_settings.video.skin")
                onActivated: if (root.previewSettings) root.previewSettings.skinIndex = currentIndex
            }
            AppButton {
                text: qsTrId("dialog.skin_settings.open_directory")
                onClicked: if (root.previewSettings) root.previewSettings.openSkinDirectory()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Text {
                font.family: Theme.uiFont
                font.pixelSize: Theme.uiFontSize
                text: qsTrId("dialog.skin_settings.chart_effect")
                color: Theme.colors.text.secondary
                Layout.preferredWidth: 120
            }
            AppComboBox {
                id: previewSkinJudgeEffectCombo
                objectName: "previewSkinJudgeEffectCombo"
                Layout.fillWidth: true
                model: root.previewSettings ? root.previewSettings.skinJudgeEffectOptions : []
                currentIndex: root.previewSettings ? root.previewSettings.skinJudgeEffectIndex : 0
                Accessible.name: qsTrId("dialog.skin_settings.chart_effect")
                onActivated: if (root.previewSettings) root.previewSettings.skinJudgeEffectIndex = currentIndex
            }
        }

        LabeledCombo {
            objectName: "previewFireworkStyleCombo"
            label: root.labels.fireworkStyle || ""
            options: root.previewSettings ? root.previewSettings.fireworkStyleOptions : []
            currentValue: root.values.fireworkStyle ?? 0
            onPicked: function(value) { root.put("fireworkStyle", value) }
        }
        LabeledSlider {
            objectName: "previewFireworkBrightnessSlider"
            label: root.labels.fireworkBrightness || ""
            from: 50
            to: 120
            value: root.values.fireworkBrightness ?? 100
            onMoved: function(v) { root.put("fireworkBrightness", Math.round(v)) }
        }

        RowLayout {
            Layout.fillWidth: true
            Text {
                font.family: Theme.uiFont
                font.pixelSize: Theme.uiFontSize
                text: qsTrId("dialog.render_settings.gameplay.judge_line")
                color: Theme.colors.text.secondary
                Layout.preferredWidth: 120
            }
            AppComboBox {
                id: previewOutlineCombo
                objectName: "previewOutlineCombo"
                Layout.fillWidth: true
                model: root.previewSettings ? root.previewSettings.outlineOptions : []
                textRole: "label"
                currentIndex: root.previewSettings ? root.previewSettings.outlineIndex : 1
                Accessible.name: qsTrId("dialog.render_settings.gameplay.judge_line")
                onActivated: if (root.previewSettings) root.previewSettings.outlineIndex = currentIndex
            }
            AppButton {
                text: qsTrId("dialog.skin_settings.open_directory")
                onClicked: if (root.previewSettings) root.previewSettings.openJudgeLineDirectory()
            }
        }

        SettingsSection {
            Layout.fillWidth: true
            title: qsTrId("dialog.video_export.option.hud_font")

            RowLayout {
                Layout.fillWidth: true
                Text {
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.uiFontSize
                    text: qsTrId("dialog.video_export.option.hud_font_area")
                    color: Theme.colors.text.secondary
                    Layout.preferredWidth: 120
                }
                AppComboBox {
                    id: previewHudFontAreaCombo
                    objectName: "previewHudFontAreaCombo"
                    Layout.fillWidth: true
                    model: root.previewSettings ? root.previewSettings.hudFontAreaOptions : []
                    textRole: "label"
                    currentIndex: root.previewSettings ? root.previewSettings.hudFontAreaIndex : 0
                    Accessible.name: qsTrId("qml.hud_font_area")
                    onActivated: if (root.previewSettings) root.previewSettings.hudFontAreaIndex = currentIndex
                }
            }

            LabeledCombo {
                comboObjectName: "previewHudFontCombo"
                label: qsTrId("dialog.video_export.option.hud_font")
                options: root.previewSettings ? root.previewSettings.fontLibraryOptions : []
                valueRole: "path"
                fontFamilyRole: "family"
                currentValue: root.previewSettings ? root.previewSettings.hudFontPath : ""
                onPicked: value => { if (root.previewSettings) root.previewSettings.hudFontPath = value }
            }

            FontSamplePane {
                Text {
                    objectName: "previewHudFontSample"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: root.previewSettings ? root.previewSettings.hudFontSample : ""
                    textFormat: Text.PlainText
                    renderType: Text.NativeRendering
                    color: Theme.colors.text.primary
                    font: root.previewSettings ? root.previewSettings.hudFont
                        : Qt.font({ family: Theme.uiFont, pixelSize: Theme.uiFontSize })
                    wrapMode: Text.Wrap
                }
            }

            RowLayout {
                Layout.fillWidth: true
                AppButton {
                    id: previewHudFontImportButton
                    objectName: "previewHudFontImportButton"
                    text: qsTrId("card_font.import")
                    Accessible.name: qsTrId("qml.import_hud_font")
                    onClicked: if (root.previewSettings) root.previewSettings.importHudFont()
                }
                AppButton {
                    id: previewHudFontResetButton
                    objectName: "previewHudFontResetButton"
                    text: qsTrId("action.reset")
                    Accessible.name: qsTrId("qml.reset_hud_font")
                    onClicked: if (root.previewSettings) root.previewSettings.resetHudFont()
                }
                Item { Layout.fillWidth: true }
            }
        }

        LabeledCombo {
            comboObjectName: "previewInfoStyleCombo"
            label: qsTrId("preview.info_style")
            options: [
                {value: "default", label: qsTrId("preview.completion_default")},
                {value: "auto", label: qsTrId("preview.info_style_auto")}
            ].concat((root.values.infoStyleVersions || []).map(name => ({value: name, label: "Miacode EX (" + name + ")"})))
            currentValue: root.values.infoStyle ?? "default"
            onPicked: value => root.put("infoStyle", value)
        }

        LabeledCombo {
            objectName: "previewCompletionDisplayCombo"
            label: qsTrId("preview.completion_display")
            options: [
                {value: 0, label: qsTrId("preview.auto_detect")},
                {value: 1, label: qsTrId("dialog.skin_settings.firework.standard")},
                {value: 2, label: qsTrId("dialog.skin_settings.firework.modern")},
                {value: 3, label: qsTrId("preview.completion_default")}
            ]
            currentValue: root.values.completionDisplay ?? 0
            onPicked: function(value) { root.put("completionDisplay", value) }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: false
        Layout.alignment: Qt.AlignTop
        spacing: 14
        EffectRow {
            group: "trail"
            title: qsTrId("effects.trail")
            options: [qsTrId("effects.ribbon"), qsTrId("effects.sparkles"), qsTrId("effects.ghosts")]
        }
        EffectRow {
            group: "judge"
            title: qsTrId("effects.judge")
            options: [qsTrId("effects.glow"), qsTrId("effects.ripple")]
        }
        EffectRow {
            id: beatRow
            group: "beat"
            title: qsTrId("effects.beat")
            options: [qsTrId("effects.breathe"), qsTrId("effects.wave"), qsTrId("effects.bars")]
        }
        GridLayout {
            objectName: "beatTriggerControls"
            Layout.fillWidth: true
            visible: beatRow.expanded && beatRow.setting.style !== 2
            columns: width >= 510 ? 2 : 1
            columnSpacing: 20
            rowSpacing: Theme.settingsRowSpacing
            LabeledCombo {
                comboObjectName: "beatTriggerCombo"
                label: qsTrId("effects.trigger")
                labelWidth: 80
                options: [
                    {value: 4, label: qsTrId("effects.smart")},
                    {value: 0, label: qsTrId("effects.continuous")},
                    {value: 1, label: qsTrId("effects.break")},
                    {value: 2, label: qsTrId("effects.drop")},
                    {value: 3, label: qsTrId("effects.chart")}
                ]
                currentValue: beatRow.setting.trigger ?? 4
                onPicked: function(value) { beatRow.change("trigger", value) }
            }
            LabeledCombo {
                comboObjectName: "beatFrequencyCombo"
                label: qsTrId("effects.frequency")
                labelWidth: 80
                visible: beatRow.setting.trigger === 0 || beatRow.setting.trigger === 2
                options: [
                    {value: 0.5, label: qsTrId("effects.half_beat")},
                    {value: 1, label: qsTrId("effects.one_beat")},
                    {value: 2, label: qsTrId("effects.two_beats")},
                    {value: 4, label: qsTrId("effects.four_beats")}
                ]
                currentValue: beatRow.setting.interval ?? 1
                onPicked: function(value) { beatRow.change("interval", value) }
            }
        }
        EffectRow {
            id: dropSpectrumRow
            group: "dropSpectrum"
            title: qsTrId("effects.drop_spectrum")
            options: []
        }
        LabeledCombo {
            comboObjectName: "dropSpectrumStyleCombo"
            label: qsTrId("effects.drop_spectrum_style")
            labelWidth: 80
            visible: dropSpectrumRow.expanded
            options: [
                {value: 0, label: qsTrId("effects.drop_bars")},
                {value: 1, label: qsTrId("effects.drop_ribbon")},
                {value: 2, label: qsTrId("effects.drop_peaks")}
            ]
            currentValue: dropSpectrumRow.setting.style ?? 0
            onPicked: value => dropSpectrumRow.change("style", value)
        }
        EffectRow {
            id: dropFlashRow
            group: "dropFlash"
            title: qsTrId("effects.drop_flash")
            options: []
        }
        Text {
            Layout.fillWidth: true
            visible: !!root.dropSource && !root.dropSource.dropAvailable
                && ((beatRow.expanded && beatRow.setting.style !== 2 && beatRow.setting.trigger === 2)
                    || dropSpectrumRow.expanded || dropFlashRow.expanded)
            text: qsTrId("effects.no_drop")
            wrapMode: Text.Wrap
            color: Theme.colors.text.secondary
            font.family: Theme.uiFont
            font.pixelSize: Theme.secondaryFontSize
        }

        SettingsSection {
            Layout.fillWidth: true
            title: qsTrId("effects.measures")
            AppSwitch {
                objectName: "effectsShowMeasureLines"
                text: qsTrId("preview.canvas.show_measure_lines")
                checked: root.values.showMeasureLines === true
                onToggled: root.put("showMeasureLines", checked)
            }
            LabeledCombo {
                visible: root.values.showMeasureLines === true
                comboObjectName: "previewMeasureLineModeCombo"
                label: qsTrId("preview.canvas.measure_mode")
                options: [
                    {value: 0, label: qsTrId("preview.canvas.measure_chart_clock")},
                    {value: 1, label: qsTrId("preview.canvas.measure_custom_beats")},
                    {value: 2, label: qsTrId("preview.canvas.measure_text_lines")}
                ]
                currentValue: root.values.measureLineMode ?? 0
                onPicked: function(value) { root.put("measureLineMode", value) }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: root.values.showMeasureLines === true && root.values.measureLineMode === 1
                Text {
                    Layout.preferredWidth: 120
                    text: qsTrId("preview.canvas.measure_custom_beats")
                    wrapMode: Text.Wrap
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.uiFontSize
                    color: Theme.colors.text.secondary
                }
                AppTextField {
                    id: measureBeats
                    objectName: "previewMeasureLineCustomBeatsField"
                    Layout.fillWidth: true
                    text: String(root.values.measureLineCustomBeats || 4)
                    validator: IntValidator { bottom: 1; top: 2147483647 }
                    inputMethodHints: Qt.ImhDigitsOnly
                    Accessible.name: qsTrId("preview.canvas.measure_custom_beats")
                    onEditingFinished: {
                        if (acceptableInput) root.put("measureLineCustomBeats", Number(text))
                        text = Qt.binding(() => String(root.values.measureLineCustomBeats || 4))
                    }
                }
            }
        }

        SettingsSection {
            Layout.fillWidth: true
            title: qsTrId("effects.star_timing")
            LabeledSlider {
                objectName: "previewStarFadeTimingSlider"
                label: root.labels.starFadeTiming || ""
                from: -1
                to: 1
                stepSize: 0.1
                value: root.values.starFadeTiming || 0
                decimals: 1
                suffix: ""
                onMoved: function(v) { root.put("starFadeTiming", v) }
            }
            AppSwitch {
                objectName: "effectsShowSlideTiming"
                text: qsTrId("preview.canvas.show_slide_judgement_timing")
                checked: root.values.showSlideJudgementTiming === true
                onToggled: root.put("showSlideJudgementTiming", checked)
            }
            AppSwitch {
                objectName: "effectsAlwaysGradient"
                Layout.leftMargin: Theme.settingsRowSpacing
                text: qsTrId("preview.canvas.slide_timing_always_gradient")
                visible: root.values.showSlideJudgementTiming === true
                checked: root.values.slideTimingAlwaysGradient === true
                onToggled: root.put("slideTimingAlwaysGradient", checked)
            }
            AppSwitch {
                objectName: "effectsFromLaunchBeat"
                Layout.leftMargin: Theme.settingsRowSpacing
                text: qsTrId("preview.canvas.slide_timing_from_launch_beat")
                visible: root.values.showSlideJudgementTiming === true
                enabled: root.values.slideTimingAlwaysGradient !== true
                checked: enabled && root.values.slideTimingFromLaunchBeat === true
                onToggled: root.put("slideTimingFromLaunchBeat", checked)
            }
        }
    }
}
