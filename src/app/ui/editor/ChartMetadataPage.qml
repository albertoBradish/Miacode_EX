import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MiaCode.UI

Flickable {
    id: root
    required property var documentSession
    required property var commands
    required property bool advancedEnabled
    required property var libraryModel
    signal currentChartBatchRequested()
    readonly property var documentGeneration: documentSession.documentOpenGeneration
    onDocumentGenerationChanged: {
        if (showRaw) showRaw.checked = false
        if (saveBeforeBatch) saveBeforeBatch.close()
        contentY = 0
    }

    contentHeight: metadataColumn.y + metadataColumn.implicitHeight + Theme.dialogPadding
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    ColumnLayout {
        id: metadataColumn
        x: Theme.dialogPadding
        y: Theme.dialogPadding
        width: Math.max(0, parent.width - 2 * Theme.dialogPadding)
        spacing: Theme.settingsRowSpacing
        readonly property int actionWidth: Math.ceil(Math.max(
            actionMetrics.advanceWidth(qsTrId("metadata.import")),
            actionMetrics.advanceWidth(qsTrId("metadata.load_audio_info")),
            actionMetrics.advanceWidth(qsTrId("metadata.remove")),
            actionMetrics.advanceWidth(qsTrId("document.manage_designer_names"))) + 24)

        FontMetrics {
            id: actionMetrics
            font.family: Theme.uiFont
            font.pixelSize: Theme.uiFontSize
        }

        AppButton {
            objectName: "metadataCurrentChartBatchButton"
            text: qsTrId("library.batch_current")
            enabled: !!root.libraryModel?.currentChartPath && !root.libraryModel.busy
            onClicked: {
                if (!root.documentSession.finishPendingEdits()) return
                if (root.documentSession.dirty) saveBeforeBatch.open()
                else root.currentChartBatchRequested()
            }
        }
        Label {
            visible: !root.libraryModel?.currentChartPath
            Layout.fillWidth: true
            text: qsTrId("metadata.batch_needs_local_file")
            color: Theme.colors.text.secondary
            wrapMode: Text.WordWrap
        }

        Label {
            visible: root.documentSession.metadataNeedsAttention
            Layout.fillWidth: true
            text: root.documentSession.metadataAttentionText
            color: Theme.colors.syntax.warning
            font.family: Theme.uiFont
            font.pixelSize: Theme.secondaryFontSize
            wrapMode: Text.WordWrap
        }

        // Metadata and jacket actions on the left, the difficulty card on
        // the right. Cell widths come from the page width so content never
        // pushes a column out; narrow pages stack the two halves.
        GridLayout {
            id: metadataHeader
            readonly property bool twoColumns: metadataColumn.width >= 480
            readonly property real cellWidth: twoColumns
                ? (metadataColumn.width - columnSpacing) / 2 : metadataColumn.width

            Layout.fillWidth: true
            columns: twoColumns ? 2 : 1
            columnSpacing: Theme.dialogPadding
            rowSpacing: Theme.settingsRowSpacing

            ColumnLayout {
                id: fieldsColumn
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: metadataHeader.cellWidth
                Layout.maximumWidth: metadataHeader.cellWidth
                spacing: Theme.settingsRowSpacing

                MetadataField {
                    label: qsTrId("net.title")
                    value: root.documentSession.metadataTitle
                    onCommitted: value => root.documentSession.metadataTitle = value
                }
                MetadataField {
                    label: qsTrId("metadata.field.artist")
                    value: root.documentSession.metadataArtist
                    onCommitted: value => root.documentSession.metadataArtist = value
                }
                MetadataField {
                    label: qsTrId("net.designer")
                    value: root.documentSession.metadataDesigner
                    onCommitted: value => root.documentSession.metadataDesigner = value
                    trailing: AppButton {
                        Layout.preferredWidth: metadataColumn.actionWidth
                        text: qsTrId("document.manage_designer_names")
                        onClicked: designerSlotsDialog.open()
                    }
                }
                MetadataChoiceField {
                    id: versionField
                    objectName: "metadataVersion"
                    caption: qsTrId("metadata.advanced.version")
                    value: root.documentSession.metadataVersion ?? ""
                    options: root.documentSession.officialChartVersions ?? []
                    editContext: String(root.documentSession.documentOpenGeneration)
                    onChosen: value => versionError.text = root.documentSession.setAdvancedMetadataField("version", value)
                    onEditContextChanged: if (versionError) versionError.text = ""
                }
                Label {
                    id: versionError
                    Layout.fillWidth: true
                    visible: text.length > 0
                    color: Theme.colors.syntax.error
                    wrapMode: Text.WordWrap
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.settingsRowSpacing

                    MetadataField {
                        Layout.preferredWidth: 1
                        label: qsTrId("metadata.field.first")
                        value: root.documentSession.metadataFirst
                        onCommitted: value => root.documentSession.metadataFirst = value
                    }
                    MetadataField {
                        Layout.preferredWidth: 1
                        label: qsTrId("metadata.reference.clock_count")
                        value: root.documentSession.metadataClockCount
                        onCommitted: value => root.documentSession.metadataClockCount = value
                    }
                }
                RowLayout {
                    id: coverRow
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.panelPadding
                    spacing: Theme.panelPadding

                    Label {
                        id: coverHeading
                        Layout.fillWidth: true
                        Layout.minimumWidth: implicitWidth
                        text: qsTrId("metadata.field.cover")
                        color: Theme.colors.text.secondary
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.uiFontSize
                    }
                    GridLayout {
                        id: coverActions
                        readonly property real availableWidth: Math.max(0,
                            metadataHeader.cellWidth - coverHeading.implicitWidth - coverRow.spacing)
                        readonly property real buttonWidth: Math.min(availableWidth,
                            Math.max(metadataColumn.actionWidth, importCoverButton.implicitWidth,
                                loadAudioInfoButton.implicitWidth))
                        Layout.alignment: Qt.AlignRight
                        columns: 2 * buttonWidth + columnSpacing <= availableWidth ? 2 : 1
                        columnSpacing: Theme.panelPadding
                        rowSpacing: Theme.panelPadding

                        AppButton {
                            id: importCoverButton
                            Layout.preferredWidth: coverActions.buttonWidth
                            text: qsTrId("metadata.import")
                            onClicked: root.documentSession.importChartBackgroundImage()
                        }
                        AppButton {
                            id: loadAudioInfoButton
                            Layout.preferredWidth: coverActions.buttonWidth
                            text: qsTrId("metadata.load_audio_info")
                            onClicked: root.documentSession.loadAudioInfoFromFile()
                        }
                    }
                }
            }

            MetadataDifficultyCard {
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: metadataHeader.cellWidth
                Layout.maximumWidth: metadataHeader.cellWidth
                documentSession: root.documentSession
                preferredCardHeight: metadataHeader.twoColumns
                    ? Math.max(160, fieldsColumn.implicitHeight
                        - Theme.controlMinHeight - spacing) : 260
            }
        }

        SettingsSection {
            Layout.fillWidth: true
            title: qsTrId("metadata.field.background_video")

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.panelPadding

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.settingsLabelSpacing

                    Text {
                        Layout.fillWidth: true
                        text: root.documentSession.metadataHasVideo
                            ? root.documentSession.metadataResolvedVideoPath.split(/[/\\]/).pop()
                            : qsTrId("metadata.no_pv")
                        color: Theme.colors.text.primary
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.uiFontSize
                        elide: Text.ElideMiddle
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: root.documentSession.metadataHasVideo
                        text: root.documentSession.metadataResolvedVideoPath
                        color: Theme.colors.text.secondary
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.secondaryFontSize
                        elide: Text.ElideMiddle
                    }
                }
                AppButton {
                    Layout.alignment: Qt.AlignVCenter
                    Layout.preferredWidth: metadataColumn.actionWidth
                    text: qsTrId("metadata.import")
                    onClicked: root.documentSession.importChartBackgroundVideo()
                }
                AppButton {
                    Layout.alignment: Qt.AlignVCenter
                    Layout.preferredWidth: metadataColumn.actionWidth
                    text: qsTrId("metadata.remove")
                    enabled: root.documentSession.metadataHasVideo
                    onClicked: root.documentSession.removeChartPv()
                }
            }
        }

        AdvancedMetadataForm {
            objectName: "advancedMetadataForm"
            Layout.fillWidth: true
            visible: root.advancedEnabled
            documentSession: root.documentSession
        }

        ColumnLayout {
            Layout.fillWidth: true
            AppCheckBox {
                id: showRaw
                objectName: "metadataShowRawFields"
                text: qsTrId("metadata.show_raw_fields")
            }

            AppTextArea {
                id: extraFieldsEdit
                visible: showRaw.checked || root.documentSession.metadataExtraError.length > 0
                backgroundColor: Theme.colors.background.panel
                outlined: true
                property bool userEdited: false

                Layout.fillWidth: true
                Layout.preferredHeight: 150
                text: root.documentSession.metadataExtraText
                placeholderText: qsTrId("qml.one_field_equals_value_per_line")
                onTextChanged: {
                    if (activeFocus && text !== root.documentSession.metadataExtraText)
                        extraFieldsEdit.userEdited = true
                }
                onActiveFocusChanged: {
                    if (!activeFocus && extraFieldsEdit.userEdited) {
                        root.documentSession.metadataExtraText = text
                        // The model retains rejected input and owns its dirty state.
                        extraFieldsEdit.userEdited = false
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: root.documentSession.metadataExtraError.length > 0
                text: root.documentSession.metadataExtraError
                color: Theme.colors.syntax.error
                font.family: Theme.uiFont
                font.pixelSize: Theme.secondaryFontSize
                wrapMode: Text.WordWrap
            }
        }
    }

    Connections {
        target: root.documentSession
        function onMetadataChanged() {
            if (extraFieldsEdit.activeFocus)
                return
            extraFieldsEdit.userEdited = false
            extraFieldsEdit.text = root.documentSession.metadataExtraText
        }
    }

    AppDialog {
        id: saveBeforeBatch
        objectName: "metadataSaveBeforeBatch"
        title: qsTrId("library.batch_current")
        preferredHeight: implicitHeight
        body: Label {
            text: qsTrId("dialog.unsaved_changes.message")
            color: Theme.colors.text.primary
            wrapMode: Text.WordWrap
        }
        footer: DialogFooter {
            acceptText: qsTrId("action.save")
            cancelText: qsTrId("action.cancel")
            onAccepted: saveBeforeBatch.accept()
            onRejected: saveBeforeBatch.reject()
        }
        onAccepted: {
            if (root.libraryModel?.currentChartPath && root.documentSession.saveWholeDocument())
                root.currentChartBatchRequested()
        }
    }

    DesignerSlotsDialog {
        id: designerSlotsDialog
        documentSession: root.documentSession
        commands: root.commands
    }

    component MetadataField: ColumnLayout {
        id: field
        required property string label
        required property string value
        // Optional controls placed after the text field on the same row.
        property alias trailing: trailingSlot.data
        signal committed(string value)
        Layout.fillWidth: true
        spacing: Theme.settingsLabelSpacing

        Label {
            text: field.label
            color: Theme.colors.text.secondary
            font.family: Theme.uiFont
            font.pixelSize: Theme.uiFontSize
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.panelPadding

            AppTextField {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                backgroundColor: Theme.colors.background.panel
                outlined: true
                text: field.value
                onEditingFinished: field.committed(text)
            }
            RowLayout {
                id: trailingSlot
                visible: children.length > 0
                spacing: Theme.panelPadding
            }
        }
    }
}
