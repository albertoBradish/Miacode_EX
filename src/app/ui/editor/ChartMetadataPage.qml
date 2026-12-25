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
        if (extraFieldsEdit) extraFieldsEdit.resetDocument()
        if (showRaw) showRaw.checked = false
        if (saveBeforeBatch) saveBeforeBatch.close()
        contentY = 0
    }

    contentHeight: metadataColumn.y + metadataColumn.implicitHeight + Theme.dialogPadding
    // A queued focus change can precede the nested layout's first polish.
    // Recheck on actual geometry changes, never on a user's scroll.
    onContentHeightChanged: if (rawViewport?.visible && extraFieldsEdit?.activeFocus)
        Qt.callLater(rawViewport.revealEditor)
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
                onToggled: {
                    if (checked) {
                        extraFieldsEdit.forceActiveFocus()
                        Qt.callLater(rawViewport.revealEditor)
                    } else {
                        extraFieldsEdit.commitPendingEdit()
                    }
                }
            }

            Flickable {
                id: rawViewport
                objectName: "metadataRawViewport"
                visible: showRaw.checked || root.documentSession.metadataExtraError.length > 0
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: Math.max(5 * lineMetrics.height,
                    Math.min(14 * lineMetrics.height, root.height * 0.45))
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.HorizontalAndVerticalFlick
                acceptedButtons: Qt.NoButton
                ScrollBar.horizontal: AppScrollBar { id: horizontalBar }
                ScrollBar.vertical: AppScrollBar { id: verticalBar }
                FontMetrics { id: lineMetrics; font: extraFieldsEdit.font }
                onHeightChanged: if (visible) Qt.callLater(revealEditor)
                onYChanged: if (visible) Qt.callLater(revealEditor)

                function revealEditor() {
                    if (!visible || height <= 0 || !extraFieldsEdit.activeFocus) return
                    const top = mapToItem(root.contentItem, 0, 0).y
                    const bottom = top + height + Theme.panelPadding
                    root.contentY = Math.max(0, Math.min(root.contentHeight - root.height,
                        top, Math.max(root.contentY, bottom - root.height)))
                }

                // Keep wheel events local even at an edge. Drag selection belongs to TextArea.
                function scrollWheel(event, horizontal) {
                    const pixels = horizontal ? event.pixelDelta.x : event.pixelDelta.y
                    const angle = horizontal ? event.angleDelta.x : event.angleDelta.y
                    const distance = pixels || angle / 120 * 3 * lineMetrics.height
                    if (horizontal || (event.modifiers & Qt.ShiftModifier))
                        contentX = Math.max(0, Math.min(contentWidth - width, contentX - distance))
                    else
                        contentY = Math.max(0, Math.min(contentHeight - height, contentY - distance))
                    event.accepted = true
                }
                WheelHandler {
                    target: null
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: event => rawViewport.scrollWheel(event, false)
                }
                WheelHandler {
                    target: null
                    orientation: Qt.Horizontal
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: event => rawViewport.scrollWheel(event, true)
                }

                TextArea.flickable: AppTextArea {
                    id: extraFieldsEdit
                    objectName: "metadataRawEditor"
                    backgroundColor: Theme.colors.background.panel
                    outlined: true
                    textFormat: TextEdit.PlainText
                    selectByMouse: true
                    rightPadding: 10 + verticalBar.implicitWidth
                    bottomPadding: 8 + horizontalBar.implicitHeight
                    placeholderText: qsTrId("qml.one_field_equals_value_per_line")
                    Accessible.name: showRaw.text
                    property bool userEdited: false
                    property bool syncing: false
                    property var generation

                    function movePage(direction, event) {
                        const cursor = cursorRectangle
                        const distance = Math.max(cursor.height,
                            rawViewport.height - topPadding - bottomPadding - cursor.height)
                        const target = positionAt(cursor.x, Math.max(topPadding,
                            Math.min(height - bottomPadding - 1, cursor.y + cursor.height / 2 + direction * distance)))
                        if (event.modifiers & Qt.ShiftModifier) moveCursorSelection(target)
                        else cursorPosition = target
                        event.accepted = true
                    }
                    Keys.onPressed: event => {
                        if (event.key === Qt.Key_PageUp) movePage(-1, event)
                        else if (event.key === Qt.Key_PageDown) movePage(1, event)
                    }

                    function syncText() {
                        if (userEdited || syncing) return
                        syncing = true
                        const value = root.documentSession.metadataExtraText
                        if (text !== value) text = value
                        syncing = false
                    }
                    function resetDocument() {
                        generation = root.documentGeneration
                        userEdited = false
                        syncText()
                        cursorPosition = 0
                        rawViewport.contentX = 0
                        rawViewport.contentY = 0
                    }
                    function commitPendingEdit() {
                        if (!userEdited || generation !== root.documentSession.documentOpenGeneration) return
                        userEdited = false
                        syncing = true
                        root.documentSession.metadataExtraText = text
                        syncing = false
                    }
                    Component.onCompleted: resetDocument()
                    onTextChanged: if (!syncing && activeFocus) userEdited = true
                    onActiveFocusChanged: {
                        if (activeFocus) Qt.callLater(rawViewport.revealEditor)
                        else {
                            commitPendingEdit()
                            syncText()
                        }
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
        function onMetadataChanged() { extraFieldsEdit.syncText() }
        // EditorInputContext commits the IME and invokes commitPendingEdit on the focused field.
        function onEditingFinishedRequested() {
            if (!extraFieldsEdit.inputMethodComposing) extraFieldsEdit.commitPendingEdit()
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
