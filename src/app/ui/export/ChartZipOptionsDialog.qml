import QtQuick
import QtQuick.Layouts
import MiaCode.UI

AppDialog {
    id: root
    property bool hasPv: false
    signal exportRequested(var options)
    title: qsTrId("export.export_as_zip")
    preferredWidth: 420
    preferredHeight: implicitHeight
    function openWithOptions(options) {
        hasPv = options.hasPv
        withoutPv.checked = hasPv && options.withoutPvCopy
        basic.checked = options.basicMetadata
        compressVideo.checked = hasPv && options.compressVideo
        convertRate.checked = options.convertSampleRate
        balanceVolume.checked = options.balanceVolume
        normalize.checked = options.normalize
        open()
    }
    body: ColumnLayout {
        Text {
            Layout.fillWidth: true
            visible: !root.hasPv
            text: qsTrId("export.zip.no_packageable_pv")
            font.family: Theme.uiFont
            font.pixelSize: Theme.secondaryFontSize
            color: Theme.colors.text.secondary
            wrapMode: Text.Wrap
        }
        AppCheckBox {
            id: withoutPv
            objectName: "chartZipWithoutPvCopy"
            enabled: root.hasPv
            text: qsTrId("export.zip.without_pv")
        }
        AppCheckBox { id: basic; text: qsTrId("export.zip.basic_metadata") }
        AppCheckBox {
            id: compressVideo
            objectName: "chartZipCompressVideo"
            enabled: root.hasPv
            text: qsTrId("media_tools.pv_compress")
        }
        AppCheckBox { id: convertRate; text: qsTrId("media_tools.sample_rate_conversion") }
        AppCheckBox { id: balanceVolume; text: qsTrId("media_tools.volume_balance") }
        AppCheckBox { id: normalize; text: qsTrId("export.zip.normalize") }
    }
    footer: DialogFooter {
        acceptText: qsTrId("export.export_as_zip")
        cancelText: qsTrId("action.cancel")
        onAccepted: root.accept()
        onRejected: root.reject()
    }
    onAccepted: {
        const options = {
            basicMetadata: basic.checked,
            normalize: normalize.checked,
            convertSampleRate: convertRate.checked,
            balanceVolume: balanceVolume.checked
        }
        if (hasPv) {
            options.withoutPvCopy = withoutPv.checked
            options.compressVideo = compressVideo.checked
        }
        exportRequested(options)
    }
}
