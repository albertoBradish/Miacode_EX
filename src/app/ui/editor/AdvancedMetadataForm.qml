import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MiaCode.UI

ColumnLayout {
    id: root
    required property var documentSession
    property int pickedSlot: 0
    readonly property var slots: documentSession.difficulties
    readonly property int difficultyId: slots.find(d => d.id === pickedSlot)?.id
        ?? slots.find(d => d.id === documentSession.currentDifficultyId)?.id ?? slots[0]?.id ?? 0
    property var groups: []
    property var groupsGeneration: -1
    function refreshGroups() {
        if (!documentSession) return
        groupsGeneration = documentSession.documentOpenGeneration
        groups = documentSession.advancedMetadataGroups(difficultyId)
    }
    onDifficultyIdChanged: refreshGroups()
    Component.onCompleted: refreshGroups()
    Connections {
        target: root.documentSession
        function onDocumentStateChanged() {
            if (root.groupsGeneration !== root.documentSession.documentOpenGeneration) {
                root.pickedSlot = 0
                root.refreshGroups()
            }
        }
    }
    spacing: Theme.settingsRowSpacing
    Label {
        Layout.fillWidth: true
        visible: root.documentSession.metadataConflictText.length > 0
        text: root.documentSession.metadataConflictText
        color: Theme.colors.syntax.error
        wrapMode: Text.WordWrap
    }
    Repeater {
        model: root.groups
        delegate: SettingsSection {
            id: groupSection
            required property var modelData
            Layout.fillWidth: true
            title: modelData.id === "metadata.advanced.difficulty" && root.slots.length === 1
                ? qsTrId(modelData.titleKey) + " · " + root.slots[0].name : qsTrId(modelData.titleKey)
            LabeledCombo {
                visible: groupSection.modelData.id === "metadata.advanced.difficulty" && root.slots.length > 1
                label: qsTrId("metadata.advanced.difficulty")
                options: root.slots.map(d => ({value: d.id, label: d.name}))
                currentValue: root.difficultyId
                onPicked: value => root.pickedSlot = value
            }
            Repeater {
                model: groupSection.modelData.fields
                delegate: ColumnLayout {
                    id: row
                    required property var modelData
                    property string storedValue: modelData.value
                    property string validationError: ""
                    readonly property string caption: qsTrId(modelData.labelKey)
                    readonly property bool hasChoices: modelData.suggestions.length > 0
                    Layout.fillWidth: true
                    spacing: Theme.settingsLabelSpacing
                    function submit(value) {
                        validationError = value === storedValue ? "" : root.documentSession.setAdvancedMetadataField(modelData.key, value)
                    }
                    Connections {
                        target: root.documentSession
                        function onMetadataChanged() {
                            row.storedValue = root.documentSession.advancedMetadataValue(row.modelData.key)
                            if (!input.activeFocus && !row.validationError) input.text = row.storedValue
                        }
                    }
                    MetadataChoiceField {
                        objectName: row.modelData.key
                        visible: row.hasChoices
                        caption: row.caption
                        value: row.storedValue
                        options: row.modelData.suggestions
                        editContext: String(root.groupsGeneration) + "/" + row.modelData.key
                        onChosen: value => row.submit(value)
                    }
                    Label {
                        visible: !row.hasChoices
                        text: row.caption
                        color: Theme.colors.text.secondary
                    }
                    AppTextField {
                        id: input
                        visible: !row.hasChoices
                        Layout.fillWidth: true
                        Accessible.name: row.caption
                        outlined: true
                        text: row.storedValue
                        selectByMouse: true
                        onEditingFinished: row.submit(text)
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: row.validationError.length > 0
                        text: row.validationError
                        color: Theme.colors.syntax.error
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }
}
