import QtQuick
import QtQuick.Layouts
import MiaCode.UI

AppDialog {
    id: root
    property bool normalizeDefault: false
    signal exportRequested(var options)
    title: qsTrId("export.export_as_zip")
    preferredWidth: 420
    preferredHeight: implicitHeight
    onAboutToShow: {
        withoutPv.checked = false
        basic.checked = false
        compressVideo.checked = false
        convertRate.checked = false
        balanceVolume.checked = false
        normalize.checked = normalizeDefault
    }
    body: ColumnLayout {
        AppCheckBox { id: withoutPv; text: qsTrId("export.zip.without_pv") }
        AppCheckBox { id: basic; text: qsTrId("export.zip.basic_metadata") }
        AppCheckBox { id: compressVideo; text: qsTrId("media_tools.pv_compress") }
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
    onAccepted: exportRequested({
        withoutPvCopy: withoutPv.checked,
        basicMetadata: basic.checked,
        normalize: normalize.checked,
        compressVideo: compressVideo.checked,
        convertSampleRate: convertRate.checked,
        balanceVolume: balanceVolume.checked
    })
}
