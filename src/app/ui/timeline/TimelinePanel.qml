pragma ComponentBehavior: Bound

import QtQuick
import QtQml.Models
import QtQuick.Controls
import MiaCode.UI
import MiaCode.Timeline

Item {
    id: root

    required property var preferences
    required property var timelineSession
    required property var previewSession
    property var sourceEditor: null
    readonly property var sceneWindow: root.Window.window
    function closePopups() {
        settingsMenu?.close()
        zoomButton?.closeMenu()
        if (commentMenu) {
            commentMenu.pending = null
            commentMenu.close()
        }
        commentDialog?.close()
    }
    onSceneWindowChanged: closePopups()
    onVisibleChanged: if (!visible) closePopups()
    property bool guideSettingsActive: false
    property bool verticalTimeline: false
    readonly property var structure: root.previewSession?.structure ?? null
    readonly property string dropLabel: qsTrId("timeline.drop_region")

    function chartViewport() { return timelineItem.chartViewport() }

    function syncDropRegion() {
        const bridge = root.timelineSession?.stateBridge
        if (!bridge)
            return
        bridge.setDropRegions(root.structure?.dropRanges ?? [], root.dropLabel)
    }

    function syncNoteScale() {
        root.timelineSession.stateBridge?.setNoteScale(root.preferences.timelineNoteScale)
    }

    Component.onCompleted: {
        syncDropRegion()
        syncNoteScale()
    }
    Connections {
        target: root.preferences
        function onTimelineNoteScaleChanged() { root.syncNoteScale() }
    }
    onStructureChanged: syncDropRegion()
    onDropLabelChanged: syncDropRegion()

    Connections {
        target: root.structure
        function onChanged() { root.syncDropRegion() }
    }
    readonly property bool guideSettingsAvailable: root.guideSettingsActive
        && root.visible && timelineItem.visible
    readonly property Item timelineGuideItem: timelineItem
    readonly property Item timelineSettingsGuideItem: settingsMenu.contentItem

    onGuideSettingsAvailableChanged: {
        // Let the menu's focus and close-policy bindings settle before opening.
        if (root.guideSettingsAvailable)
            Qt.callLater(root.openGuideSettingsMenu)
        else
            settingsMenu.close()
    }

    function openGuideSettingsMenu() {
        if (root.guideSettingsAvailable)
            settingsMenu.openAt(brightnessButton)
    }

    clip: true
    readonly property real minimumHeight: verticalTimeline ? 100 : timelineItem.minimumViewportHeight
    readonly property real minimumWidth: verticalTimeline ? 168 : 140

    Timer {
        id: timelineThemeRefresh
        interval: 0
        onTriggered: timelineItem.refreshTheme()
    }

    TimelineThemeBridge {
        id: timelineTheme
        windowColor: Theme.surfaceColor(Theme.colors.background.surface)
        headerColor: Theme.surfaceColor(Theme.colors.background.panel)
        sidebarColor: Theme.surfaceColor(Theme.colors.background.panel)
        baseColor: Theme.surfaceColor(Theme.colors.background.surface)
        borderColor: Theme.colors.timeline.border
        axisColor: Theme.colors.timeline.axis
        gridMajorColor: Theme.colors.timeline.gridMajor
        gridSubdivisionColor: Theme.colors.timeline.gridSubdivision
        gridMinorColor: Theme.colors.timeline.gridMinor
        laneEvenColor: Theme.contentOverlayColor(Theme.colors.timeline.laneEven)
        laneOddColor: Theme.contentOverlayColor(Theme.colors.timeline.laneOdd)
        labelColor: Theme.colors.timeline.label
        textSecondaryColor: Theme.colors.timeline.textSecondary
        waveStrokeColor: Theme.colors.timeline.waveStroke
        onWindowColorChanged: timelineThemeRefresh.restart()
        onHeaderColorChanged: timelineThemeRefresh.restart()
        onSidebarColorChanged: timelineThemeRefresh.restart()
        onBaseColorChanged: timelineThemeRefresh.restart()
        onBorderColorChanged: timelineThemeRefresh.restart()
        onAxisColorChanged: timelineThemeRefresh.restart()
        onGridMajorColorChanged: timelineThemeRefresh.restart()
        onGridSubdivisionColorChanged: timelineThemeRefresh.restart()
        onGridMinorColorChanged: timelineThemeRefresh.restart()
        onLaneEvenColorChanged: timelineThemeRefresh.restart()
        onLaneOddColorChanged: timelineThemeRefresh.restart()
        onLabelColorChanged: timelineThemeRefresh.restart()
        onTextSecondaryColorChanged: timelineThemeRefresh.restart()
        onWaveStrokeColorChanged: timelineThemeRefresh.restart()
    }

    Binding {
        target: root.timelineSession.stateBridge
        property: "laneOrder"
        value: root.preferences.timelineLaneOrder ?? "natural"
    }

    Binding {
        target: root.timelineSession.stateBridge
        property: "axisMode"
        value: root.verticalTimeline ? (root.preferences.timelineVerticalDirection ?? "falling") : "horizontal"
    }

    TimelineView {
        id: timelineItem
        objectName: "timelineQuickItem"

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: controlsFooter.top
        enabled: visible
        stateBridge: root.timelineSession.stateBridge
        lowPerformanceMode: root.preferences.lowPerformanceMode ?? false
        onHeaderNavigateRequested: second => root.timelineSession.headerNavigate(second)
        onCommentRequested: (second, position, pointerSecond) => commentMenu.showAt(second, position, pointerSecond)
        onTimelineWheelNavigateRequested: second => root.timelineSession.wheelNavigate(second)
        onCenterNavigateRequested: second => root.timelineSession.centerNavigate(second)
        onTimelineDragStarted: root.timelineSession.dragStarted()
        onTimelineDragFinished: second => root.timelineSession.dragFinished(second)
        onTimelineUserInteractionStarted: root.timelineSession.userInteractionStarted()
        onTimelineSurfaceReady: root.timelineSession.surfaceReady()
        onFollowPreviewToggled: enabled => root.timelineSession.followPreviewToggled(enabled)
    }

    AppMenu {
        id: commentMenu
        objectName: "timelineCommentMenu"
        parent: root.Overlay.overlay
        modal: true
        dim: false
        property var targetSlot: null
        property var pending: null
        property int difficulty: -1
        property double revision: 0
        property double generation: 0
        property string offset: ""
        readonly property var document: root.sourceEditor?.documentSession ?? null
        readonly property bool current: !!document && difficulty === document.currentDifficultyId
            && revision === document.documentRevision && generation === document.documentOpenGeneration
            && offset === document.currentDifficultyOffset
        property var actionsAtClick: ({})
        readonly property string timeLabel: formatTime(targetSlot?.second ?? 0)
        readonly property string markerLabel: actionsAtClick.selection
            ? formatTime(actionsAtClick.start) + " \u2013 " + formatTime(actionsAtClick.end)
            : qsTrId("timeline.marker.point").arg(formatTime(actionsAtClick.marker ?? 0))
        function formatTime(second) {
            const ms = Math.round(Math.abs(second) * 1000)
            return (second < 0 ? "−" : "") + String(Math.floor(ms / 60000)).padStart(2, "0")
                + ":" + String(Math.floor(ms / 1000) % 60).padStart(2, "0")
                + "." + String(ms % 1000).padStart(3, "0")
        }
        function showAt(second, position, pointerSecond) {
            if (!parent || !document || document.currentDifficultyId <= 0 || root.sourceEditor.readonly
                    || root.sourceEditor.imeComposing || root.guideSettingsActive)
                return
            // A render snapshot may still describe the previous edit. Only comments need its offsets.
            const slot = timelineItem.commentTarget(second, root.sourceEditor.text, document.currentDifficultyOffset)
            const actions = root.sourceEditor.prepareTimelineActions(pointerSecond)
            if (slot.position === undefined && !actions.drop && !actions.vig && !actions.demo) return
            pending = null
            difficulty = document.currentDifficultyId
            revision = document.documentRevision
            generation = document.documentOpenGeneration
            offset = document.currentDifficultyOffset
            actionsAtClick = actions
            targetSlot = slot.position !== undefined ? slot : null
            contentItem.forceLayout()
            const point = timelineItem.mapToItem(parent, position)
            x = Math.max(0, Math.min(point.x, parent.width - width))
            y = Math.max(0, Math.min(point.y, parent.height - measuredHeight()))
            open()
        }
        onClosed: {
            const entry = pending
            pending = null
            if (!entry || !root.visible) return
            if (entry.operation) {
                const error = current ? root.sourceEditor.applyTimelineAction(entry.operation)
                    : qsTrId("timeline.comment.stale")
                if (error) root.ToolTip.show(error, 3500)
                else if (entry.operation === "demo") root.ToolTip.show(qsTrId("timeline.demo.saved"), 2500)
                return
            }
            if (!current) return
            commentDialog.position = entry.position
            commentDialog.existing = entry.text !== undefined
            commentField.text = entry.text ?? ""
            commentDialog.failed = false
            commentDialog.open()
        }
        AppMenuItem {
            text: qsTrId("timeline.comment.add")
            enabled: commentMenu.current && !!commentMenu.targetSlot
            shortcutText: enabled ? commentMenu.timeLabel : ""
            onTriggered: commentMenu.pending = commentMenu.targetSlot
        }
        AppMenuSeparator {}
        AppMenuItem {
            objectName: "timelineSetDrop"
            text: qsTrId("timeline.marker.drop")
            enabled: commentMenu.current && commentMenu.actionsAtClick.drop === true
            shortcutText: enabled ? commentMenu.markerLabel : ""
            onTriggered: commentMenu.pending = {operation: "drop"}
        }
        AppMenuItem {
            objectName: "timelineSetDemo"
            text: qsTrId("timeline.marker.demo")
            enabled: commentMenu.current && commentMenu.actionsAtClick.demo === true
            shortcutText: enabled ? commentMenu.formatTime(commentMenu.actionsAtClick.start)
                + " \u2013 " + commentMenu.formatTime(commentMenu.actionsAtClick.end)
                : qsTrId("timeline.demo.invalid")
            onTriggered: commentMenu.pending = {operation: "demo"}
        }
        AppMenuItem {
            objectName: "timelineSetVig"
            text: qsTrId("timeline.marker.vig")
            enabled: commentMenu.current && commentMenu.actionsAtClick.vig === true
            shortcutText: enabled ? commentMenu.markerLabel : qsTrId("timeline.marker.invalid")
            onTriggered: commentMenu.pending = {operation: "vig"}
        }
        Instantiator {
            model: commentMenu.targetSlot?.comments ?? []
            delegate: AppMenuItem {
                required property var modelData
                text: qsTrId("timeline.comment.edit")
                shortcutText: {
                    const label = modelData.text.replace(/</g, "＜").replace(/>/g, "＞")
                    return label.length > 22 ? label.slice(0, 21) + "…" : label
                }
                onTriggered: commentMenu.pending = modelData
            }
            onObjectAdded: (index, item) => commentMenu.insertItem(index, item)
            onObjectRemoved: (index, item) => commentMenu.removeItem(item)
        }
    }

    AppDialog {
        id: commentDialog
        objectName: "timelineCommentDialog"
        preferredHeight: implicitHeight
        property int position: -1
        property bool existing: false
        property bool failed: false
        readonly property bool canSave: commentMenu.current && commentField.text.trim().length > 0
        title: (existing ? qsTrId("timeline.comment.edit") : qsTrId("timeline.comment.add"))
            + "   " + commentMenu.timeLabel
        function save(remove) {
            if (!commentMenu.current || (remove ? !existing : !canSave)) return
            if (root.sourceEditor.applyTimelineComment(position, existing, remove ? "" : commentField.text,
                    commentMenu.difficulty, commentMenu.revision, commentMenu.generation))
                accept()
            else
                failed = true
        }
        onOpened: {
            commentField.forceActiveFocus()
            commentField.selectAll()
        }
        body: Column {
            spacing: Theme.panelPadding
            AppTextField {
                id: commentField
                objectName: "timelineCommentField"
                width: parent.width
                Accessible.name: commentDialog.title
                onTextEdited: commentDialog.failed = false
                onAccepted: commentDialog.save(false)
            }
            Label {
                width: parent.width
                visible: !commentDialog.closing && (commentDialog.failed || !commentMenu.current)
                text: !commentMenu.current ? qsTrId("timeline.comment.stale") : qsTrId("timeline.comment.invalid")
                color: Theme.colors.syntax.error
                wrapMode: Text.Wrap
            }
        }
        footer: DialogFooter {
            choices: {
                const actions = []
                if (commentDialog.existing)
                    actions.push({ id: "delete", label: qsTrId("timeline.comment.delete"),
                        role: "destructive", enabled: commentMenu.current })
                actions.push({ id: "reject", label: qsTrId("action.cancel") })
                actions.push({ id: "accept", label: qsTrId("action.ok"), role: "accept",
                    enabled: commentDialog.canSave })
                return actions
            }
            onChosen: id => {
                if (id === "reject") commentDialog.reject()
                else commentDialog.save(id === "delete")
            }
        }
    }

    Tooltip {
        id: timelineMarkerTooltip
        parent: Overlay.overlay
        visible: !commentMenu.visible && !commentDialog.visible && timelineItem.hoverTooltipText.length > 0
        text: timelineItem.hoverTooltipText
        width: Math.min(implicitWidth, 460, Math.max(0, (parent?.width ?? 0) - 12))
        contentItem: Text {
            text: timelineMarkerTooltip.text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            maximumLineCount: 10
            elide: Text.ElideRight
            font.family: Theme.uiFont
            font.pixelSize: Theme.uiFontSize
            color: Theme.colors.text.primary
        }
        x: {
            const position = timelineItem.mapToItem(parent, timelineItem.hoverTooltipPosition)
            return position.x + 12
        }
        y: {
            const position = timelineItem.mapToItem(parent, timelineItem.hoverTooltipPosition)
            return position.y + 16
        }
    }

    // Vertical lanes use both ends of the view for keys or notes. Reuse spare tab
    // space when docked, otherwise reserve a row outside the interactive surface.
    Rectangle {
        id: controlsFooter
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: root.verticalTimeline && !timelineControlsDock.inTabStrip
            ? timelineControlsDock.implicitHeight + 2 * Theme.chromePadding : 0
        color: Theme.surfaceColor(Theme.colors.background.panel)
    }

    Item {
        id: timelineControlsDock
        objectName: "timelineControlsDock"
        readonly property Item stripSpace: root.verticalTimeline ? (root.parent?.tabStripSpace ?? null) : null
        readonly property bool inTabStrip: !!stripSpace && stripSpace.height >= implicitHeight
            && stripSpace.width >= implicitWidth + 2 * Theme.chromePadding
        parent: inTabStrip ? stripSpace : root.verticalTimeline ? controlsFooter : root
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: root.verticalTimeline
            ? Math.min(Theme.rowPaddingX, Math.max(0, (parent.width - width) / 2)) : 10
        anchors.bottomMargin: root.verticalTimeline ? (parent.height - height) / 2 : 8
        transformOrigin: Item.Right
        scale: root.verticalTimeline && implicitWidth > 0 ? Math.min(1, parent.width / implicitWidth) : 1
        z: 5
        visible: timelineItem.visible
        implicitWidth: dockRow.implicitWidth + 8
        implicitHeight: Math.max(zoomButton.height, brightnessButton.implicitHeight) + 6

        function placeMenu(menu, fallbackX) {
            const overlay = root.Overlay.overlay
            menu.x = fallbackX
            if (!root.verticalTimeline || inTabStrip || !overlay) return
            const bounds = root.mapToItem(overlay, 0, 0, root.width, root.height)
            const right = bounds.x + bounds.width + Theme.menuPadding
            const left = bounds.x - Theme.menuPadding - menu.width
            if (right + menu.width <= overlay.width)
                menu.x = menu.parent.mapFromItem(overlay, right, 0).x
            else if (left >= 0)
                menu.x = menu.parent.mapFromItem(overlay, left, 0).x
        }

        readonly property bool engaged: dockHover.hovered
            || dockBlocker.containsMouse
            || zoomButton.hovered
            || zoomButton.activeFocus
            || zoomButton.menuActive
            || brightnessButton.hovered
            || brightnessButton.activeFocus
            || settingsMenu.active
            || root.guideSettingsActive

        opacity: root.verticalTimeline ? 1 : engaged ? 0.96 : 0.48

        Behavior on opacity {
            enabled: Theme.animationsEnabled
            NumberAnimation { duration: Theme.animDuration(150); easing.type: Easing.OutCubic }
        }

        HoverHandler {
            id: dockHover
        }

        MouseArea {
            id: dockBlocker
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.AllButtons
            preventStealing: true
            onPressed: mouse => { mouse.accepted = true }
            onWheel: wheel => { wheel.accepted = true }
        }

        Rectangle {
            anchors.fill: parent
            radius: Theme.controlRadius + 2
            readonly property color baseTone: Theme.colors.background.elevated
            color: Qt.rgba(
                baseTone.r,
                baseTone.g,
                baseTone.b,
                Theme.darkTheme
                    ? (timelineControlsDock.engaged ? 0.84 : 0.62)
                    : (timelineControlsDock.engaged ? 0.90 : 0.72))
            border.width: 1 / Screen.devicePixelRatio
            border.color: Theme.floatingBorderColor
            border.pixelAligned: false

            Behavior on color {
                enabled: Theme.animationsEnabled
                ColorAnimation { duration: Theme.animDuration(150); easing.type: Easing.OutCubic }
            }
        }

        Row {
            id: dockRow
            anchors.centerIn: parent
            spacing: 4

            TimelineZoomControl {
                id: zoomButton
                anchors.verticalCenter: parent.verticalCenter
                borderless: true
                height: Theme.compactControlHeight
                stateBridge: root.timelineSession.stateBridge
                onMenuOpening: menu => timelineControlsDock.placeMenu(menu, 0)
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 1 / Screen.devicePixelRatio
                height: 14
                color: Theme.floatingBorderColor
            }

            IconButton {
                id: brightnessButton
                objectName: "timelineSettingsButton"
                anchors.verticalCenter: parent.verticalCenter
                compact: true
                iconSource: Qt.resolvedUrl("icons/sliders-horizontal-fill.svg")
                filledIconSource: Qt.resolvedUrl("icons/sliders-horizontal-fill.svg")
                iconWidth: 15
                iconHeight: 15
                tooltip: qsTrId("qml.timeline_settings")
                active: settingsMenu.active
                Accessible.description: qsTrId("qml.open_timeline_settings")
                onClicked: {
                    if (settingsMenu.active) {
                        settingsMenu.close()
                        return
                    }
                    settingsMenu.openAt(brightnessButton)
                }
            }
        }
    }

    TimelineSettingsMenu {
        id: settingsMenu
        onAboutToShow: timelineControlsDock.placeMenu(settingsMenu, brightnessButton.width - width)
        stateBridge: root.timelineSession.stateBridge
        timelineSession: root.timelineSession
        preferences: root.preferences
        // The modal guide owns input and Escape while demonstrating this menu.
        focus: !root.guideSettingsActive
        closePolicy: root.guideSettingsActive ? Popup.NoAutoClose
            : Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        z: root.guideSettingsActive ? 99 : 0
    }

    // The panel bounds let the HUD extend above a compact note viewport.
    PreviewRateToast {
        anchors.fill: parent
        noteViewportRect: Qt.rect(
            timelineItem.x + timelineItem.noteViewportRect.x,
            timelineItem.y + timelineItem.noteViewportRect.y,
            timelineItem.noteViewportRect.width,
            timelineItem.noteViewportRect.height)
        previewSession: root.previewSession
    }

}
