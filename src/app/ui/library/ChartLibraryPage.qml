pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts
import MiaCode.UI

Item {
    id: root
    required property var library
    property bool normalizeZipDefault: false
    property var editingSession: null
    property bool synchronizing: false
    property bool pendingEdit: false
    property bool viewingSource: false
    readonly property bool editing: viewingSource && !!editingSession
    readonly property Item cornerSourceItem: songs.cornerSourceItem
    signal editorRequested(bool wholeSong)
    signal renderRequested(var charts)
    clip: true
    function openCurrentBatch() {
        if (!flush()) return
        viewingSource = false
        songs.openCurrentBatch()
    }
    function flush() { return flushRaw() && songs.stage() }
    function flushRaw() {
        editTimer.stop()
        if (pendingEdit && editingSession && !synchronizing) {
            synchronizing = true
            const accepted = editingSession.replaceText(rawEditor.text)
            synchronizing = false
            if (!accepted) return false
        }
        pendingEdit = false
        return true
    }
    function syncSession() {
        if (synchronizing || (editingSession === library.activeSession && pendingEdit)) return
        if (editingSession !== library.activeSession) {
            if (!flushRaw()) return
            editingSession = library.activeSession
        }
        if (rawEditor.text !== (editingSession ? editingSession.text : "")) {
            synchronizing = true
            rawEditor.text = editingSession ? editingSession.text : ""
            synchronizing = false
        }
    }
    Timer { id: editTimer; interval: 300; onTriggered: root.flush() }
    Connections {
        target: root.library
        function onChanged() { root.syncSession() }
        function onEditorOpened(wholeSong) { root.editorRequested(wholeSong) }
        function onRenderQueuePrepared(charts) { root.renderRequested(charts) }
        function onZipOptionsPrepared(currentPath, options) {
            if (!root.visible) return
            zipOptions.chartPath = currentPath
            zipOptions.openWithOptions(options)
        }
    }
    Connections { target: root.editingSession; function onChanged() { if (!editTimer.running) root.syncSession() } }
    Item {
        anchors.fill: parent
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.panelPadding
            spacing: Theme.settingsRowSpacing
            RowLayout {
                visible: !!root.editingSession
                AppButton {
                    text: qsTrId("library.browse")
                    selected: !root.editing
                    onClicked: if (root.flush()) { root.viewingSource = false; songs.resume() }
                }
                AppButton {
                    text: qsTrId("library.source_tabs").arg(root.library.sessions.length)
                    selected: root.editing
                    onClicked: root.viewingSource = true
                }
            }
            ChartLibrarySongManager {
                id: songs
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: !root.editing
                library: root.library
                batchMenu: batchActionsMenu
                currentMenu: currentActionsMenu
                onCurrentBatchRequested: (anchor, path) => {
                    currentActionsMenu.chartTitle = root.library.currentChartTitle || path.split(/[/\\]/).slice(-2).join("/")
                    currentActionsMenu.chartPath = path
                    currentActionsMenu.openAt(anchor)
                }
                onReviewRequested: review.open()
                onEditSourceRequested: path => {
                    if (!root.flush()) return
                    root.library.openBuffer(path)
                    root.viewingSource = root.library.activeSession?.path === path
                }
            }
            ColumnLayout {
                visible: root.editing
                Layout.fillWidth: true
                Layout.fillHeight: true
                Flow {
                    id: sessionTabs
                    Layout.fillWidth: true; spacing: 4
                    Repeater {
                        model: root.library.sessions
                        delegate: AppButton {
                            required property var modelData
                            required property int index
                            text: {
                                root.library.totalCount
                                return (modelData.dirty ? "* " : "") + root.library.chartCaption(modelData.path)
                            }
                            width: Math.min(implicitWidth, sessionTabs.width)
                            selected: modelData === root.editingSession
                            onClicked: { if (root.flush()) root.library.activateBuffer(index) }
                        }
                    }
                }
                RowLayout {
                    AppButton { text: qsTrId("library.save"); enabled: root.editingSession && (root.editingSession.dirty || root.pendingEdit) && !root.library.busy; onClicked: { if (root.flush()) root.library.saveActive() } }
                    AppButton { text: qsTrId("library.undo"); enabled: !!root.editingSession && root.editingSession.canUndo; onClicked: { if (root.flush()) root.editingSession.undo() } }
                    AppButton { text: qsTrId("library.redo"); enabled: !!root.editingSession && root.editingSession.canRedo; onClicked: { if (root.flush()) root.editingSession.redo() } }
                    AppButton { text: qsTrId("library.close_buffer"); enabled: !!root.editingSession; onClicked: { if (root.flush()) root.library.closeActive() } }
                }
                Label { Layout.fillWidth: true; text: root.editingSession ? root.editingSession.error : ""; visible: text.length > 0; wrapMode: Text.Wrap; color: Theme.colors.text.primary }
                ScrollView {
                    Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                    TextArea {
                        id: rawEditor
                        enabled: !!root.editingSession
                        textFormat: TextEdit.PlainText; wrapMode: TextEdit.NoWrap
                        color: Theme.colors.text.primary; font.family: "Consolas"
                        onActiveFocusChanged: if (!activeFocus) root.flush()
                        onTextChanged: if (!root.synchronizing && activeFocus) { root.pendingEdit = true; editTimer.restart() }
                        Keys.onPressed: event => {
                            if ((event.modifiers & Qt.ControlModifier) && root.editingSession && (event.key === Qt.Key_Z || event.key === Qt.Key_Y)) {
                                if (!root.flush()) return
                                if (event.key === Qt.Key_Y || (event.modifiers & Qt.ShiftModifier)) root.editingSession.redo()
                                else root.editingSession.undo()
                                event.accepted = true
                            }
                        }
                    }
                }
            }
            RowLayout {
                visible: root.library.busy
                Layout.fillWidth: true
                ProgressBar {
                    Layout.fillWidth: true
                    indeterminate: root.library.progress.indeterminate
                    from: 0; to: 100; value: root.library.progress.percent
                }
                Label {
                    visible: !root.library.progress.indeterminate
                    text: root.library.progress.percent + "%"
                    color: Theme.colors.text.secondary
                }
            }
            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: root.library.status
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.colors.text.secondary
            }
        }
    }
    component BatchMenu: AppMenu {
        id: menu
        property string chartPath: ""
        property string chartTitle: ""
        AppMenuItem {
            id: targetRow
            objectName: "currentBatchTarget"
            visible: menu.chartPath.length > 0
            enabled: false
            implicitHeight: visible ? Theme.menuRowHeight : 0
            text: visible ? qsTrId("library.current_batch_target").arg(menu.chartTitle) : ""
            contentItem: Label {
                text: targetRow.text
                color: Theme.colors.text.heading
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
        }
        AppMenuItem {
            action: Action {
                text: qsTrId("library.batch_normalize")
                onTriggered: if (root.flush()) root.library.prepareNormalization(menu.chartPath)
            }
        }
        AppMenuItem {
            objectName: menu.chartPath ? "currentChartCleanup" : "selectedChartsCleanup"
            action: Action {
                text: qsTrId("library.batch_cleanup_metadata")
                onTriggered: if (root.flush()) root.library.prepareMetadataCleanup(menu.chartPath)
            }
        }
        AppMenuItem {
            action: Action {
                text: qsTrId("library.batch_zip")
                onTriggered: if (root.flush()) root.library.prepareZipOptions(menu.chartPath, root.normalizeZipDefault)
            }
        }
        AppMenuItem {
            action: Action {
                text: qsTrId("library.batch_queue")
                onTriggered: if (root.flush()) { render.chartPath = menu.chartPath; render.open() }
            }
        }
    }
    BatchMenu { id: currentActionsMenu }
    BatchMenu {
        id: batchActionsMenu
        AppMenuItem {
            action: Action {
                text: qsTrId("library.batch_unlink")
                onTriggered: if (root.flush()) unlink.open()
            }
        }
    }
    ChartZipOptionsDialog {
        id: zipOptions
        property string chartPath: ""
        parent: Overlay.overlay
        title: qsTrId("library.batch_zip")
        onExportRequested: options => root.library.chooseSelectedZipOutput(options, zipOptions.chartPath)
    }
    AppDialog {
        id: render
        property string chartPath: ""
        parent: Overlay.overlay
        title: qsTrId("library.batch_queue")
        preferredWidth: 430
        preferredHeight: implicitHeight
        property var difficulties: []
        onAboutToShow: difficulties = []
        function select(slot, checked) {
            difficulties = checked ? difficulties.concat([slot]) : difficulties.filter(id => id !== slot)
        }
        body: ColumnLayout {
            Label {
                Layout.fillWidth: true
                text: qsTrId("library.batch_queue_help")
                color: Theme.colors.text.secondary
                wrapMode: Text.Wrap
            }
            Flow {
                Layout.fillWidth: true
                spacing: 8
                Repeater {
                    model: ["Easy", "Basic", "Advanced", "Expert", "Master", "Re:Master", "UTAGE"]
                    delegate: AppCheckBox {
                        required property int index
                        required property string modelData
                        text: modelData
                        checked: render.difficulties.includes(index + 1)
                        onToggled: render.select(index + 1, checked)
                    }
                }
            }
        }
        footer: DialogFooter {
            cancelText: qsTrId("action.cancel")
            acceptText: qsTrId("library.batch_queue")
            acceptEnabled: render.difficulties.length > 0 && !root.library.busy
            onRejected: render.close()
            onAccepted: { render.close(); root.library.queueSelectedForRender(render.difficulties, render.chartPath) }
        }
    }
    AppDialog {
        id: unlink
        parent: Overlay.overlay
        title: qsTrId("library.batch_unlink")
        preferredHeight: implicitHeight
        body: Label {
            text: qsTrId("library.batch_unlink_prompt").arg(root.library.selectedCount)
            color: Theme.colors.text.primary
            wrapMode: Text.Wrap
        }
        footer: DialogFooter {
            cancelText: qsTrId("action.cancel")
            acceptText: qsTrId("library.batch_unlink")
            acceptEnabled: root.library.selectedCount > 0 && !root.library.busy
            onRejected: unlink.close()
            onAccepted: { unlink.close(); root.library.removeSelectedSongs() }
        }
    }
    AppDialog {
        id: review
        parent: Overlay.overlay
        title: qsTrId("library.review_title")
        preferredWidth: 1000; preferredHeight: 650
        fillBody: true
        body: ColumnLayout {
            Label { Layout.fillWidth: true; text: qsTrId("library.review_help"); wrapMode: Text.Wrap; color: Theme.colors.text.secondary }
            ListView {
                id: proposalList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: Theme.settingsRowSpacing
                ScrollBar.vertical: AppScrollBar {}
                model: review.visible ? root.library.proposals : []
                delegate: ColumnLayout {
                    required property var modelData
                    width: proposalList.width
                    Label { Layout.fillWidth: true; text: modelData.path; textFormat: Text.PlainText; wrapMode: Text.Wrap; color: Theme.colors.text.primary }
                    RowLayout {
                        Layout.fillWidth: true
                        TextArea { Layout.fillWidth: true; Layout.preferredWidth: 1; text: modelData.before; textFormat: TextEdit.PlainText; readOnly: true; wrapMode: TextEdit.Wrap; color: Theme.colors.text.secondary }
                        TextArea { Layout.fillWidth: true; Layout.preferredWidth: 1; text: modelData.after; textFormat: TextEdit.PlainText; readOnly: true; wrapMode: TextEdit.Wrap; color: Theme.colors.text.primary }
                    }
                }
            }
        }
        footer: DialogFooter {
            cancelText: qsTrId("library.cancel")
            acceptText: qsTrId("library.apply")
            onRejected: review.close()
            onAccepted: { review.close(); root.library.applyPrepared() }
        }
    }
}
