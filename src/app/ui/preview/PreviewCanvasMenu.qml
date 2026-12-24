import QtQuick
import QtQuick.Controls
import MiaCode.UI

AppStickyPopup {
    id: root

    required property var preferences
    required property var previewSession
    openAbove: true

    readonly property var aidSettings: root.previewSession ? root.previewSession.canvasSettings : ({})

    function putAid(key, value) {
        if (root.previewSession) root.previewSession.setCanvasSetting(key, value)
    }

    readonly property var mediaHost: root.previewSession ? root.previewSession.mediaHost : null

    contentItem: Column {
        AppMenuItem {
            width: parent.width
            text: qsTrId("preview.canvas.free_aspect")
            checkable: true
            checked: root.preferences && root.preferences.previewCanvasFreeAspect
            onTriggered: {
                if (!root.preferences)
                    return
                root.preferences.previewCanvasFreeAspect = !root.preferences.previewCanvasFreeAspect
                checked = Qt.binding(() => root.preferences && root.preferences.previewCanvasFreeAspect)
            }
        }

        AppMenuItem {
            id: hidePvItem
            width: parent.width
            text: qsTrId("preview.canvas.hide_pv")
            checkable: true
            enabled: !!(root.mediaHost && root.mediaHost.chartHasVideoBackground)
            checked: root.preferences && root.preferences.previewHidePv
            onTriggered: {
                if (!root.preferences || !hidePvItem.enabled)
                    return
                root.preferences.previewHidePv = !root.preferences.previewHidePv
                if (root.mediaHost)
                    root.mediaHost.hidePv = root.preferences.previewHidePv
                checked = Qt.binding(() => root.preferences && root.preferences.previewHidePv)
            }
        }

        AppMenuItem {
            objectName: "previewNoteStatisticsMenuItem"
            width: parent.width
            text: qsTrId("preview.show_note_statistics")
            checkable: true
            checked: root.preferences.previewNoteStatisticsVisible !== false
            onToggled: root.preferences.previewNoteStatisticsVisible = checked
        }

        AppMenuSeparator { width: parent.width }
        AppMenuItem {
            objectName: "previewShowJudgementSkeletonItem"
            width: parent.width
            text: qsTrId("preview.canvas.show_judgement_skeleton")
            checkable: true
            checked: root.aidSettings.showJudgementSkeleton === true
            onTriggered: {
                root.putAid("showJudgementSkeleton", !root.aidSettings.showJudgementSkeleton)
                checked = Qt.binding(() => root.aidSettings.showJudgementSkeleton === true)
            }
        }
    }
}
