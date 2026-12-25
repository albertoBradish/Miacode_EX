pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQml.Models
import MiaCode.UI

Item {
    id: root

    required property var slider
    property var structure: null
    readonly property bool available: structure !== null && structure.available
    readonly property real railCenter: slider.topPadding + slider.availableHeight / 2
    readonly property color markerColor: Theme.darkTheme ? "#ead28c" : "#8d752e"

    function xAt(second) {
        return slider.handle ? slider.leftPadding + slider.positionForValue(second) : 0
    }

    function closeEditor() { dropMenu.close() }

    MouseArea {
        anchors.fill: parent
        enabled: root.available
        acceptedButtons: Qt.RightButton
        onClicked: mouse => dropMenu.popup(mouse.x, mouse.y)
    }
    HoverHandler { id: sliderHover }
    ToolTip.visible: root.available && sliderHover.hovered && !dropMenu.active
    ToolTip.delay: 650
    ToolTip.text: root.available ? root.structure.status + "\n" + qsTrId("structure.determine") + " \u00b7 Shift+F10" : ""
    Shortcut {
        sequences: ["Shift+F10", "Menu"]
        enabled: root.available && root.slider.activeFocus && !dropMenu.active
        onActivated: dropMenu.popup(root.width / 2, root.railCenter)
    }
    Connections {
        target: root.structure
        function onDeterminationFeedback(message) { root.ToolTip.show(message, 3500) }
    }
    AppMenu {
        id: dropMenu
        hugContent: true
        Instantiator {
            model: root.structure?.legacyManualAvailable ? 1 : 0
            delegate: AppMenuItem {
                text: qsTrId("structure.adopt_legacy")
                onTriggered: root.structure.adoptLegacyManualDrop()
            }
            onObjectAdded: (index, item) => dropMenu.addItem(item)
            onObjectRemoved: (index, item) => dropMenu.removeItem(item)
        }
        AppMenuItem {
            text: root.structure?.determiningDrop ? qsTrId("structure.cancel_analysis") : qsTrId("structure.determine")
            enabled: root.available
            onTriggered: {
                if (root.structure.determiningDrop) root.structure.cancelAnalysis()
                else root.structure.determineDrop()
            }
        }
    }
    Repeater {
        model: root.available ? root.structure.dropRanges : []
        delegate: Rectangle {
            required property var modelData
            x: root.xAt(modelData.start)
            y: root.railCenter - 4
            width: Math.max(0, root.xAt(modelData.end) - x)
            height: 1
            color: root.markerColor
            opacity: 0.85
            Rectangle { width: 1; height: 6; y: -3; color: root.markerColor }
            Rectangle { width: 1; height: 6; y: -3; x: parent.width; color: root.markerColor }
        }
    }
}
