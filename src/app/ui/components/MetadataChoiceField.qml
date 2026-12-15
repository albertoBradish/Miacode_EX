import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MiaCode.UI

ColumnLayout {
    id: root
    required property string caption
    required property string value
    required property var options
    required property string editContext
    property bool editingCustom: false
    readonly property var choices: {
        const values = Array.from(options)
        if (value && !values.includes(value)) values.push(value)
        return [qsTrId("metadata.choice.unset"), ...values, qsTrId("qml.custom")]
    }
    signal chosen(string value)
    signal textEdited(string value)
    onEditContextChanged: editingCustom = false
    onValueChanged: {
        if (editingCustom && !customInput.activeFocus) customInput.text = value
    }
    spacing: Theme.settingsLabelSpacing
    Layout.fillWidth: true

    Label {
        text: root.caption
        color: Theme.colors.text.secondary
    }
    AppComboBox {
        id: picker
        objectName: root.objectName + "Picker"
        Layout.fillWidth: true
        Accessible.name: root.caption
        model: root.choices
        currentIndex: root.editingCustom ? count - 1 : (root.value ? root.choices.slice(1, -1).indexOf(root.value) + 1 : 0)
        onActivated: index => {
            if (index === count - 1) {
                customInput.text = root.value
                root.editingCustom = true
                Qt.callLater(() => customInput.forceActiveFocus())
            } else {
                root.editingCustom = false
                root.chosen(index === 0 ? "" : root.choices[index])
            }
        }
    }
    AppTextField {
        id: customInput
        objectName: root.objectName + "CustomInput"
        Layout.fillWidth: true
        visible: root.editingCustom
        Accessible.name: root.caption + " · " + qsTrId("qml.custom")
        placeholderText: root.caption
        outlined: true
        selectByMouse: true
        onTextEdited: root.textEdited(text)
        onEditingFinished: {
            if (root.editingCustom && text !== root.value) root.chosen(text)
        }
    }
}
