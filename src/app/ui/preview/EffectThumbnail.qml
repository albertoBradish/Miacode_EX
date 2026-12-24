import QtQuick
import MiaCode.Preview 1.0

// The loader owns this sample. No binding to transport or the active chart.
EffectSamplePreview {
    id: root
    property bool animating: false
    NumberAnimation {
        target: root
        property: "phase"
        from: 0
        to: 1
        duration: 980
        loops: Animation.Infinite
        running: root.visible && root.animating
        onRunningChanged: if (!running) root.phase = -1
    }
}
