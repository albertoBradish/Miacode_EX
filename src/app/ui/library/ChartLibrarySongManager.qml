import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Layouts
import MiaCode.UI

ColumnLayout {
    id: root
    required property var library
    readonly property var difficultyNames: [
        "", qsTrId("library.difficulty.1"), qsTrId("library.difficulty.2"), qsTrId("library.difficulty.3"),
        qsTrId("library.difficulty.4"), qsTrId("library.difficulty.5"), qsTrId("library.difficulty.6"),
        qsTrId("library.difficulty.7")
    ]
    required property AppMenu currentMenu
    required property AppMenu batchMenu
    signal reviewRequested()
    signal currentBatchRequested(Item anchor, string path)
    signal editSourceRequested(string path)
    readonly property Item cornerSourceItem: actions
    property bool batchMode: false
    property bool mobileDetail: false
    readonly property bool ready: root.library.rootPath.length > 0
    readonly property bool populated: root.ready && root.library.totalCount > 0
    readonly property bool narrow: width < 755
    spacing: Theme.settingsRowSpacing

    function openCurrentBatch() {
        const path = root.library.currentChartPath
        if (!path || root.library.busy || !stage()) return
        root.currentBatchRequested(currentBatch, path)
    }
    function stage() { return form.stage() }
    function resume() {
        if (form.path && root.library.hasSong(form.path)) form.load(form.path, true)
        else reconcile()
    }
    function reconcile() {
        if (form.path && root.library.hasSong(form.path)) {
            if (!form.dirty && !root.library.busy) form.load(form.path, true)
        } else {
            form.load(root.library.pathAt(0), false)
        }
    }
    function selectSong(index) {
        if (!form.load(root.library.pathAt(index), false)) return
        songs.focusRow(index)
        if (root.narrow) openDetails.restart()
    }
    function openSong(path, difficulty) {
        if (path && form.stage())
            root.library.openInEditor(path, difficulty)
    }
    function setDifficultySelected(difficulty, selected) {
        const bit = 1 << difficulty
        root.library.difficultyMask = selected ? root.library.difficultyMask | bit : root.library.difficultyMask & ~bit
        songs.resetResultPosition()
    }
    Connections {
        target: root.library
        function onModelReset() { Qt.callLater(root.reconcile) }
    }
    Component.onCompleted: Qt.callLater(reconcile)
    Timer {
        id: openDetails
        interval: Qt.styleHints.mouseDoubleClickInterval
        onTriggered: if (!root.batchMode) root.mobileDetail = true
    }

    Flow {
        id: actions
        Layout.minimumWidth: 0
        Layout.fillWidth: true
        spacing: 6
        AppButton { visible: !root.ready; text: qsTrId("library.choose_root"); emphasized: true; enabled: !root.library.busy; onClicked: root.library.chooseRoot() }
        AppDropDownButton {
            id: libraryMenuButton
            visible: root.ready
            text: qsTrId("library.title")
            enabled: !root.library.busy
            expanded: libraryMenu.active
            onClicked: libraryMenu.active ? libraryMenu.close() : libraryMenu.openAt(libraryMenuButton)
            AppMenu {
                id: libraryMenu
                AppMenuItem { text: qsTrId("library.choose_root"); onTriggered: if (root.stage()) root.library.chooseRoot() }
                AppMenuItem { text: qsTrId("library.export"); enabled: root.populated; onTriggered: if (root.stage()) root.library.chooseExport() }
                AppMenuItem { text: qsTrId("library.consolidate"); enabled: root.populated; onTriggered: if (root.stage()) dedupDialog.open() }
                AppMenuItem { text: qsTrId("library.refresh"); onTriggered: if (root.stage()) root.library.refresh() }
                AppMenuItem {
                    text: qsTrId("library.delete_pack")
                    enabled: root.library.packs.length > 0
                    onTriggered: if (root.stage()) { deletionDialog.wholeLibrary = false; deletionDialog.open() }
                }
                AppMenuItem {
                    text: qsTrId("library.delete_library")
                    onTriggered: if (root.stage()) { deletionDialog.wholeLibrary = true; deletionDialog.open() }
                }
            }
        }
        AppButton {
            visible: root.ready
            text: qsTrId("library.import_songs")
            emphasized: !root.populated
            enabled: !root.library.busy
            onClicked: if (root.stage()) importDialog.open()
        }
        AppDropDownButton {
            id: currentBatch
            objectName: "currentChartBatchButton"
            visible: !!root.library.currentChartPath
            enabled: !root.library.busy
            text: qsTrId("library.batch_current")
            expanded: root.currentMenu.active
            onClicked: expanded ? root.currentMenu.close() : root.openCurrentBatch()
        }
        AppButton {
            objectName: "enterLibraryBatchMode"
            visible: root.populated && !root.batchMode
            text: qsTrId("library.batch")
            onClicked: {
                if (!root.stage()) return
                root.mobileDetail = false
                root.batchMode = true
            }
        }
        AppDropDownButton {
            id: batchActions
            objectName: "libraryBatchActionsButton"
            visible: root.batchMode
            text: qsTrId("library.selected_actions").arg(root.library.selectedCount)
            enabled: root.library.selectedCount > 0 && !root.library.busy
            expanded: root.batchMenu.active
            onClicked: expanded ? root.batchMenu.close() : root.batchMenu.openAt(batchActions)
        }
        AppButton {
            visible: root.library.proposalCount > 0
            text: qsTrId("library.review").arg(root.library.proposalCount)
            onClicked: root.reviewRequested()
        }
        AppButton {
            visible: root.library.canUndoBatch
            text: qsTrId("library.undo_batch")
            onClicked: root.library.undoBatch()
        }
        AppButton { visible: root.library.busy; text: qsTrId("library.cancel"); onClicked: root.library.cancel() }
    }
    Flow {
        Layout.minimumWidth: 0
        Layout.fillWidth: true
        visible: root.batchMode && !root.narrow && root.library.selectedCount > 0
        enabled: !root.library.busy
        spacing: 6
        Repeater {
            model: root.batchMenu.count
            delegate: AppButton {
                required property int index
                objectName: "libraryBatchAction_" + index
                action: root.batchMenu.itemAt(index)?.action ?? null
            }
        }
    }
    Label {
        Layout.minimumWidth: 0
        Layout.fillWidth: true
        text: root.ready ? root.library.rootPath : qsTrId("library.empty_start")
        textFormat: Text.PlainText
        elide: Text.ElideMiddle
        color: Theme.colors.text.secondary
    }
    Label {
        visible: root.ready && !root.populated && !root.library.busy
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: qsTrId("library.empty_song_manager")
        color: Theme.colors.text.secondary
    }
    RowLayout {
        Layout.minimumWidth: 0
        Layout.fillWidth: true
        Layout.fillHeight: true
        spacing: Theme.dialogPadding
        ColumnLayout {
            visible: root.populated && (!root.narrow || !root.mobileDetail || !form.path)
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            Layout.fillWidth: root.narrow
            Layout.preferredWidth: root.narrow ? root.width : Math.max(246, Math.min(370, root.width * 0.34))
            RowLayout {
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                spacing: 6
                AppTextField {
                    id: search
                    objectName: "chartLibrarySearch"
                    Layout.minimumWidth: 0
                    Layout.fillWidth: true
                    outlined: true
                    leadingIcon: Qt.resolvedUrl("icons/search.svg")
                    Accessible.name: qsTrId("library.search")
                    placeholderText: Accessible.name
                    text: root.library.query
                    onTextEdited: {
                        root.library.query = text
                        songs.resetResultPosition()
                    }
                    onAccepted: songs.openCurrent()
                    Keys.onEscapePressed: focus = false
                    Keys.onDownPressed: event => {
                        event.accepted = songs.focusRow(Math.max(0, songs.currentIndex))
                    }
                }
                IconButton {
                    id: difficultyButton
                    objectName: "chartLibraryDifficultyFilter"
                    Layout.preferredWidth: Theme.controlHighlightHeight
                    Layout.preferredHeight: Theme.controlMinHeight
                    backgroundFillsWidth: true
                    active: difficultyMenu.active || root.library.difficultyMask !== 0
                    iconSource: Qt.resolvedUrl("icons/filter.svg")
                    filledIconSource: Qt.resolvedUrl("icons/filter-fill.svg")
                    tooltip: qsTrId("action.filter")
                    onClicked: difficultyMenu.active ? difficultyMenu.close() : difficultyMenu.openAt(difficultyButton)
                    AppStickyPopup {
                        id: difficultyMenu
                        minimumWidth: 180
                        onOpened: difficultyRows.itemAt(0)?.forceActiveFocus(Qt.PopupFocusReason)
                        contentItem: Column {
                            id: difficultyOptions
                            objectName: "chartLibraryDifficultyOptions"
                            Repeater {
                                id: difficultyRows
                                model: 7
                                delegate: AppMenuItem {
                                    required property int index
                                    objectName: "chartLibraryDifficultyOption"
                                    width: difficultyOptions.width
                                    focusPolicy: Qt.StrongFocus
                                    difficultyId: index + 1
                                    text: root.difficultyNames[difficultyId]
                                    checkable: true
                                    checked: !!(root.library.difficultyMask & (1 << difficultyId))
                                    KeyNavigation.priority: KeyNavigation.BeforeItem
                                    KeyNavigation.up: difficultyRows.itemAt((index + 6) % 7)
                                    KeyNavigation.down: difficultyRows.itemAt((index + 1) % 7)
                                    Keys.onReturnPressed: root.setDifficultySelected(difficultyId, !checked)
                                    Keys.onEnterPressed: root.setDifficultySelected(difficultyId, !checked)
                                    onToggled: root.setDifficultySelected(difficultyId, checked)
                                }
                            }
                        }
                    }
                }
            }
            RowLayout {
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                AppComboBox {
                    Layout.minimumWidth: 0
                    Layout.fillWidth: true
                    Layout.preferredWidth: 3
                    Accessible.name: qsTrId("library.pack")
                    model: [qsTrId("library.all_packs")].concat(Array.from(root.library.packs))
                    currentIndex: root.library.pack ? model.indexOf(root.library.pack) : 0
                    onActivated: i => { if (root.stage()) root.library.pack = i ? model[i] : "" }
                }
                AppComboBox {
                    Layout.minimumWidth: 0
                    Layout.fillWidth: true
                    Layout.preferredWidth: 2
                    Accessible.name: qsTrId("metadata.advanced.genre")
                    model: [qsTrId("library.all_genres"), qsTrId("library.uncategorized")].concat(Array.from(root.library.genres))
                    currentIndex: root.library.genre === root.library.uncategorized ? 1
                                  : root.library.genre ? 2 + root.library.genres.indexOf(root.library.genre) : 0
                    onActivated: i => root.library.genre = i > 1 ? model[i] : (i === 1 ? root.library.uncategorized : "")
                }
            }
            AppComboBox {
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                Accessible.name: qsTrId("library.version_category")
                model: [qsTrId("library.all_versions"), qsTrId("library.uncategorized")].concat(Array.from(root.library.versions))
                currentIndex: root.library.versionCategory === root.library.uncategorized ? 1
                              : root.library.versionCategory ? 2 + root.library.versions.indexOf(root.library.versionCategory) : 0
                onActivated: i => root.library.versionCategory = i > 1 ? model[i] : (i === 1 ? root.library.uncategorized : "")
            }
            RowLayout {
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                AppComboBox {
                    Layout.minimumWidth: 0
                    Layout.fillWidth: true
                    Accessible.name: qsTrId("library.sort")
                    model: [qsTrId("library.sort_title"), qsTrId("library.sort_artist"), "BPM",
                            qsTrId("metadata.advanced.version"), qsTrId("library.sort_genre"),
                            qsTrId("library.sort_constant"), qsTrId("library.sort_designer")]
                    currentIndex: root.library.sortColumn
                    onActivated: index => root.library.sortColumn = index
                }
                IconButton {
                    iconSource: Qt.resolvedUrl(root.library.sortDescending ? "icons/arrow-down.svg" : "icons/arrow-up.svg")
                    tooltip: root.library.sortDescending ? qsTrId("library.sort_descending") : qsTrId("library.sort_ascending")
                    onClicked: root.library.sortDescending = !root.library.sortDescending
                }
            }
            Flow {
                visible: root.batchMode
                Layout.minimumWidth: 0
                Layout.fillWidth: true; spacing: 4
                AppCheckBox { text: qsTrId("library.duplicates"); checked: root.library.duplicatesOnly; onToggled: root.library.duplicatesOnly = checked }
                AppButton { text: qsTrId("library.select_visible"); onClicked: root.library.selectVisible(true) }
                AppButton { text: qsTrId("library.clear_visible"); onClicked: root.library.selectVisible(false) }
                AppButton { text: qsTrId("library.exit_selection"); onClicked: root.batchMode = false }
            }
            Item {
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                ListView {
                    id: songs
                    objectName: "managedLibrarySongList"
                    anchors.fill: parent
                    anchors.rightMargin: 8
                    clip: true
                    spacing: 4
                    currentIndex: -1
                    boundsBehavior: Flickable.StopAtBounds
                    keyNavigationEnabled: false
                    activeFocusOnTab: true
                    property real wheelRemainder: 0

                    function openCurrent() {
                        root.openSong(root.library.pathAt(Math.max(0, currentIndex)), 0)
                    }
                    function resetResultPosition() {
                        currentIndex = -1
                        wheelRemainder = 0
                        positionViewAtBeginning()
                    }
                    function focusRow(index) {
                        if (index < 0 || index >= count) return false
                        currentIndex = index
                        positionViewAtIndex(index, ListView.Contain)
                        forceActiveFocus(Qt.OtherFocusReason)
                        return true
                    }
                    function scrollByRows(steps) {
                        const x = contentX + 1
                        let first = indexAt(x, contentY)
                        if (first < 0) first = indexAt(x, contentY + spacing + 1)
                        if (first < 0) return
                        cancelFlick()
                        positionViewAtIndex(Math.max(0, Math.min(count - 1, first + steps)), ListView.Beginning)
                    }
                    model: root.library
                    ScrollBar.vertical: AppScrollBar {
                        parent: songs.parent
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                    }
                    Keys.onUpPressed: event => { event.accepted = focusRow(currentIndex - 1) }
                    Keys.onDownPressed: event => { event.accepted = focusRow(currentIndex + 1) }
                    Keys.onReturnPressed: openCurrent()
                    Keys.onEnterPressed: openCurrent()
                    Keys.onSpacePressed: event => {
                        event.accepted = currentIndex >= 0
                        if (!event.accepted) return
                        const toggle = root.batchMode || !!(event.modifiers & Qt.ControlModifier)
                        const extend = !!(event.modifiers & Qt.ShiftModifier)
                        root.library.selectSongRow(root.library.pathAt(currentIndex), toggle, extend)
                        if (!toggle && !extend) root.selectSong(currentIndex)
                    }
                    delegate: NavRow {
                        id: songRow
                        objectName: "chartLibrarySongRow"
                        required property int index
                        required property string chartPath
                        required property string chartTitle
                        required property string artist
                        required property string songId
                        required property string chartKind
                        required property url jacketUrl
                        required property var difficultyBadges
                        required property var model
                        readonly property string details: [songId ? songId.padStart(6, "0") : "",
                            chartKind === "UTAGE" ? qsTrId("library.utage") : chartKind].filter(Boolean).join(" · ")
                        width: songs.width
                        height: Math.max(60, body.implicitHeight + 12)
                        leftPadding: 6
                        rightPadding: leftPadding
                        focusPolicy: Qt.NoFocus
                        emphasizedText: true
                        highlightFillsBounds: true
                        selected: model.selected
                        highlighted: songs.activeFocus && index === songs.currentIndex
                        Accessible.name: [chartTitle, artist, details].filter(Boolean).join(" · ")
                        ToolTip.visible: hovered && (titleLabel.truncated || artistLabel.truncated || detailsLabel.truncated)
                        ToolTip.text: [chartTitle, artist, details].filter(Boolean).join("\n")
                        onClicked: {
                            const toggle = root.library.controlSelectionHeld()
                            const extend = root.library.shiftSelectionHeld()
                            if (!form.stage()) return
                            root.library.selectSongRow(chartPath, toggle, extend)
                            if (toggle || extend || root.batchMode) {
                                openDetails.stop()
                                songs.focusRow(index)
                            } else root.selectSong(index)
                        }
                        onDoubleClicked: {
                            openDetails.stop()
                            if (!root.library.controlSelectionHeld() && !root.library.shiftSelectionHeld())
                                root.openSong(chartPath, 0)
                        }
                        contentItem: RowLayout {
                            id: body
                            spacing: 9
                            AppCheckBox {
                                visible: root.batchMode
                                Accessible.name: qsTrId("library.select_chart").arg(songRow.chartTitle)
                                checked: songRow.model.selected
                                enabled: !root.library.busy
                                onClicked: {
                                    root.library.toggleBatchRow(songRow.chartPath, root.library.shiftSelectionHeld())
                                    checked = Qt.binding(() => songRow.model.selected)
                                }
                            }
                            Rectangle {
                                Layout.preferredWidth: 48
                                Layout.preferredHeight: 48
                                Layout.alignment: Qt.AlignVCenter
                                visible: songRow.availableWidth >= 105
                                radius: Theme.compactControlRadius
                                color: Theme.colors.background.control
                                ControlsImpl.IconImage {
                                    anchors.centerIn: parent
                                    width: 20
                                    height: 20
                                    source: Qt.resolvedUrl("icons/image.svg")
                                    color: Theme.colors.text.secondary
                                    visible: cover.status !== Image.Ready
                                }
                                Image {
                                    id: cover
                                    anchors.fill: parent
                                    source: songRow.jacketUrl
                                    sourceSize: Qt.size(96, 96)
                                    asynchronous: true
                                    fillMode: Image.PreserveAspectCrop
                                    clip: true
                                    visible: status === Image.Ready
                                }
                            }
                            ColumnLayout {
                                Layout.minimumWidth: 0
                                Layout.fillWidth: true; spacing: 1
                                Label {
                                    id: titleLabel
                                    Layout.minimumWidth: 0
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Theme.uiFontSize + 2
                                    text: songRow.chartTitle || qsTrId("library.untitled")
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                    color: songRow.contentColor
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.uiFontSize
                                    font.weight: Font.DemiBold
                                }
                                RowLayout {
                                    Layout.minimumWidth: 0
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Label {
                                        id: artistLabel
                                        Layout.minimumWidth: 0
                                        Layout.fillWidth: true
                                        text: songRow.artist
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        color: Theme.colors.text.secondary
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.secondaryFontSize
                                    }
                                    Label {
                                        id: detailsLabel
                                        Layout.minimumWidth: 0
                                        Layout.maximumWidth: parent.width * (songRow.artist ? 0.48 : 1)
                                        visible: text.length > 0
                                        text: songRow.details
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        color: Theme.colors.text.secondary
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.compactFontSize
                                    }
                                }
                                Flow {
                                    Layout.minimumWidth: 0
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Repeater {
                                        model: songRow.difficultyBadges
                                        delegate: AbstractButton {
                                            id: difficultyBadge
                                            objectName: "chartLibraryDifficultyBadge"
                                            required property var modelData
                                            readonly property int difficultyId: modelData.slot
                                            readonly property color badgeColor: Theme.difficultyColor(difficultyId)
                                            implicitWidth: Math.max(30, badgeLabel.implicitWidth)
                                            implicitHeight: 16
                                            padding: 0
                                            hoverEnabled: true
                                            enabled: !root.batchMode
                                            focusPolicy: Qt.StrongFocus
                                            text: modelData.label.trim() || modelData.name
                                            Accessible.name: qsTrId("action.open") + " " + root.difficultyNames[difficultyId]
                                            ToolTip.visible: hovered
                                            ToolTip.text: Accessible.name
                                            function openDifficulty() {
                                                openDetails.stop()
                                                root.openSong(songRow.chartPath, difficultyId)
                                            }
                                            onClicked: openDifficulty()
                                            Keys.onReturnPressed: openDifficulty()
                                            Keys.onEnterPressed: openDifficulty()
                                            background: Rectangle {
                                                radius: Theme.smallControlRadius
                                                color: Qt.alpha(difficultyBadge.badgeColor,
                                                    Theme.darkTheme ? (difficultyBadge.hovered || difficultyBadge.down ? 0.48 : 0.28)
                                                        : (difficultyBadge.hovered || difficultyBadge.down ? 0.35 : 0.18))
                                                border.width: difficultyBadge.visualFocus || Theme.darkTheme ? Theme.controlBorderWidth : 0
                                                border.color: difficultyBadge.visualFocus ? Theme.colors.accent.focus
                                                    : Qt.alpha(difficultyBadge.badgeColor, 0.75)
                                            }
                                            contentItem: Label {
                                                id: badgeLabel
                                                text: difficultyBadge.text
                                                textFormat: Text.PlainText
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                                color: Theme.colors.text.primary
                                                font.family: Theme.uiFont
                                                font.pixelSize: Theme.compactFontSize
                                                font.weight: Font.Medium
                                                leftPadding: 2
                                                rightPadding: 2
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                MouseArea {
                    anchors.fill: songs
                    acceptedButtons: Qt.NoButton
                    scrollGestureEnabled: false
                    onWheel: wheel => {
                        if (wheel.angleDelta.y === 0 || wheel.pixelDelta.y !== 0 || songs.count === 0) {
                            wheel.accepted = false
                            return
                        }
                        songs.wheelRemainder -= wheel.angleDelta.y
                        const steps = Math.trunc(songs.wheelRemainder / 120)
                        songs.wheelRemainder -= steps * 120
                        if (steps !== 0) songs.scrollByRows(steps)
                    }
                }
                Label {
                    anchors.centerIn: parent
                    width: parent.width
                    visible: !songs.count && !root.library.busy
                    text: qsTrId("library.dock_empty")
                    color: Theme.colors.text.secondary
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
            }
            Label {
                Layout.fillWidth: true
                text: qsTrId("library.result_count").arg(songs.count).arg(root.library.totalCount)
                font.pixelSize: Theme.secondaryFontSize
                color: Theme.colors.text.secondary
            }
        }
        Rectangle { visible: root.populated && !root.narrow; Layout.fillHeight: true; implicitWidth: 1; color: Theme.separatorColor }
        LibrarySongForm {
            id: form
            library: root.library
            Layout.minimumWidth: 0
            Layout.fillWidth: true; Layout.fillHeight: true
            visible: root.populated && !!path && (!root.narrow || root.mobileDetail)
            showBack: root.narrow
            onBackRequested: if (stage()) root.mobileDetail = false
            onEditSourceRequested: path => root.editSourceRequested(path)
        }
        Item { visible: !form.visible && !root.narrow; Layout.fillWidth: true }
    }
    AppDialog {
        id: dedupDialog
        implicitHeight: preferredHeight
        title: qsTrId("library.consolidate")
        body: Label { text: qsTrId("library.consolidate_hint"); color: Theme.colors.text.primary; wrapMode: Text.Wrap }
        footer: DialogFooter {
            cancelText: qsTrId("action.cancel"); acceptText: qsTrId("library.consolidate")
            onRejected: dedupDialog.close()
            onAccepted: { dedupDialog.close(); root.library.consolidateSongs() }
        }
    }
    AppDialog {
        id: importDialog
        readonly property var paths: root.library.importPaths || []
        title: qsTrId("library.import_songs")
        preferredHeight: implicitHeight
        onClosed: root.library.clearImportSources()
        body: ColumnLayout {
            spacing: Theme.settingsRowSpacing
            Flow {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: Theme.panelPadding
                AppButton {
                    text: qsTrId("library.choose_folders")
                    enabled: !root.library.pickingImportSources
                    onClicked: root.library.pickImportSources(false)
                }
                AppButton {
                    text: qsTrId("library.choose_zip")
                    enabled: !root.library.pickingImportSources
                    onClicked: root.library.pickImportSources(true)
                }
                AppButton {
                    visible: importDialog.paths.length > 0
                    text: qsTrId("library.clear_import_sources")
                    enabled: !root.library.pickingImportSources
                    onClicked: root.library.clearImportSources()
                }
            }
            Label {
                visible: importDialog.paths.length > 0
                Layout.fillWidth: true
                text: qsTrId("library.import_source_count").arg(importDialog.paths.length)
                color: Theme.colors.text.secondary
            }
            Label {
                visible: importDialog.paths.length > 0
                Layout.fillWidth: true
                text: Array.from(importDialog.paths).join("\n")
                textFormat: Text.PlainText
                wrapMode: Text.WrapAnywhere
                color: Theme.colors.text.primary
            }
        }
        footer: DialogFooter {
            acceptText: qsTrId("library.import_songs")
            cancelText: qsTrId("action.cancel")
            acceptEnabled: importDialog.paths.length > 0 && !root.library.pickingImportSources && !root.library.busy
            onRejected: importDialog.close()
            onAccepted: {
                root.library.startBatchImport()
                importDialog.close()
            }
        }
    }
    AppDialog {
        id: deletionDialog
        property bool wholeLibrary: false
        property bool failed: false
        readonly property string packName: wholeLibrary ? "" : packToDelete.currentText
        readonly property string expectedName: wholeLibrary ? (root.library.collectionName || "") : packName
        title: wholeLibrary ? qsTrId("library.delete_library") : qsTrId("library.delete_pack")
        preferredHeight: implicitHeight
        onAboutToShow: {
            packToDelete.currentIndex = Math.max(0, root.library.packs.indexOf(root.library.pack))
            typedName.clear()
            failed = false
        }
        onOpened: typedName.forceActiveFocus()
        body: ColumnLayout {
            spacing: Theme.settingsRowSpacing
            AppComboBox {
                id: packToDelete
                visible: !deletionDialog.wholeLibrary
                Layout.fillWidth: true
                model: root.library.packs
                Accessible.name: qsTrId("library.pack")
                onActivated: typedName.clear()
            }
            Label {
                Layout.fillWidth: true
                text: qsTrId("library.delete_collection_prompt").arg(deletionDialog.expectedName)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.colors.text.primary
            }
            AppTextField {
                id: typedName
                Layout.fillWidth: true
                placeholderText: deletionDialog.expectedName
                Accessible.name: qsTrId("library.confirm_collection_name")
                onTextChanged: deletionDialog.failed = false
                onAccepted: if (deletionFooter.acceptEnabled) deletionDialog.removeCollection()
            }
            Label {
                visible: deletionDialog.failed
                Layout.fillWidth: true
                text: root.library.status
                wrapMode: Text.Wrap
                color: Theme.colors.text.secondary
            }
        }
        function removeCollection() {
            if (root.library.deleteCollection(packName, typedName.text)) close()
            else failed = true
        }
        footer: DialogFooter {
            id: deletionFooter
            acceptText: deletionDialog.title
            cancelText: qsTrId("action.cancel")
            acceptEnabled: deletionDialog.expectedName.length > 0
                           && typedName.text === deletionDialog.expectedName && !root.library.busy
            choices: [
                { id: "reject", label: cancelText },
                { id: "accept", label: acceptText, role: "destructive", enabled: acceptEnabled }
            ]
            onRejected: deletionDialog.close()
            onAccepted: deletionDialog.removeCollection()
        }
    }
}
