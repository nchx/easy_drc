import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import EasyDRC 1.0
import "../../components"

// 纯 QML 的 DFM 检查结果面板。记录、范围和过滤状态都由
// DfmResultsModel 持有；TableView 只绑定它的 findings 表模型。
Item {
    id: root

    required property ProjectSession session
    readonly property DfmResultsModel results: session ? session.results : null
    readonly property string displayUnit: session ? session.unit : "mm"
    readonly property bool compact: width < 860
    property int selectedRow: -1
    onResultsChanged: selectedRow = -1

    readonly property var columns: [
        { "title": "编号", "width": 64, "align": "left", "suffix": "" },
        { "title": "判定", "width": 94, "align": "left", "suffix": "" },
        { "title": "检查规则", "width": 132, "align": "left", "suffix": "" },
        { "title": "Step", "width": 86, "align": "left", "suffix": "" },
        { "title": "图层", "width": 138, "align": "left", "suffix": "" },
        { "title": "实测", "width": 86, "align": "right", "suffix": "length" },
        { "title": "限值", "width": 86, "align": "right", "suffix": "length" },
        { "title": "差值", "width": 86, "align": "right", "suffix": "length" },
        { "title": "面积", "width": 102, "align": "right", "suffix": "area" },
        { "title": "类型", "width": 70, "align": "left", "suffix": "" },
        { "title": "坐标 A → B", "width": 300, "align": "left", "suffix": "length" }
    ]

    function columnTitle(column) {
        if (column.suffix === "length")
            return column.title + " " + root.displayUnit;
        if (column.suffix === "area")
            return column.title + " " + root.displayUnit + "²";
        return column.title;
    }

    function exportUrlWithSuffix(url, suffix) {
        let text = String(url);
        const slash = Math.max(text.lastIndexOf("/"), text.lastIndexOf("\\"));
        const name = text.substring(slash + 1);
        if (name.length > 0 && name.indexOf(".") < 0)
            text += "." + suffix;
        return text;
    }

    function selectHistory(index) {
        selectedRow = -1;
        if (results)
            results.setHistoryIndex(index);
    }

    function selectScope(index) {
        selectedRow = -1;
        if (results)
            results.setScopeIndex(index);
    }

    function selectFilter(index) {
        selectedRow = -1;
        if (results)
            results.setFilterIndex(index);
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.panelBg
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 4

        RowLayout {
            Layout.fillWidth: true
            spacing: 5
            visible: !root.compact

            AppComboBox {
                objectName: "dfmHistory"
                Layout.preferredWidth: 172
                model: root.results ? root.results.histories : []
                currentIndex: root.results ? root.results.historyIndex : -1
                onActivated: root.selectHistory(currentIndex)
                onCurrentIndexChanged: {
                    if (root.results && currentIndex >= 0 &&
                        currentIndex !== root.results.historyIndex)
                        root.selectHistory(currentIndex);
                }
            }

            AppComboBox {
                objectName: "dfmScope"
                Layout.fillWidth: true
                Layout.minimumWidth: 150
                model: root.results ? root.results.scopes : []
                textRole: "label"
                currentIndex: root.results ? root.results.scopeIndex : 0
                onActivated: root.selectScope(currentIndex)
                onCurrentIndexChanged: {
                    if (root.results && currentIndex >= 0 &&
                        currentIndex !== root.results.scopeIndex)
                        root.selectScope(currentIndex);
                }
            }

            Button {
                objectName: "dfmLocateMinimum"
                implicitHeight: 28
                text: root.results ? root.results.minimumText : "定位最小值"
                visible: root.results ? root.results.minimumVisible : false
                enabled: root.results ? root.results.minimumEnabled : false
                onClicked: {
                    if (root.results)
                        root.results.locateMinimum();
                }
            }

            AppComboBox {
                objectName: "dfmFilter"
                Layout.preferredWidth: 88
                model: root.results ? root.results.filters : []
                currentIndex: root.results ? root.results.filterIndex : 0
                onActivated: root.selectFilter(currentIndex)
                onCurrentIndexChanged: {
                    if (root.results && currentIndex >= 0 &&
                        currentIndex !== root.results.filterIndex)
                        root.selectFilter(currentIndex);
                }
            }

            Text {
                objectName: "dfmCount"
                Layout.maximumWidth: 110
                text: root.results ? root.results.countText : ""
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontTiny
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }

            Text {
                objectName: "dfmResultsDisplayUnit"
                text: "单位 · " + root.displayUnit
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontTiny
                verticalAlignment: Text.AlignVCenter
            }

            Button {
                objectName: "dfmExport"
                implicitHeight: 28
                text: "导出全量"
                enabled: root.results && root.results.histories.length > 0
                onClicked: exportDialog.open()
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            visible: root.compact

            RowLayout {
                Layout.fillWidth: true
                spacing: 5

                AppComboBox {
                    Layout.preferredWidth: 132
                    model: root.results ? root.results.histories : []
                    currentIndex: root.results ? root.results.historyIndex : -1
                    onActivated: root.selectHistory(currentIndex)
                    onCurrentIndexChanged: {
                        if (root.results && currentIndex >= 0 &&
                            currentIndex !== root.results.historyIndex)
                            root.selectHistory(currentIndex);
                    }
                }

                AppComboBox {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 100
                    model: root.results ? root.results.scopes : []
                    textRole: "label"
                    currentIndex: root.results ? root.results.scopeIndex : 0
                    onActivated: root.selectScope(currentIndex)
                    onCurrentIndexChanged: {
                        if (root.results && currentIndex >= 0 &&
                            currentIndex !== root.results.scopeIndex)
                            root.selectScope(currentIndex);
                    }
                }

                Button {
                    implicitHeight: 28
                    text: root.results ? root.results.minimumText : "定位最小值"
                    visible: root.results ? root.results.minimumVisible : false
                    enabled: root.results ? root.results.minimumEnabled : false
                    onClicked: {
                        if (root.results)
                            root.results.locateMinimum();
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 5

                AppComboBox {
                    Layout.preferredWidth: 88
                    model: root.results ? root.results.filters : []
                    currentIndex: root.results ? root.results.filterIndex : 0
                    onActivated: root.selectFilter(currentIndex)
                    onCurrentIndexChanged: {
                        if (root.results && currentIndex >= 0 &&
                            currentIndex !== root.results.filterIndex)
                            root.selectFilter(currentIndex);
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: root.results ? root.results.countText : ""
                    color: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontTiny
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }

                Text {
                    text: "单位 · " + root.displayUnit
                    color: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontTiny
                    verticalAlignment: Text.AlignVCenter
                }

                Button {
                    implicitHeight: 28
                    text: "导出"
                    enabled: root.results && root.results.histories.length > 0
                    onClicked: exportDialog.open()
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 7

            Text {
                objectName: "dfmSummary"
                Layout.fillWidth: true
                text: root.results ? root.results.summary : "暂无检查记录"
                color: Theme.statusText
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSmall
                elide: Text.ElideRight
                ToolTip.visible: summaryPointer.hovered && text.length > 0
                ToolTip.text: root.results ? root.results.summaryTooltip : text

                HoverHandler {
                    id: summaryPointer
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 7

            Text {
                objectName: "dfmOverview"
                Layout.fillWidth: true
                text: root.results ? root.results.overview : ""
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontTiny
                elide: Text.ElideRight
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            Rectangle {
                id: tableHeader
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 25
                color: Theme.chromeBg
                clip: true

                Row {
                    x: -table.contentX
                    height: parent.height
                    spacing: 0

                    Repeater {
                        model: root.columns

                        delegate: Rectangle {
                            required property var modelData
                            required property int index

                            width: modelData.width
                            height: tableHeader.height
                            color: headerPointer.containsMouse ? Theme.hoverBg : "transparent"

                            Text {
                                anchors.fill: parent
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                text: root.columnTitle(modelData)
                                color: root.results && root.results.sortColumn === index
                                           ? Theme.textPrimary : Theme.textSecondary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontTiny
                                font.bold: root.results && root.results.sortColumn === index
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.rightMargin: 4
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.results && root.results.sortColumn === index
                                          ? (root.results.sortAscending ? "▲" : "▼") : ""
                                color: Theme.accent
                                font.family: Theme.fontFamily
                                font.pixelSize: 8
                            }

                            MouseArea {
                                id: headerPointer
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (!root.results)
                                        return;
                                    root.selectedRow = -1;
                                    const ascending = root.results.sortColumn === index
                                                      ? !root.results.sortAscending : true;
                                    root.results.sortFindings(index, ascending);
                                }
                            }
                        }
                    }
                }
            }

            TableView {
                id: table
                objectName: "dfmFindings"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: tableHeader.bottom
                anchors.bottom: parent.bottom
                clip: true
                model: root.results ? root.results.findings : null
                rowHeightProvider: function(row) { return 25; }
                columnWidthProvider: function(column) {
                    return column >= 0 && column < root.columns.length ? root.columns[column].width : 80;
                }
                alternatingRows: true

                delegate: Rectangle {
                    required property int row
                    required property int column
                    required property var model

                    implicitWidth: root.columns[column].width
                    implicitHeight: 25
                    color: root.selectedRow === row
                               ? Theme.selectedBg
                               : (row % 2 ? Theme.panelBandBg : Theme.panelBg)

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        text: model.display ?? ""
                        color: model.foreground || Theme.textSecondary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fontTiny
                        verticalAlignment: Text.AlignVCenter
                        horizontalAlignment: root.columns[column].align === "right"
                                             ? Text.AlignRight : Text.AlignLeft
                        elide: Text.ElideRight

                        HoverHandler {
                            id: cellHover
                        }

                        ToolTip.visible: cellHover.hovered && Boolean(model.tooltip)
                        ToolTip.text: model.tooltip ?? ""
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.selectedRow = row;
                            if (root.results)
                                root.results.locateRow(row);
                        }
                    }
                }

                ScrollBar.horizontal: ScrollBar {
                    id: horizontalBar
                    policy: table.contentWidth > table.width
                            ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                    height: 7
                    background: Item {}
                    contentItem: Rectangle {
                        implicitHeight: 4
                        radius: 2
                        color: Theme.controlBorder
                        opacity: horizontalBar.pressed ? 0.95 : 0.6
                    }
                }
                ScrollBar.vertical: ScrollBar {
                    id: verticalBar
                    policy: table.contentHeight > table.height
                            ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                    width: 7
                    background: Item {}
                    contentItem: Rectangle {
                        implicitWidth: 4
                        radius: 2
                        color: Theme.controlBorder
                        opacity: verticalBar.pressed ? 0.95 : 0.6
                    }
                }
            }

            Text {
                anchors.centerIn: table
                visible: table.rows === 0
                text: root.results ? root.results.countText : "暂无检查记录"
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSmall
            }
        }
    }

    FileDialog {
        id: exportDialog
        title: "导出全量检查结果"
        fileMode: FileDialog.SaveFile
        defaultSuffix: {
            const filter = String(selectedNameFilter || "").toLowerCase();
            if (filter.indexOf("html") >= 0)
                return "html";
            if (filter.indexOf("csv") >= 0)
                return "csv";
            return "json";
        }
        nameFilters: ["JSON (*.json)", "HTML (*.html)", "CSV (*.csv)"]
        currentFile: root.results ? root.results.suggestedExportBaseUrl : ""
        onAccepted: {
            if (root.results)
                root.results.exportToUrl(root.exportUrlWithSuffix(selectedFile, defaultSuffix));
        }
    }

    Dialog {
        id: errorDialog
        property string message
        title: "导出失败"
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok
        palette.window: Theme.panelBg
        palette.windowText: Theme.textPrimary
        palette.base: Theme.fieldBg
        palette.text: Theme.textPrimary
        palette.button: Theme.chromeBg
        palette.buttonText: Theme.textPrimary
        background: Rectangle {
            color: Theme.panelBg
            border.color: Theme.controlBorder
            radius: Theme.radiusLarge
        }
        contentItem: Text {
            width: 420
            text: errorDialog.message
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }
    }

    Connections {
        target: root.results

        function onErrorOccurred(message) {
            errorDialog.message = message;
            errorDialog.open();
        }
    }
}
