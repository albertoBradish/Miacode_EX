pragma ComponentBehavior: Bound

import QtQuick
import MiaCode.UI

Item {
    id: root

    required property var workspace
    required property var tabs
    required property string currentTabId

    readonly property int edgePadding: 6
    readonly property real outlineWidth: 1 / Screen.devicePixelRatio
    readonly property Item activeTab: {
        const index = root.tabs.indexOf(root.currentTabId)
        return index >= 0 && index < tabRepeater.count ? tabRepeater.itemAt(index) : null
    }

    function revealTab(tab) {
        if (!tab || !tabScroll.interactive) return
        if (tab.x < tabScroll.contentX)
            tabScroll.contentX = tab.x
        else if (tab.x + tab.width > tabScroll.contentX + tabScroll.width)
            tabScroll.contentX = tab.x + tab.width - tabScroll.width
    }
    onActiveTabChanged: Qt.callLater(root.revealTab, activeTab)
    onWidthChanged: Qt.callLater(root.revealTab, activeTab)

    readonly property int rowVerticalMargin:
        edgePadding - (Theme.controlMinHeight - Theme.controlHighlightHeight) / 2
    readonly property int rowHorizontalMargin: edgePadding - Theme.chromeInsetX
    readonly property real minimumWidth: tabRow.width + 2 * rowHorizontalMargin
    implicitHeight: Theme.controlMinHeight + 2 * rowVerticalMargin

    function tabBefore(position) {
        const x = mapToItem(tabRow, position).x
        for (let i = 0; i < tabRepeater.count; ++i) {
            const tab = tabRepeater.itemAt(i)
            if (tab && x < tab.x + tab.width / 2)
                return root.tabs[i]
        }
        return ""
    }

    Flickable {
        id: tabScroll
        anchors.fill: parent
        anchors.topMargin: root.rowVerticalMargin
        anchors.bottomMargin: root.rowVerticalMargin
        anchors.leftMargin: root.rowHorizontalMargin
        anchors.rightMargin: root.rowHorizontalMargin
        contentWidth: tabRow.width
        contentHeight: height
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentWidth > width
        clip: interactive

        // Track the active dock tab without taking pointer ownership from its drag handler.
        Rectangle {
            y: tabRow.height - height
            x: root.activeTab ? root.activeTab.x : 0
            width: root.activeTab ? root.activeTab.width : 0
            height: 2 * root.outlineWidth
            color: Theme.colors.accent.primary
            z: 1
            Behavior on x {
                enabled: Theme.animationsEnabled && root.visible
                NumberAnimation { duration: Theme.tabSlideDuration; easing.type: Easing.OutCubic }
            }
            Behavior on width {
                enabled: Theme.animationsEnabled && root.visible
                NumberAnimation { duration: Theme.tabSlideDuration; easing.type: Easing.OutCubic }
            }
        }

        Row {
            id: tabRow
            spacing: 4

            Repeater {
                id: tabRepeater
                model: root.tabs

                DockPanelTab {
                    id: dockTab
                    required property string modelData
                    panelId: modelData
                    workspace: root.workspace
                    checked: panelId === root.currentTabId
                    onActiveFocusChanged: if (activeFocus) root.revealTab(dockTab)
                }
            }
        }
    }
}
