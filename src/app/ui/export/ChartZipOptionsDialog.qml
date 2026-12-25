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
    component ZipOption: AppCheckBox {
        id: option
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        implicitHeight: Math.max(Theme.controlMinHeight, implicitContentHeight)
        Binding { target: option.contentItem; property: "wrapMode"; value: Text.Wrap }
    }
    body: ColumnLayout {
        spacing: Theme.settingsRowSpacing
        SettingsSection {
            Layout.fillWidth: true
            first: true
            title: qsTrId("qml.chart")
            ZipOption {
                id: basic
                objectName: "chartZipBasicMetadata"
                text: qsTrId("export.zip.basic_metadata")
            }
            ZipOption {
                id: normalize
                objectName: "chartZipNormalize"
                text: qsTrId("export.zip.normalize")
            }
        }
        SettingsSection {
            Layout.fillWidth: true
            title: qsTrId("dialog.preferences.group.video")
            ZipOption {
                id: withoutPv
                objectName: "chartZipWithoutPvCopy"
                enabled: root.hasPv
                text: qsTrId("export.zip.without_pv")
            }
            ZipOption {
                id: compressVideo
                objectName: "chartZipCompressVideo"
                enabled: root.hasPv
                text: qsTrId("media_tools.pv_compress")
            }
            Text {
                Layout.fillWidth: true
                visible: !root.hasPv
                text: qsTrId("export.zip.no_packageable_pv")
                font.family: Theme.uiFont
                font.pixelSize: Theme.secondaryFontSize
                color: Theme.colors.text.secondary
                wrapMode: Text.Wrap
            }
        }
        SettingsSection {
            Layout.fillWidth: true
            title: qsTrId("export.zip.audio")
            ZipOption {
                id: convertRate
                objectName: "chartZipConvertRate"
                text: qsTrId("media_tools.sample_rate_conversion")
            }
            ZipOption {
                id: balanceVolume
                objectName: "chartZipBalanceVolume"
                text: qsTrId("media_tools.volume_balance")
            }
        }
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
