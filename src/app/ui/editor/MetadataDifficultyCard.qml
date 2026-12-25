import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MiaCode.UI
import "qrc:/intro/qml" as Intro

ColumnLayout {
    id: root

    required property var documentSession
    property real preferredCardHeight: 260
    property int selectedDifficultyId: 0
    readonly property var cardTemplate: documentSession.difficultyCardTemplate
    readonly property int nativeWidth: cardTemplate.card?.nativeWidth ?? 0
    readonly property int nativeHeight: (cardTemplate.card?.nativeHeight ?? 0)
        - Math.min(0, cardTemplate.layout?.mbaseTab?.y ?? 0)
    readonly property bool available: selectedDifficultyId > 0 && nativeWidth > 0 && nativeHeight > 0
        && !!track.difficulty
    property Item renderItem: null
    readonly property var difficulties: documentSession.difficulties
    readonly property var track: {
        // Read the revision so metadata and chart edits refresh this projection.
        const revision = documentSession.documentRevision
        const generation = documentSession.documentOpenGeneration
        return visible && selectedDifficultyId > 0
            ? documentSession.difficultyCardTrack(selectedDifficultyId) : ({})
    }
    spacing: Theme.settingsLabelSpacing

    function syncSelection(reset) {
        const preferred = reset ? documentSession.currentDifficultyId : selectedDifficultyId
        for (const option of difficulties) {
            if (option.id === preferred) {
                selectedDifficultyId = preferred
                return
            }
        }
        selectedDifficultyId = difficulties.length > 0 ? difficulties[0].id : 0
    }

    Component.onCompleted: syncSelection(true)
    onDifficultiesChanged: syncSelection(false)
    Connections {
        target: root.documentSession
        function onDocumentReplaced() { root.syncSelection(true) }
    }

    function finishRender(card, result) {
        if (card !== renderItem) return
        renderTimeout.stop()
        renderItem = null
        if (card) card.destroy()
        if (result) documentSession.requestDifficultyCardSave(selectedDifficultyId, result.image)
        else documentSession.difficultyCardRenderFailed()
    }

    function exportCard() {
        if (renderItem || !documentSession.finishPendingEdits() || !available) return
        const generation = documentSession.documentOpenGeneration
        const revision = documentSession.documentRevision
        const difficulty = selectedDifficultyId
        const jacket = documentSession.metadataCoverSource
        const card = nativeCard.createObject(renderHost, {
            width: nativeWidth, height: nativeHeight, externalTemplate: cardTemplate,
            trackOverrides: documentSession.difficultyCardTrack(difficulty), jacketImage: jacket
        })
        renderItem = card
        if (!card) {
            finishRender(card, null)
            return
        }
        renderTimeout.start()
        const capture = () => {
            if (renderItem !== card || !card.cardImagesReady) return
            card.cardImagesReadyChanged.disconnect(capture)
            if (!card.grabToImage(result => {
                const current = generation === documentSession.documentOpenGeneration
                    && revision === documentSession.documentRevision && difficulty === selectedDifficultyId
                    && jacket.toString() === documentSession.metadataCoverSource.toString()
                finishRender(card, current ? result : null)
            }, Qt.size(nativeWidth, nativeHeight))) finishRender(card, null)
        }
        card.cardImagesReadyChanged.connect(capture)
        Qt.callLater(capture)
    }

    Timer {
        id: renderTimeout
        interval: 5000
        onTriggered: root.finishRender(root.renderItem, null)
    }

    // Render a fresh, unscaled scene with no dependency on preview size or clipping.
    Component {
        id: nativeCard
        Intro.MaimaiBannerCard {
            fitToContent: true
            cacheDynamicImages: false
        }
    }

    GridLayout {
        id: controls
        Layout.fillWidth: true
        readonly property bool stackLabel: width < caption.implicitWidth + exportButton.implicitWidth
            + 2 * columnSpacing + selector.leftPadding + selector.rightPadding + difficultyMetrics.advanceWidth
        columns: stackLabel ? 2 : 3
        columnSpacing: Theme.panelPadding
        rowSpacing: Theme.settingsLabelSpacing
        TextMetrics {
            id: difficultyMetrics
            font: selector.font
            text: "Re:MASTER"
        }

        Label {
            id: caption
            Layout.columnSpan: controls.stackLabel ? 2 : 1
            Layout.minimumWidth: 0
            elide: Text.ElideRight
            text: qsTrId("cover.difficulty_card")
            color: Theme.colors.text.secondary
            font.family: Theme.uiFont
            font.pixelSize: Theme.uiFontSize
        }
        AppComboBox {
            id: selector
            objectName: "metadataCardDifficultySelector"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            compact: true
            model: root.difficulties
            textRole: "name"
            valueRole: "id"
            enabled: count > 0 && !root.renderItem
            currentIndex: {
                for (let i = 0; i < root.difficulties.length; ++i) {
                    if (root.difficulties[i].id === root.selectedDifficultyId) return i
                }
                return -1
            }
            Accessible.name: qsTrId("dialog.batch_export.difficulty")
            onActivated: root.selectedDifficultyId = currentValue
        }
        AppButton {
            id: exportButton
            objectName: "metadataCardExport"
            minimumButtonWidth: Theme.controlMinHeight
            text: qsTrId("cover.export")
            tooltip: qsTrId("metadata.card.export")
            enabled: root.available && !root.renderItem
            onClicked: root.exportCard()
        }
    }

    Item {
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(root.preferredCardHeight, width / cardAspectRatio)
        readonly property real cardAspectRatio: root.available ? root.nativeWidth / root.nativeHeight : 420 / 690

        Item { id: renderHost; opacity: 0; enabled: false }

        Loader {
            anchors.centerIn: parent
            width: parent.height * parent.cardAspectRatio
            height: parent.height
            active: root.visible && root.available
            sourceComponent: Intro.MaimaiBannerCard {
                objectName: "metadataDifficultyCard"
                externalTemplate: root.documentSession.difficultyCardTemplate
                fitToContent: true
                trackOverrides: root.track
                jacketImage: root.documentSession.metadataCoverSource
                cacheDynamicImages: false
            }
        }
        Label {
            anchors.fill: parent
            visible: !root.available
            text: qsTrId("metadata.no_difficulty_card")
            color: Theme.colors.text.secondary
            font.family: Theme.uiFont
            font.pixelSize: Theme.secondaryFontSize
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
        }
    }
}
