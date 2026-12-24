pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Layouts
import QtQuick.Window
import MiaCode.UI

Item {
    id: root

    required property var documentSession
    required property var analysisSession
    required property var preferences
    required property string panelId
    readonly property bool muri: panelId === "muri"
    readonly property bool playChecks: panelId === "play_checks"
    readonly property bool pending: playChecks ? analysisSession.playPending
        : muri ? analysisSession.pending : analysisSession.validationPending
    readonly property bool showErrors: muri ? preferences.muriShowErrors : preferences.validationShowErrors
    readonly property bool showWarnings: muri ? preferences.muriShowWarnings : preferences.validationShowWarnings
    readonly property real outlineWidth: 1 / Screen.devicePixelRatio
    readonly property var validationCounts: countIssues(analysisSession.validationRows)
    readonly property var rows: playChecks ? analysisSession.playRows
        : muri ? analysisSession.muriRows : filteredValidationRows
    readonly property bool empty: playChecks ? analysisSession.playIssueCount === 0
        : muri ? analysisSession.muriRowCount === 0 : analysisSession.validationRows.length === 0

    clip: true

    Rectangle {
        anchors.fill: parent
        color: Theme.surfaceColor(Theme.colors.background.panel)
    }

    function countIssues(rows) {
        let errors = 0
        let warnings = 0
        for (const row of rows) {
            if (row.severity === "error")
                ++errors
            else if (row.severity === "warning")
                ++warnings
        }
        return { errors: errors, warnings: warnings }
    }

    function formatSecond(second) {
        if (typeof second !== "number" || !isFinite(second) || second < 0)
            return ""
        const totalCentiseconds = Math.round(second * 100)
        const minutes = Math.floor(totalCentiseconds / 6000)
        const seconds = Math.floor((totalCentiseconds % 6000) / 100)
        const centiseconds = totalCentiseconds % 100
        const mm = String(minutes).padStart(2, "0")
        const ss = String(seconds).padStart(2, "0")
        const cc = String(centiseconds).padStart(2, "0")
        return "%1:%2.%3".arg(mm).arg(ss).arg(cc)
    }

    function toggleActiveSeverityFilter(severity) {
        if (root.panelId === "validation") {
            if (severity === "error")
                root.preferences.validationShowErrors = !root.preferences.validationShowErrors
            else if (severity === "warning")
                root.preferences.validationShowWarnings = !root.preferences.validationShowWarnings
        } else if (root.panelId === "muri") {
            if (severity === "error")
                root.preferences.muriShowErrors = !root.preferences.muriShowErrors
            else if (severity === "warning")
                root.preferences.muriShowWarnings = !root.preferences.muriShowWarnings
        }
    }

    readonly property var filteredValidationRows: {
        const showErrors = root.preferences.validationShowErrors
        const showWarnings = root.preferences.validationShowWarnings
        const rows = root.analysisSession.validationRows
        if (showErrors && showWarnings)
            return rows
        if (!showErrors && !showWarnings)
            return []
        return rows.filter(row => row.severity === "error" ? showErrors : showWarnings)
    }

    Binding {
        when: root.muri
        target: root.analysisSession
        property: "muriShowErrors"
        value: root.preferences.muriShowErrors
    }
    Binding {
        when: root.muri
        target: root.analysisSession
        property: "muriShowWarnings"
        value: root.preferences.muriShowWarnings
    }

    component AnalysisIssueRow: AbstractButton {
        id: issueRow

        required property var modelData
        required property string titleText
        required property string bodyText
        property string timeText: ""
        property string locationText: ""

        readonly property bool isError: modelData.severity === "error"
        readonly property color severityColor: isError
            ? Theme.colors.syntax.error
            : Theme.colors.syntax.warning

        width: ListView.view ? ListView.view.width : 0
        implicitHeight: Math.max(44, issueRowLayout.implicitHeight + topPadding + bottomPadding)
        leftPadding: 14
        rightPadding: 14
        topPadding: 7
        bottomPadding: 7
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.name: issueRow.titleText + " " + issueRow.bodyText
        onClicked: root.analysisSession.activateRow(modelData)

        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }

        background: Item {
            HoverChrome {
                anchors.fill: parent
                anchors.leftMargin: 4
                anchors.rightMargin: 4
                fillBounds: true
                cornerRadius: Theme.controlRadius
                stateColors: Theme.colors.listState
                hovered: issueRow.hovered
                pressed: issueRow.down
                focused: issueRow.visualFocus
            }
        }

        contentItem: RowLayout {
            id: issueRowLayout
            spacing: 10

            ControlsImpl.IconImage {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 1
                width: 16
                height: 16
                source: issueRow.isError
                    ? Qt.resolvedUrl("icons/error-circle-fill.svg")
                    : Qt.resolvedUrl("icons/warning-fill.svg")
                sourceSize: Theme.iconSourceSize(16, 16)
                color: issueRow.severityColor
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 3

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: issueRow.titleText
                        elide: Text.ElideRight
                        color: issueRow.severityColor
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.uiFontSize
                        font.weight: Font.DemiBold
                    }

                    Row {
                        visible: issueRow.timeText.length > 0 || issueRow.locationText.length > 0
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 12

                        Label {
                            visible: issueRow.timeText.length > 0
                            text: issueRow.timeText
                            color: (issueRow.hovered || issueRow.visualFocus)
                                ? Theme.colors.text.primary
                                : Theme.colors.text.secondary
                            font.family: Theme.codeFont.family
                            font.pixelSize: Theme.secondaryFontSize
                        }

                        Label {
                            visible: issueRow.locationText.length > 0
                            text: issueRow.locationText
                            color: (issueRow.hovered || issueRow.visualFocus)
                                ? Theme.colors.text.primary
                                : Theme.colors.text.secondary
                            font.family: Theme.codeFont.family
                            font.pixelSize: Theme.secondaryFontSize
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: issueRow.bodyText
                    color: (issueRow.hovered || issueRow.visualFocus)
                        ? Theme.colors.text.active
                        : Theme.colors.text.primary
                    wrapMode: Text.Wrap
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.uiFontSize
                }
            }
        }
    }

    component AnalysisEmptyState: Item {
        id: emptyState

        property bool pending: false
        property string text: ""

        anchors.fill: parent

        Column {
            anchors.centerIn: parent
            spacing: 8

            ControlsImpl.IconImage {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 22
                height: 22
                source: emptyState.pending
                    ? Qt.resolvedUrl("icons/more-fill.svg")
                    : Qt.resolvedUrl("icons/checkmark-circle-fill.svg")
                sourceSize: Theme.iconSourceSize(22, 22)
                color: Theme.colors.text.secondary
                opacity: 0.85
            }

            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                text: emptyState.text
                color: Theme.colors.text.secondary
                font.family: Theme.uiFont
                font.pixelSize: Theme.secondaryFontSize
            }
        }
    }

    component SeverityFilterButton: AbstractButton {
        id: filterButton

        required property url iconSource
        required property color iconColor
        required property int count
        property bool active: false
        property string tooltip: ""

        implicitHeight: Theme.compactControlHeight
        implicitWidth: filterRow.implicitWidth + 14
        padding: 0
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.name: filterButton.tooltip.length > 0
            ? filterButton.tooltip : String(filterButton.count)
        Accessible.description: String(filterButton.count)

        background: Rectangle {
            radius: Theme.compactControlRadius
            color: filterButton.down
                ? Theme.overlayColor(Theme.colors.buttonState.pressed)
                : filterButton.hovered
                    ? Theme.overlayColor(Theme.colors.buttonState.hover)
                    : filterButton.active
                        ? Theme.overlayColor(Theme.colors.buttonState.selected)
                        : "transparent"
            border.width: filterButton.visualFocus
                ? Theme.controlBorderWidth
                : (filterButton.active ? root.outlineWidth : 0)
            border.color: filterButton.visualFocus
                ? Theme.colors.accent.focus
                : Theme.floatingBorderColor
        }

        contentItem: Item {
            implicitWidth: filterRow.implicitWidth
            implicitHeight: filterRow.implicitHeight

            Row {
                id: filterRow
                anchors.centerIn: parent
                spacing: 5
                opacity: filterButton.active ? 1.0 : 0.4

                ControlsImpl.IconImage {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    source: filterButton.iconSource
                    sourceSize: Theme.iconSourceSize(14, 14)
                    color: filterButton.iconColor
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: String(filterButton.count)
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.secondaryFontSize
                    font.weight: filterButton.active ? Font.DemiBold : Font.Normal
                    font.preferTypoLineMetrics: true
                    color: !filterButton.active
                        ? Theme.colors.text.disabled
                        : (filterButton.hovered || filterButton.visualFocus)
                            ? Theme.colors.text.active
                            : Theme.colors.text.primary
                }
            }
        }

        Tooltip {
            visible: filterButton.hovered && filterButton.tooltip.length > 0
            text: filterButton.tooltip
        }
    }

    Row {
        id: filters
        anchors.right: parent.right
        anchors.rightMargin: Theme.panelPadding
        anchors.top: parent.top
        anchors.topMargin: Theme.chromeInsetY
        spacing: 4
        visible: !root.playChecks && !root.pending

        SeverityFilterButton {
            anchors.verticalCenter: parent.verticalCenter
            iconSource: Qt.resolvedUrl("icons/error-circle-fill.svg")
            iconColor: Theme.colors.syntax.error
            count: root.muri ? root.analysisSession.muriIssueCount : root.validationCounts.errors
            active: root.showErrors
            tooltip: root.muri
                ? qsTrId("validation.muri.alert.muri")
                : qsTrId("validation.severity.error")
            onClicked: root.toggleActiveSeverityFilter("error")
        }

        SeverityFilterButton {
            anchors.verticalCenter: parent.verticalCenter
            iconSource: Qt.resolvedUrl("icons/warning-fill.svg")
            iconColor: Theme.colors.syntax.warning
            count: root.muri ? root.analysisSession.muriWarningCount : root.validationCounts.warnings
            active: root.showWarnings
            tooltip: root.muri
                ? qsTrId("validation.muri.alert.warning")
                : qsTrId("validation.severity.warning")
            onClicked: root.toggleActiveSeverityFilter("warning")
        }
    }

    Label {
        id: summary
        anchors.left: parent.left
        anchors.right: filters.visible ? filters.left : parent.right
        anchors.margins: Theme.panelPadding
        anchors.verticalCenter: filters.verticalCenter
        elide: Text.ElideRight
        text: root.pending ? qsTrId("qml.analyzing") : root.playChecks
            ? qsTrId("play.issues.summary").arg(root.analysisSession.playIssueCount) : root.muri
            ? qsTrId("validation.muri.summary").arg(root.analysisSession.muriIssueCount)
                .arg(root.analysisSession.muriWarningCount)
            : qsTrId("qml.1_errors_2_warnings").arg(root.documentSession.syntaxErrorCount)
                .arg(root.documentSession.syntaxWarningCount)
        color: Theme.colors.text.secondary
        font.family: Theme.uiFont
        font.pixelSize: Theme.uiFontSize
    }

    Item {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: filters.bottom
        anchors.bottom: parent.bottom

        ListView {
            id: issueList
            anchors.fill: parent
            anchors.topMargin: 6
            anchors.bottomMargin: 6
            spacing: 2
            clip: true
            visible: !root.pending
            model: root.rows

            delegate: AnalysisIssueRow {
                titleText: root.muri || root.playChecks
                    ? qsTrId("validation.muri.issue_heading").arg(modelData.title)
                        .arg(modelData.alert === "warning" ? qsTrId("validation.muri.alert.warning")
                            : qsTrId("validation.muri.alert.muri"))
                    : modelData.code === "missing_difficulty_level" ? qsTrId("validation.difficulty_header")
                    : modelData.severity === "error" ? qsTrId("validation.severity.error")
                    : qsTrId("validation.severity.warning")
                timeText: root.muri || root.playChecks ? root.formatSecond(modelData.second) : ""
                locationText: !root.muri && !root.playChecks && modelData.code === "missing_difficulty_level"
                    ? "" : "L%1:C%2".arg(modelData.line).arg(modelData.column)
                bodyText: modelData.detail
            }
            ScrollBar.vertical: AppScrollBar {}
        }

        AnalysisEmptyState {
            visible: root.pending || root.empty
            pending: root.pending
            text: pending ? qsTrId("qml.analyzing") : root.playChecks
                ? qsTrId("play.issues.empty") : root.muri
                ? qsTrId("validation.no_muri_issues_detected") : qsTrId("validation.no_syntax_errors_detected")
        }
    }
}
