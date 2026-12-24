pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import MiaCode.UI

Item {
    id: root

    required property Item backgroundSource
    required property point backgroundOffset
    required property var viewState
    required property var documentSession
    required property var analysisSession
    property var shortcuts: null
    property var handOrderService: null
    required property var preferences
    required property var previewSession
    required property var previewSettings
    required property var commands
    required property var timelineSession
    required property var preferencesModel
    required property var pages
    required property var editorController
    required property var editorSync
    required property var latency
    required property var net
    required property var netUpload
    required property Component floatingEditorShortcuts
    property var libraryModel: null
    function showLibrary() {
        workspaceDock.setPanelShown("library", true)
        workspaceDock.activate("library")
        const window = workspaceDock.windowFor("library")
        if (window) {
            if (window.visibility === Window.Minimized) window.showNormal()
            window.raise()
            window.requestActivate()
        }
    }
    function showCurrentChartBatch() {
        if (!libraryModel?.currentChartPath) return
        showLibrary()
        Qt.callLater(() => libraryBrowser.item?.openCurrentBatch())
    }
    function flushLibrary() { return !libraryBrowser.item || libraryBrowser.item.flush() }
    property bool compact: false
    property bool timelineGuideActive: false
    property bool workspaceShortcutsEnabled: true
    property string documentTitle: ""
    readonly property alias workspace: workspaceDock
    readonly property Item dockSidebar: sidebar
    readonly property WorkbenchPreviewPane preview: previewDetached ? detachedPreview : workspacePreview
    readonly property Item previewPaneItem: preview
    readonly property Item dockEditorPane: editorPane
    readonly property Item dockExportPage: exportVideoPage
    readonly property Item navigationItem: navigationRail
    readonly property Item chartSidebarItem: sidebar.chartSidebarItem
    readonly property Item sourceEditorItem: editorPane.sourceEditorItem
    readonly property Item difficultyFieldsItem: editorPane.difficultyFieldsItem
    readonly property Item transportItem: preview.transportItem
    readonly property Item timelineGuideItem: timelinePanel.timelineGuideItem
    readonly property Item timelineSettingsGuideItem: timelinePanel.timelineSettingsGuideItem
    readonly property Item renderModeItem: preview.renderModeItem
    readonly property bool renderModeMenuAvailable: preview.renderModeMenuAvailable
    readonly property bool previewDetached: root.preferences.previewDetached
    readonly property Item settingsDialogParent: root.previewDetached
        ? detachedPreviewWindow.Overlay.overlay : root.Overlay.overlay
    property bool previewSurfaceMoving: false
    readonly property rect activityBarMaterialRect: Qt.rect(0, 0,
        navigationRail.width + (workspaceDock.nativeFrameItem?.sidebarMaterialWidth ?? 0), height)
    readonly property bool bottomPanelAnimating: workspaceDock.nativeFrameItem?.bottomPanelAnimating ?? false
    readonly property real minimumEditorWidth: Math.max(editorPane.minimumWidth,
        workspaceDock.nativeFrameItem?.bottomMinimumWidth ?? 0)
    readonly property real minimumWorkspaceWidth: previewDetached || !previewPanelShown ? minimumEditorWidth
        : Math.max(620, minimumEditorWidth + preview.minimumWidth + Theme.splitDividerThickness)
    readonly property real expandedSidebarWidth: navigationRail.width + preferences.sidebarWidth
        + Theme.splitDividerThickness + (preferences.efficientSidebarEnabled ? 20 : 0)
    readonly property real bottomMinimumHeight: Theme.controlMinHeight + 4 + timelinePanel.minimumHeight
    readonly property var inputContext: editorPane.inputContext
    readonly property real minimumHeight: Math.max(
        180 + (bottomPanelEffectivelyVisible ? bottomMinimumHeight + Theme.splitDividerThickness : 0),
        previewDetached || !previewPanelShown ? 0 : preview.minimumHeight)
    readonly property bool canUndo: editorPane.canUndo
    readonly property bool canRedo: editorPane.canRedo
    readonly property bool canCut: editorPane.canCut
    readonly property bool canCopy: editorPane.canCopy
    readonly property bool canPaste: editorPane.canPaste
    readonly property bool canTransform: editorPane.canTransform
    readonly property string chartPanelWithFocus: {
        const focus = root.inputContext?.activeWindow?.activeFocusItem
        if (workspaceDock.isWithin(focus, preview)) return "preview"
        if (workspaceDock.isWithin(focus, timelinePanel)) return "timeline"
        return ""
    }
    readonly property bool normalizationAvailable: editorPane.normalizationAvailable
    readonly property string selectionBeatStatusText: editorPane.selectionBeatStatusText
    readonly property string selectionBeatTooltipText: editorPane.selectionBeatTooltipText
    readonly property bool chartPanelMode: root.viewState.difficultyEditorActive || root.viewState.latencyEditorActive
    readonly property bool syntaxVisible: chartPanelMode && workspaceDock.panelShown("validation")
        && timelineSession.validationTabVisible
    readonly property bool muriVisible: chartPanelMode && workspaceDock.panelShown("muri")
        && timelineSession.muriTabVisible
    readonly property bool playChecksVisible: workspaceDock.panelShown("play_checks")
    readonly property bool timelineVisible: chartPanelMode && workspaceDock.panelShown("timeline")
        && timelineSession.timelineTabVisible
    readonly property bool bottomPanelEffectivelyVisible: timelineVisible || syntaxVisible || muriVisible || playChecksVisible
    readonly property bool verticalTimeline: preferences.timelineLayoutMode !== "horizontal"
    readonly property bool previewOnLeft: preferencesModel.previewOnLeft
    readonly property bool previewPanelShown: workspaceDock.panelShown("preview")
    readonly property bool exportVideoActive: root.pages.activePageId === "export"
    property bool peekDismissOnPress: false
    signal workspacePressed()
    signal openRequested()
    signal settingsRequested()
    signal completionSettingsRequested(string group)
    signal audioSettingsRequested()
    signal previewSettingsRequested()
    signal mediaToolRequested(string toolId)

    onTimelineGuideActiveChanged: {
        if (timelineGuideActive)
            workspaceDock.activate("timeline")
    }

    function showBottomPanel() {
        root.preferences.bottomPanelVisible = true
        if (!root.bottomPanelEffectivelyVisible && root.timelineSession.timelineTabVisible)
            workspaceDock.setPanelShown("timeline", true)
    }

    function showMediaToolsMenu() {
        sidebar.showMediaToolsMenu()
        workspaceDock.activate("sidebar")
    }

    function undo() {
        editorPane.undo()
    }

    function redo() {
        editorPane.redo()
    }

    function cut() {
        editorPane.cut()
    }

    function copy() {
        editorPane.copy()
    }

    function paste() {
        editorPane.paste()
    }

    function requestCloseActiveEditor() {
        editorPane.requestCloseActiveEditor()
    }

    function selectAll() {
        editorPane.selectAll()
    }

    function showFindReplace() {
        editorPane.openFindReplace()
    }

    function selectCurrentLine() {
        editorPane.selectCurrentLine()
    }

    function canNormalizeChart() {
        return editorPane.canNormalizeChart()
    }

    function normalizationSelectionDescription() {
        return editorPane.normalizationSelectionDescription()
    }

    function applyNormalization(options) {
        return editorPane.applyNormalization(options)
    }

    function applyChartTransform(opId, sourcePanel) {
        const panel = sourcePanel || root.chartPanelWithFocus || editorPane.noteSelectionPanel()
        const viewport = panel === "preview" && preview.visible ? preview.chartViewport()
            : panel === "timeline" && timelinePanel.visible ? timelinePanel.chartViewport() : undefined
        return editorPane.applyChartTransform(opId, viewport)
    }

    function showDetachedPreview() {
        if (detachedPreviewWindow.visibility === Window.Minimized)
            detachedPreviewWindow.windowChrome.showRestored()
        detachedPreviewWindow.raise()
        detachedPreviewWindow.requestActivate()
    }

    function toggleRenderModeMenu() {
        if (!preview.renderModeMenuAvailable)
            return
        if (root.previewDetached) root.showDetachedPreview()
        preview.toggleRenderModeMenu()
    }

    function detachPreview(position) {
        if (!root.previewPanelShown) {
            root.preferences.previewDetached = true
            return
        }
        preview.closeMenus()
        root.previewSurfaceMoving = true
        root.preferences.previewDetached = true
        detachedPreviewWindow.windowChrome.showRestored()
        if (position) {
            detachedPreviewWindow.x = position.x - 48
            detachedPreviewWindow.y = position.y - 16
        }
        root.showDetachedPreview()
        Qt.callLater(root.finishPreviewMove)
    }

    function dockPreview() {
        preview.closeMenus()
        root.previewSurfaceMoving = true
        detachedPreviewWindow.windowChrome.saveWindowState()
        detachedPreviewWindow.hide()
        root.preferences.previewDetached = false
        root.Window.window.requestActivate()
        Qt.callLater(root.finishPreviewMove)
    }

    Connections {
        target: root.Window.window
        function onVisibleChanged() {
            if (root.Window.window.visible && root.previewDetached && root.previewPanelShown && !detachedPreviewWindow.visible)
                root.detachPreview()
        }
    }

    onPreviewPanelShownChanged: {
        if (!root.previewDetached || !detachedPreviewWindow.windowChrome || !root.Window.window?.visible)
            return
        if (root.previewPanelShown) {
            root.detachPreview()
        } else {
            preview.closeMenus()
            detachedPreviewWindow.windowChrome.saveWindowState()
            detachedPreviewWindow.hide()
        }
    }

    function finishPreviewMove() {
        root.previewSurfaceMoving = false
        preview.forceActiveFocus()
    }

    function previewGeometry() {
        const rect = detachedPreviewWindow.windowChrome.normalWindowGeometry()
        return { x: rect.x, y: rect.y, width: rect.width, height: rect.height }
    }

    function restorePreviewGeometry(geometry) {
        const rect = preferences.boundedWorkspaceWindowGeometry(Qt.rect(geometry.x, geometry.y, geometry.width, geometry.height))
        if (workspaceDock.windowMaximized(detachedPreviewWindow)) detachedPreviewWindow.showNormal()
        detachedPreviewWindow.x = rect.x
        detachedPreviewWindow.y = rect.y
        detachedPreviewWindow.width = rect.width
        detachedPreviewWindow.height = rect.height
    }

    ComparisonPreviewPanels {
        comparisons: root.previewSession?.comparisons ?? null
        workspaceWindow: root.Window.window
        primaryPane: preview
        dock: workspaceDock
        canvasRatio: preview.canvasAspectRatio
        freeAspect: preview.freeAspectActive
        comparisonsVisible: !root.exportVideoActive && !preview.latencyActive
    }
    component WorkbenchPreviewPane: PreviewPane {
        anchors.fill: parent
        documentAvailable: root.documentSession.hasDocument
        surfaceActive: visible && detached === root.previewDetached
        visible: root.previewPanelShown && detached === root.previewDetached
        transportMirrored: root.previewOnLeft
        previewSession: root.previewSession
        preferences: root.preferences
        exportSession: root.pages.exportSession
        exportPageActive: root.exportVideoActive
        latencyActive: root.viewState.latencyEditorActive
                       && root.pages.activePageId === "latency"
        onDetachRequested: root.detachPreview(null)
        onDockRequested: root.dockPreview()
        onPlayChecksRequested: {
            root.preferences.bottomPanelVisible = true
            workspaceDock.setPanelShown("play_checks", true)
            workspaceDock.activate("play_checks")
        }
    }

    WorkbenchPreviewPane {
        id: workspacePreview
        objectName: "workspacePreviewPane"
        parent: workspaceDock.hostFor("preview")
    }
    WorkbenchPreviewPane {
        id: detachedPreview
        objectName: "detachedPreviewPane"
        parent: detachedPreviewContent
        detached: true
    }

    AppWindow {
        id: detachedPreviewWindow
        readonly property bool panelMaximizeKeyActive: visible && workspaceDock.keyboardAllowed(detachedPreviewWindow)
        objectName: "detachedPreviewWindow"
        platform: root.Window.window ? root.Window.window.platform : null
        windowChrome: root.Window.window
            ? root.Window.window.applicationContext.detachedPreviewWindowChrome : null
        property bool alwaysOnTop: true
        onAlwaysOnTopChanged: if (windowChrome) windowChrome.setAlwaysOnTop(alwaysOnTop)
        staysOnTop: alwaysOnTop
        fallbackColor: Theme.colors.background.panel
        manageTopMaterialRegion: true
        topMaterialThickness: detachedTitleBar.visible
            ? detachedTitleBar.height + detachedToolBar.height : 0
        readonly property bool settingsInTitleBar: Qt.platform.os !== "windows"
        readonly property string captionTitle: root.documentTitle.length > 0
            ? (root.documentSession.dirty ? "* " : "") + root.documentTitle
            : qsTrId("preview.window.title")
        title: captionTitle.replace(/ — /g, " - ") + (root.documentTitle.length > 0
            ? " - " + qsTrId("preview.window.title") : "")
        transientParent: null
        visible: false
        width: 560
        height: 680
        minimumWidth: Math.min(Screen.desktopAvailableWidth, Math.ceil(preview.minimumWidth * Theme.uiScale))
        minimumHeight: Math.min(Screen.desktopAvailableHeight,
            Math.ceil((preview.minimumHeight + detachedTitleBar.height + detachedToolBar.height) * Theme.uiScale))
        onClosing: root.dockPreview()

        WindowTitleBar {
            id: detachedTitleBar
            color: Theme.chromeSurfaceColor(Theme.colors.background.titleBar,
                detachedPreviewWindow.nativeMaterialActive)
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            visible: detachedPreviewWindow.visibility !== Window.FullScreen
            height: visible ? implicitHeight : 0
            hostWindow: detachedPreviewWindow
            windowChrome: detachedPreviewWindow.windowChrome
            platform: detachedPreviewWindow.platform
            applicationMenusVisible: false
            titleText: detachedPreviewWindow.captionTitle

            Row {
                id: detachedSettingsActions
                parent: detachedPreviewWindow.settingsInTitleBar ? detachedTitleBar.trailingHost : detachedToolBar
                x: detachedPreviewWindow.settingsInTitleBar ? 0 : parent.width - width - 8
                height: parent.height
                spacing: Theme.toolbarButtonSpacing
                z: 2

                TextMetrics {
                    id: detachedAudioSettingsMetrics
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.uiFontSize
                    text: qsTrId("action.audio_settings")
                }

                TextMetrics {
                    id: detachedPreviewSettingsMetrics
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.uiFontSize
                    text: qsTrId("action.video_settings")
                }

                readonly property real expandedActionsWidth:
                    Theme.toolbarLabeledButtonWidth(detachedAudioSettingsMetrics)
                    + Theme.toolbarLabeledButtonWidth(detachedPreviewSettingsMetrics)
                    + Theme.toolbarButtonWidth + 2 * Theme.toolbarButtonSpacing
                readonly property bool settingsLabelsCollapsed: detachedPreviewWindow.settingsInTitleBar
                    ? detachedTitleBar.fullTitleWidth > Math.max(0,
                        detachedTitleBar.width
                        - (detachedTitleBar.leadingToolAreaWidth + detachedTitleBar.menuGap)
                        - (detachedTitleBar.captionButtonsWidth + expandedActionsWidth + 8 + detachedTitleBar.menuGap))
                    : detachedToolBar.width < expandedActionsWidth + 16

                component DetachedToolButton: IconButton {
                    width: label.length > 0 ? implicitWidth : Theme.toolbarButtonWidth
                    height: Math.min(Theme.toolbarButtonHeight, detachedSettingsActions.height)
                    iconWidth: Theme.toolbarButtonIconSize
                    iconHeight: Theme.toolbarButtonIconSize
                    anchors.verticalCenter: parent.verticalCenter
                    stateColors: Theme.chromeStateColorsFor(detachedPreviewWindow.nativeMaterialActive)
                }

                DetachedToolButton {
                    objectName: "detachedPreviewAudioSettingsButton"
                    iconSource: Qt.resolvedUrl("icons/audio-settings.svg")
                    label: detachedSettingsActions.settingsLabelsCollapsed ? "" : qsTrId("action.audio_settings")
                    tooltip: qsTrId("action.audio_settings")
                    onClicked: root.audioSettingsRequested()
                }

                DetachedToolButton {
                    objectName: "detachedPreviewPreviewSettingsButton"
                    iconSource: Qt.resolvedUrl("icons/preview-settings.svg")
                    label: detachedSettingsActions.settingsLabelsCollapsed ? "" : qsTrId("action.video_settings")
                    tooltip: qsTrId("action.video_settings")
                    onClicked: root.previewSettingsRequested()
                }

                DetachedToolButton {
                    objectName: "detachedPreviewAlwaysOnTopButton"
                    iconSource: Qt.resolvedUrl("icons/pin.svg")
                    filledIconSource: Qt.resolvedUrl("icons/pin-filled.svg")
                    highlightWhenActive: false
                    checkable: true
                    checked: detachedPreviewWindow.alwaysOnTop
                    tooltip: checked ? qsTrId("preview.window.disable_always_on_top")
                                     : qsTrId("preview.window.always_on_top")
                    Accessible.name: qsTrId("preview.window.always_on_top")
                    onToggled: detachedPreviewWindow.alwaysOnTop = checked
                }
            }
        }

        Rectangle {
            id: detachedToolBar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: detachedTitleBar.bottom
            visible: !detachedPreviewWindow.settingsInTitleBar && detachedTitleBar.visible
            height: visible ? Theme.windowChromeRowHeight : 0
            color: Theme.chromeSurfaceColor(Theme.colors.background.activityBar,
                detachedPreviewWindow.nativeMaterialActive)

            WindowGestureArea {
                anchors.fill: parent
                hostWindow: detachedPreviewWindow
                windowChrome: detachedPreviewWindow.windowChrome
            }
        }

        Item {
            id: detachedPreviewContent
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: detachedToolBar.bottom
            anchors.bottom: parent.bottom

            DockPanelGrip {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                workspace: workspaceDock
                panelId: "preview"
            }
        }

        Shortcut {
            sequences: [StandardKey.Close]
            enabled: root.Window.window.windowCommandsEnabled
            onActivated: detachedPreviewWindow.close()
        }

        Shortcut {
            sequences: ["`", "Ctrl+`"]
            autoRepeat: false
            enabled: detachedPreviewWindow.visible && workspaceDock.keyboardAllowed(detachedPreviewWindow)
            onActivated: workspaceDock.togglePanelMaximization("preview", detachedPreviewWindow)
        }

        ShortcutBindings {
            shortcuts: root.Window.window.applicationContext.shortcuts
            commands: root.commands
            previewSession: root.previewSession
            inputContext: root.Window.window.inputContext
            commandsEnabled: root.Window.window.windowCommandsEnabled && root.Window.window.workbenchCommandsAllowed
            playbackCommandsEnabled: root.Window.window.playbackCommandsEnabled
            chartCommandsEnabled: root.viewState.difficultyEditorActive && !root.exportVideoActive
            handOrderCommandsEnabled: root.previewSession.handOrderFeaturesEnabled && root.canTransform
            onChartTransformRequested: opId => root.applyChartTransform(opId, "preview")
        }

        UiScaleShortcuts {
            shortcuts: root.Window.window.applicationContext.shortcuts
            preferencesModel: root.preferencesModel
            commandsEnabled: root.Window.window.windowCommandsEnabled
        }

        Shortcut {
            sequence: "Escape"
            enabled: root.Window.window.windowCommandsEnabled
                && detachedPreviewWindow.visibility === Window.FullScreen
            onActivated: detachedPreviewWindow.windowChrome.showRestored()
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: !workspaceDock.useNativeFrame && !Theme.backgroundActive
        color: Theme.surfaceColor(Theme.colors.background.panel)
        z: -1
    }

    ActivityBar {
        id: navigationRail
        objectName: "workbenchActivityBar"
        width: implicitWidth
        height: parent.height
        activeView: workspaceDock.activePanel === "library" ? "library" : root.viewState.activeSidebarView
        documentAvailable: root.documentSession.hasDocument
        color: Theme.chromeSurfaceColor(Theme.colors.background.activityBar)
        onViewRequested: viewId => {
            if (viewId === "library") {
                root.showLibrary()
                return
            }
            sidebar.activateView(viewId, sidebar.visible && root.viewState.sidebarVisible)
            if (root.viewState.sidebarVisible)
                workspaceDock.activate("sidebar")
        }
        onSettingsRequested: root.settingsRequested()
    }

    Sidebar {
        id: sidebar
        parent: workspaceDock.hostFor("sidebar")
        anchors.fill: parent
        viewState: root.viewState
        documentSession: root.documentSession
        preferences: root.preferences
        commands: root.commands
        pages: root.pages
        opensDrawer: root.compact && !workspaceDock.isFloating("sidebar")
        onMediaToolRequested: toolId => root.mediaToolRequested(toolId)
    }

    WorkbenchDock {
        id: workspaceDock
        anchors.left: navigationRail.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        preferences: root.preferences
        preferencesModel: root.preferencesModel
        nativeFrame: nativeFrameComponent
        nativePreviewWindow: detachedPreviewWindow
        keyboardShortcutsEnabled: root.workspaceShortcutsEnabled
        compactSidebarShown: root.compact && !isFloating("sidebar") ? root.viewState.compactPanel === "sidebar" : undefined
        issueCounts: ({
            validation: { errors: root.documentSession.syntaxErrorCount, warnings: root.documentSession.syntaxWarningCount },
            muri: { errors: root.analysisSession.muriIssueCount, warnings: root.analysisSession.muriWarningCount },
            play_checks: { errors: 0, warnings: root.analysisSession.playIssueCount }
        })
        simulatedPlay: root.previewSession.simulatedPlay
        defaultTree: builtinTree("default")
        libraryAvailable: !!root.libraryModel
        exportVideoActive: root.exportVideoActive
        playChecksAvailable: root.viewState.difficultyEditorActive && root.previewSession.simulatedPlay
            && root.previewSession.handOrderOverlayEnabled
        floatPreview: root.detachPreview
        dockPreview: root.dockPreview
        previewGeometry: root.previewGeometry
        restorePreviewGeometry: root.restorePreviewGeometry
        editorShortcuts: root.floatingEditorShortcuts
        comparisonPanels: root.previewSession?.comparisons?.panels ?? []
        availablePanels: {
            const panels = []
            if (panelShown("editor")) panels.push("editor")
            if (root.libraryModel && panelShown("library")) panels.push("library")
            if (root.previewPanelShown && !root.previewDetached) panels.push("preview")
            if (root.timelineVisible) panels.push("timeline")
            if (root.syntaxVisible) panels.push("validation")
            if (root.muriVisible) panels.push("muri")
            if (root.playChecksVisible) panels.push("play_checks")
            if (root.viewState.sidebarVisible && (!root.compact || isFloating("sidebar"))) panels.push("sidebar")
            return panels.concat(comparisonPanels.map(p => p.panelId))
        }
        onPanelActivated: panelId => {
            if (panelId === "timeline" || panelId === "validation" || panelId === "muri" || panelId === "play_checks")
                root.timelineSession.setCurrentTabId(panelId)
        }
        onPanelVisibilityChanged: (panelId, shown) => {
            if (panelId === "sidebar" && root.compact && !isFloating("sidebar"))
                root.viewState.compactPanel = shown ? "sidebar" : ""
        }
    }

    Item {
        anchors.fill: workspaceDock
        z: 10
        visible: root.peekDismissOnPress
        PointHandler {
            acceptedButtons: Qt.AllButtons
            onActiveChanged: if (active) root.workspacePressed()
        }
    }

    Connections {
        target: root.pages
        function onActivePageIdChanged() {
            if (root.pages.activePageId.length > 0)
                workspaceDock.setPanelShown("editor", true)
            workspaceDock.activate("editor")
        }
    }
    Connections {
        target: root.viewState
        function onActiveEditorKeyChanged() { workspaceDock.activate("editor") }
        function onSidebarVisibleChanged() {
            if (root.viewState.sidebarVisible)
                workspaceDock.activate("sidebar")
        }
    }

    Component {
        id: nativeFrameComponent

        NativeWorkspaceFrame {
            owner: root
            workspaceDock: root.workspace
            sidebar: root.dockSidebar
            preview: root.previewPaneItem
            editorPane: root.dockEditorPane
            exportVideoPage: root.dockExportPage
        }
    }

    Item {
        id: editorHost
        parent: workspaceDock.hostFor("editor")
        anchors.fill: parent
        clip: true

        EditorPane {
            id: editorPane
            libraryModel: root.libraryModel
            onCurrentChartBatchRequested: root.showCurrentChartBatch()
            anchors.fill: parent
            visible: !root.pages.overlayActive && !root.exportVideoActive
            editorController: root.editorController
            editorSync: root.editorSync
            analysisSession: root.analysisSession
            viewState: root.viewState
            documentSession: root.documentSession
            commands: root.commands
            preferences: root.preferences
            preferencesModel: root.preferencesModel
            shortcuts: root.shortcuts
            handOrderService: root.handOrderService
            latency: root.latency
            previewSession: root.previewSession
            net: root.net
            netUpload: root.netUpload
            pages: root.pages
            onOpenRequested: root.openRequested()
            onCompletionSettingsRequested: group => root.completionSettingsRequested(group)
        }

        ExportVideoPage {
            id: exportVideoPage
            anchors.fill: parent
            visible: root.exportVideoActive
            pages: root.pages
            previewSession: root.previewSession
            previewSettings: root.previewSettings
        }

        // Passive bottom-edge hover zone so the closed bottom panel can be
        // reopened in place without obstructing editor text, scrollbars, or clicks.
        Item {
            id: bottomPanelRevealZone
            readonly property bool available:
                (root.viewState.difficultyEditorActive || root.viewState.latencyEditorActive)
                && root.timelineSession.panelVisible
                && !root.bottomPanelEffectivelyVisible
                && !root.bottomPanelAnimating
                && !root.pages.overlayActive
                && !root.exportVideoActive
            readonly property bool reveal: available
                && !workspaceDock.maximizedPanel
                && (bottomRevealHover.hovered || bottomRevealPill.hovered || bottomRevealPill.visualFocus)

            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            width: 112
            height: 36
            z: 5
            visible: available

            HoverHandler {
                id: bottomRevealHover
                blocking: false
            }

            SidebarEdgePill {
                id: bottomRevealPill
                buttonObjectName: "bottomPanelRevealButton"
                horizontal: true
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 8
                iconSource: Qt.resolvedUrl("icons/chevron-down.svg")
                iconRotation: 180
                tooltip: qsTrId("qml.open_bottom_panel")
                interactive: bottomPanelRevealZone.reveal
                opacity: bottomPanelRevealZone.reveal ? 1 : 0
                visible: opacity > 0.01

                Behavior on opacity {
                    NumberAnimation { duration: Theme.animDuration(140); easing.type: Easing.OutCubic }
                }

                onClicked: root.showBottomPanel()
            }
        }
    }

    BottomPanel {
        panelId: "validation"
        preferences: root.preferences
        parent: workspaceDock.hostFor("validation")
        anchors.fill: parent
        visible: root.syntaxVisible
        analysisSession: root.analysisSession
        documentSession: root.documentSession
    }

    BottomPanel {
        panelId: "muri"
        preferences: root.preferences
        parent: workspaceDock.hostFor("muri")
        anchors.fill: parent
        visible: root.muriVisible
        analysisSession: root.analysisSession
        documentSession: root.documentSession
    }

    BottomPanel {
        panelId: "play_checks"
        preferences: root.preferences
        parent: workspaceDock.hostFor("play_checks")
        anchors.fill: parent
        visible: root.playChecksVisible
        analysisSession: root.analysisSession
        documentSession: root.documentSession
    }

    Connections {
        target: root.analysisSession
        function onRowActivated(difficultyId, revision, line, column, endColumn, second, playCheck) {
            workspaceDock.setPanelShown("editor", true)
            workspaceDock.activate("editor")
            editorPane.revealAnalysisRow(difficultyId, revision, line, column, endColumn, second, root.analysisSession, playCheck)
        }
    }

    Loader {
        id: libraryBrowser
        parent: workspaceDock.hostFor("library")
        anchors.fill: parent
        active: !!root.libraryModel
        visible: active && workspaceDock.panelPresent("library")
        sourceComponent: ChartLibraryPage {
            library: root.libraryModel
            normalizeZipDefault: root.preferences.autoNormalizeEnabled === true
            onEditorRequested: wholeSong => {
                if (wholeSong) root.viewState.openSongDifficulties(root.documentSession.difficulties, root.documentSession.currentDifficultyId)
                else root.viewState.openDifficultyEditor(root.documentSession.currentDifficultyId)
                workspaceDock.setPanelShown("editor", true)
                workspaceDock.activate("editor")
            }
            onRenderRequested: charts => {
                root.pages.exportSession?.appendLibraryBatch(charts)
                if (root.pages.openVideoExportPage("batch")) {
                    workspaceDock.setPanelShown("editor", true)
                    workspaceDock.activate("editor")
                }
            }
        }
    }

    TimelinePanel {
        id: timelinePanel
        parent: workspaceDock.hostFor("timeline")
        anchors.fill: parent
        visible: root.timelineVisible
        verticalTimeline: root.verticalTimeline
        guideSettingsActive: root.timelineGuideActive
        sourceEditor: root.sourceEditorItem?.inputItem ?? null
        preferences: root.preferences
        timelineSession: root.timelineSession
        previewSession: root.previewSession

        ShortcutBindings {
            shortcuts: root.shortcuts
            commands: root.commands
            previewSession: root.previewSession
            inputContext: root.inputContext
            commandsEnabled: timelinePanel.Window.window !== root.Window.window
                && root.Window.window.windowCommandsEnabled && root.Window.window.workbenchCommandsAllowed
            playbackCommandsEnabled: false
            chartCommandsEnabled: root.viewState.difficultyEditorActive && !root.exportVideoActive
            handOrderCommandsEnabled: root.previewSession.handOrderFeaturesEnabled && root.canTransform
            onChartTransformRequested: opId => root.applyChartTransform(opId, "timeline")
        }
    }

    // Defer installing the export preview audition until the bottom panel exit
    // animation finishes so its render-thread work does not stall the collapse.
    Binding {
        target: root.pages.exportSession
        property: "auditionDeferred"
        value: root.bottomPanelAnimating
        when: root.pages && root.pages.exportSession !== null
        restoreMode: Binding.RestoreNone
    }
}
