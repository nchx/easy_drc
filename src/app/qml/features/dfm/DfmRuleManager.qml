import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import EasyDRC 1.0
import "../../components"

// 纯 QML 的 DFM 规则管理器。模型负责规则草稿、校验和保存，
// 这个组件只负责控件、布局和用户交互。
Dialog {
    id: root

    required property ProjectSession session
    readonly property DfmRuleEditorModel ruleEditor: session ? session.ruleEditor : null

    objectName: "dfmManager"
    title: "DFM 规则管理器"
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    anchors.centerIn: Overlay.overlay
    width: Math.min(1120, Overlay.overlay ? Overlay.overlay.width - 32 : 1120)
    height: Math.min(760, Overlay.overlay ? Overlay.overlay.height - 32 : 760)
    padding: 0
    readonly property bool compact: width < 960
    readonly property int catalogWidth: compact ? 220 : 300
    palette.window: Theme.panelBg
    palette.windowText: Theme.textPrimary
    palette.base: Theme.fieldBg
    palette.alternateBase: Theme.panelBandBg
    palette.text: Theme.textPrimary
    palette.placeholderText: Theme.textMuted
    palette.button: Theme.chromeBg
    palette.buttonText: Theme.textPrimary
    palette.brightText: Theme.textPrimary
    palette.highlight: Theme.selectedBg
    palette.highlightedText: Theme.textPrimary
    palette.mid: Theme.controlBorder
    palette.dark: Theme.chromeLine

    background: Rectangle {
        color: Theme.panelBg
        border.color: Theme.controlBorder
        radius: Theme.radiusLarge
    }

    onOpened: {
        if (root.ruleEditor)
            root.ruleEditor.beginEdit();
    }

    Connections {
        target: root.ruleEditor

        function onSaved() {
            root.close();
        }

        function onConfirmationRequired() {
            confirmDialog.open();
        }

        function onErrorOccurred(message) {
            errorDialog.message = message;
            errorDialog.open();
        }
    }

    header: Rectangle {
        implicitHeight: 40
        color: Theme.chromeBg

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 8
            spacing: 8

            Text {
                Layout.fillWidth: true
                text: root.title
                color: Theme.textPrimary
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontTitle
                font.bold: true
                verticalAlignment: Text.AlignVCenter
            }

            Text {
                objectName: "dfmRuleDisplayUnit"
                text: root.ruleEditor ? "单位 · " + root.ruleEditor.unitName : "单位 · mm"
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSmall
                verticalAlignment: Text.AlignVCenter
            }

            Button {
                id: closeButton
                objectName: "closeDfmManager"
                text: "×"
                implicitWidth: 28
                implicitHeight: 28
                flat: true
                onClicked: root.close()
                contentItem: Text {
                    text: closeButton.text
                    color: closeButton.hovered ? Theme.textPrimary : Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: 18
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: Theme.radius
                    color: closeButton.hovered ? Theme.hoverBg : "transparent"
                }
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Theme.panelLine
        }
    }

    contentItem: Item {
        implicitWidth: 1000
        implicitHeight: 650

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 10
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 7

                Text {
                    text: "规则组"
                    color: Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                }

                TextField {
                    id: groupNameField
                    objectName: "groupName"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 180
                    implicitHeight: 28
                    text: root.ruleEditor ? root.ruleEditor.groupName : ""
                    placeholderText: "输入规则组名称"
                    selectByMouse: true
                    color: Theme.textPrimary
                    placeholderTextColor: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    background: Rectangle {
                        radius: Theme.radius
                        color: Theme.fieldBg
                        border.color: Theme.controlBorder
                    }
                    onTextChanged: {
                        if (root.ruleEditor && text !== root.ruleEditor.groupName)
                            root.ruleEditor.setGroupName(text);
                    }
                }

                Button {
                    objectName: "newGroup"
                    text: "新建"
                    implicitHeight: 28
                    onClicked: {
                        if (!root.ruleEditor)
                            return;
                        root.ruleEditor.newGroup();
                        groupNameField.forceActiveFocus();
                        groupNameField.selectAll();
                    }
                }

                Button {
                    objectName: "duplicateGroup"
                    text: "复制为新组"
                    implicitHeight: 28
                    onClicked: {
                        if (root.ruleEditor)
                            root.ruleEditor.duplicateGroup();
                    }
                }

                Button {
                    objectName: "importGroup"
                    text: "导入…"
                    implicitHeight: 28
                    onClicked: importDialog.open()
                }

                Button {
                    objectName: "exportGroup"
                    text: "导出…"
                    implicitHeight: 28
                    onClicked: exportDialog.open()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 10

                ColumnLayout {
                    Layout.preferredWidth: root.catalogWidth
                    Layout.minimumWidth: root.compact ? 190 : 250
                    Layout.fillHeight: true
                    spacing: 5

                    RowLayout {
                        Layout.fillWidth: true

                        Text {
                            text: "规则目录"
                            color: Theme.textSecondary
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fontBody
                            font.bold: true
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Text {
                            text: root.ruleEditor ? root.ruleEditor.totalLoaded : ""
                            color: Theme.textMuted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fontSmall
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: Theme.panelBg
                        border.color: Theme.controlBorder
                        radius: Theme.radius
                        clip: true

                        ListView {
                            id: ruleList
                            objectName: "ruleList"
                            anchors.fill: parent
                            anchors.margins: 1
                            clip: true
                            model: root.ruleEditor ? root.ruleEditor.catalog : null
                            currentIndex: root.ruleEditor ? root.ruleEditor.currentRule : -1
                            boundsBehavior: Flickable.StopAtBounds

                            // The catalog resets when a rule or scope changes. Wait
                            // for the new delegates and section headers to be laid out.
                            function revealCurrentRule() {
                                if (currentIndex < 0 || currentIndex >= count)
                                    return;
                                forceLayout();
                                if (currentIndex === count - 1)
                                    positionViewAtEnd();
                                else
                                    positionViewAtIndex(currentIndex, ListView.Contain);
                            }

                            Connections {
                                target: ruleList.model
                                function onModelReset() {
                                    Qt.callLater(ruleList.revealCurrentRule);
                                }
                            }

                            section.property: "category"
                            section.criteria: ViewSection.FullString
                            section.delegate: Rectangle {
                                width: ListView.view.width
                                height: 24
                                color: Theme.panelBandBg

                                Text {
                                    anchors.fill: parent
                                    anchors.leftMargin: 9
                                    text: section
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                    font.bold: true
                                    verticalAlignment: Text.AlignVCenter
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: Theme.panelLine
                                }
                            }

                            delegate: Rectangle {
                                width: ListView.view.width
                                height: 30
                                color: ruleList.currentIndex === index
                                           ? Theme.selectedBg
                                           : (rulePointer.containsMouse ? Theme.hoverBg : "transparent")

                                CheckBox {
                                    id: ruleCheck
                                    objectName: "ruleCheck_" + index
                                    x: 7
                                    width: 20
                                    height: 20
                                    anchors.verticalCenter: parent.verticalCenter
                                    tristate: true
                                    checkState: model.checkState
                                    onToggled: {
                                        if (root.ruleEditor)
                                            root.ruleEditor.setRuleEnabled(model.ruleIndex,
                                                                           ruleCheck.checkState === 2);
                                    }
                                    contentItem: Item {}
                                }

                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: 34
                                    anchors.right: ruleSummaryText.left
                                    anchors.rightMargin: 7
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: model.name
                                    color: model.enabled ? Theme.textPrimary : Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontBody
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                }

                                Text {
                                    id: ruleSummaryText
                                    anchors.right: parent.right
                                    anchors.rightMargin: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: root.compact ? (model.enabled ? 52 : 16) : 76
                                    text: model.summary
                                    color: model.enabled ? Theme.success : Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                }

                                MouseArea {
                                    id: rulePointer
                                    anchors.fill: parent
                                    anchors.leftMargin: 26
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (root.ruleEditor)
                                            root.ruleEditor.selectRule(model.ruleIndex);
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: Theme.panelLine
                                    opacity: 0.55
                                }
                            }

                            ScrollBar.vertical: ScrollBar {
                                id: ruleListBar
                                width: 6
                                policy: ruleList.contentHeight > ruleList.height
                                        ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                                background: Item {}
                                contentItem: Rectangle {
                                    implicitWidth: 4
                                    radius: 2
                                    color: Theme.controlBorder
                                    opacity: ruleListBar.pressed ? 0.95 : 0.6
                                }
                            }

                            onCurrentIndexChanged: {
                                if (root.ruleEditor && currentIndex >= 0 &&
                                    currentIndex !== root.ruleEditor.currentRule)
                                    root.ruleEditor.selectRule(currentIndex);
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 116
                        color: Theme.panelBandBg
                        radius: Theme.radius
                        border.color: Theme.panelLine

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 9
                            spacing: 3

                            Text {
                                text: "规则属性"
                                color: Theme.textSecondary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                                font.bold: true
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "编号与版本"
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.versionText : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "检查对象"
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.objectLabel : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "测量属性"
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.measurementLabel : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "检查方式"
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.methodLabel : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }
                }

                ScrollView {
                    id: editorScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.vertical: ScrollBar {
                        id: editorScrollBar
                        width: 8
                        policy: root.compact ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                        background: Item {}
                        contentItem: Rectangle {
                            implicitWidth: 4
                            radius: 2
                            color: Theme.controlBorder
                            opacity: editorScrollBar.pressed ? 0.95 : 0.6
                        }
                    }
                    background: Rectangle {
                        color: Theme.panelBg
                        border.color: Theme.panelLine
                        radius: Theme.radius
                    }

                    ColumnLayout {
                        width: Math.max(0, editorScroll.availableWidth - 8)
                        spacing: 7

                        RowLayout {
                            Layout.fillWidth: true
                            Text {
                                Layout.fillWidth: true
                                text: root.ruleEditor ? root.ruleEditor.title : ""
                                color: Theme.textPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: 16
                                font.bold: true
                                elide: Text.ElideRight
                            }
                            Rectangle {
                                implicitWidth: stateLabel.implicitWidth + 14
                                implicitHeight: 22
                                radius: Theme.radius
                                color: root.ruleEditor && root.ruleEditor.enabled
                                          ? Theme.enabledBg : Theme.chromeBg
                                Text {
                                    id: stateLabel
                                    anchors.centerIn: parent
                                    text: root.ruleEditor ? root.ruleEditor.stateText : ""
                                    color: root.ruleEditor && root.ruleEditor.enabled
                                               ? Theme.success : Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                            }
                        }

                        Text {
                            objectName: "ruleDescription"
                            Layout.fillWidth: true
                            text: root.ruleEditor ? root.ruleEditor.description : ""
                            color: Theme.textSecondary
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fontBody
                            wrapMode: Text.WordWrap
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 1
                            color: Theme.panelLine
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Text {
                                text: "检查范围"
                                color: Theme.textSecondary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }

                            AppComboBox {
                                objectName: "ruleScope"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 120
                                Layout.maximumWidth: root.compact ? 180 : 100000
                                model: root.ruleEditor ? root.ruleEditor.scopes : []
                                textRole: "label"
                                currentIndex: root.ruleEditor ? root.ruleEditor.currentScope : -1
                                onActivated: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.selectScope(currentIndex);
                                }
                                onCurrentIndexChanged: {
                                    if (root.ruleEditor && currentIndex >= 0 &&
                                        currentIndex !== root.ruleEditor.currentScope)
                                        root.ruleEditor.selectScope(currentIndex);
                                }
                            }

                            CheckBox {
                                objectName: "scopeEnabled"
                                text: "启用"
                                checked: root.ruleEditor ? root.ruleEditor.scopeEnabled : false
                                visible: root.ruleEditor && root.ruleEditor.scopes.length > 1
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                                onToggled: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setScopeEnabled(checked);
                                }
                            }

                            Button {
                                objectName: "addScope"
                                text: "新增范围"
                                implicitHeight: 28
                                onClicked: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.addScope();
                                }
                            }

                            Button {
                                objectName: "removeScope"
                                text: "移除"
                                implicitHeight: 28
                                enabled: root.ruleEditor ? root.ruleEditor.canRemoveScope : false
                                onClicked: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.removeScope();
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Text {
                                text: "Step"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }
                            AppComboBox {
                                objectName: "ruleStep"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 120
                                Layout.maximumWidth: root.compact ? 170 : 100000
                                model: root.ruleEditor ? root.ruleEditor.steps : []
                                textRole: "label"
                                currentIndex: root.ruleEditor ? root.ruleEditor.currentStep : -1
                                onActivated: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.selectStep(currentIndex);
                                }
                                onCurrentIndexChanged: {
                                    if (root.ruleEditor && currentIndex >= 0 &&
                                        currentIndex !== root.ruleEditor.currentStep)
                                        root.ruleEditor.selectStep(currentIndex);
                                }
                            }
                            Text {
                                text: root.ruleEditor ? root.ruleEditor.layerCountText : ""
                                Layout.maximumWidth: root.compact ? 120 : 100000
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                                elide: Text.ElideRight
                            }
                            Button {
                                objectName: "selectAllLayers"
                                text: "全选"
                                implicitHeight: 28
                                enabled: root.ruleEditor ? root.ruleEditor.hasLayers : false
                                onClicked: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.selectAllLayers();
                                }
                            }
                            Button {
                                objectName: "clearLayers"
                                text: "清空"
                                implicitHeight: 28
                                enabled: root.ruleEditor ? root.ruleEditor.hasLayers : false
                                onClicked: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.clearLayers();
                                }
                            }
                        }

                        Rectangle {
                            id: layerListFrame
                            objectName: "ruleSource"
                            Layout.fillWidth: true
                            Layout.preferredHeight: 92
                            visible: root.ruleEditor && root.ruleEditor.hasLayers
                            clip: true
                            color: Theme.fieldBg
                            border.color: Theme.controlBorder
                            radius: Theme.radius

                            ListView {
                                id: layerList
                                anchors.fill: parent
                                anchors.margins: 1
                                clip: true
                                model: root.ruleEditor ? root.ruleEditor.layers : null
                                boundsBehavior: Flickable.StopAtBounds

                                delegate: Item {
                                    width: ListView.view.width
                                    height: 25

                                    CheckBox {
                                        id: layerCheck
                                        x: 7
                                        width: 20
                                        height: 20
                                        anchors.verticalCenter: parent.verticalCenter
                                        checked: model.selected
                                        contentItem: Item {}
                                        onToggled: {
                                            if (root.ruleEditor)
                                                root.ruleEditor.setLayerChecked(index, checked);
                                        }
                                    }

                                    Text {
                                        anchors.left: parent.left
                                        anchors.leftMargin: 34
                                        anchors.right: parent.right
                                        anchors.rightMargin: 12
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: model.name
                                        color: model.missing ? Theme.danger
                                                             : (layerCheck.checked ? Theme.textPrimary
                                                                                   : Theme.textSecondary)
                                        font.family: Theme.fontFamily
                                        font.pixelSize: Theme.fontSmall
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                }

                                ScrollBar.vertical: ScrollBar {
                                    id: layerScrollBar
                                    width: 8
                                    policy: layerList.contentHeight > layerList.height
                                            ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                                    background: Item {}
                                    contentItem: Rectangle {
                                        implicitWidth: 4
                                        radius: 2
                                        color: Theme.textMuted
                                        opacity: layerScrollBar.pressed ? 0.95 : 0.72
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: root.ruleEditor && root.ruleEditor.maskOptionsVisible
                            Text {
                                text: "目标阻焊层"
                                color: Theme.textSecondary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }
                            AppComboBox {
                                objectName: "targetMask"
                                Layout.fillWidth: true
                                model: root.ruleEditor ? root.ruleEditor.maskLayers : []
                                currentIndex: root.ruleEditor ? root.ruleEditor.maskIndex : -1
                                onActivated: root.ruleEditor.selectMask(currentIndex)
                            }
                        }

                        CheckBox {
                            objectName: "includeNonSmd"
                            visible: root.ruleEditor && root.ruleEditor.padOptionsVisible
                            text: "同时检查非 SMD 的 Flash（含过孔焊盘）"
                            checked: root.ruleEditor && root.ruleEditor.includeNonSmd
                            onToggled: root.ruleEditor.setIncludeNonSmd(checked)
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: root.ruleEditor && root.ruleEditor.angleVisible
                            Text {
                                text: "凹角上限（°）"
                                color: Theme.textSecondary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }
                            TextField {
                                objectName: "maxAngle"
                                Layout.preferredWidth: 94
                                implicitHeight: 28
                                text: root.ruleEditor ? root.ruleEditor.maxAngle : ""
                                color: Theme.textPrimary
                                horizontalAlignment: TextInput.AlignRight
                                background: Rectangle {
                                    color: Theme.fieldBg
                                    border.color: Theme.controlBorder
                                    radius: Theme.radius
                                }
                                onTextEdited: root.ruleEditor.setMaxAngle(text)
                            }
                            Item { Layout.fillWidth: true }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: root.ruleEditor && !root.ruleEditor.presenceOnly
                            Text {
                                text: "分级阈值"
                                color: Theme.textSecondary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }
                            Item { Layout.fillWidth: true }
                            Text {
                                text: root.ruleEditor ? "单位 · " + root.ruleEditor.unitName : "单位 · mm"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                            }
                            Button {
                                text: "恢复默认阈值"
                                implicitHeight: 25
                                onClicked: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.resetBands();
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: root.ruleEditor && !root.ruleEditor.presenceOnly
                            spacing: 8

                            ColumnLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "红 · 违规"
                                    color: Theme.dfmRed
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                                TextField {
                                    objectName: "redLimit"
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    text: root.ruleEditor ? root.ruleEditor.red : ""
                                    horizontalAlignment: TextInput.AlignRight
                                    color: Theme.textPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontBody
                                    background: Rectangle {
                                        color: Theme.fieldBg
                                        border.color: Theme.controlBorder
                                        radius: Theme.radius
                                    }
                                    onTextChanged: {
                                        if (root.ruleEditor && text !== root.ruleEditor.red)
                                            root.ruleEditor.setRed(text);
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.ranges[0] : ""
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontTiny
                                    elide: Text.ElideRight
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "黄 · 警告"
                                    color: Theme.dfmYellow
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                                TextField {
                                    objectName: "yellowLimit"
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    text: root.ruleEditor ? root.ruleEditor.yellow : ""
                                    horizontalAlignment: TextInput.AlignRight
                                    color: Theme.textPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontBody
                                    background: Rectangle {
                                        color: Theme.fieldBg
                                        border.color: Theme.controlBorder
                                        radius: Theme.radius
                                    }
                                    onTextChanged: {
                                        if (root.ruleEditor && text !== root.ruleEditor.yellow)
                                            root.ruleEditor.setYellow(text);
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.ranges[1] : ""
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontTiny
                                    elide: Text.ElideRight
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "绿 · 提示"
                                    color: Theme.dfmGreen
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontSmall
                                }
                                TextField {
                                    objectName: "greenLimit"
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    text: root.ruleEditor ? root.ruleEditor.green : ""
                                    horizontalAlignment: TextInput.AlignRight
                                    color: Theme.textPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontBody
                                    background: Rectangle {
                                        color: Theme.fieldBg
                                        border.color: Theme.controlBorder
                                        radius: Theme.radius
                                    }
                                    onTextChanged: {
                                        if (root.ruleEditor && text !== root.ruleEditor.green)
                                            root.ruleEditor.setGreen(text);
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.ranges[2] : ""
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontTiny
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                text: "报告等级"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }
                            AppComboBox {
                                objectName: "ruleReport"
                                Layout.preferredWidth: 112
                                model: ["全部", "红黄", "仅红"]
                                currentIndex: root.ruleEditor ? root.ruleEditor.reportIndex : 0
                                onActivated: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setReportIndex(currentIndex);
                                }
                                onCurrentIndexChanged: {
                                    if (root.ruleEditor && currentIndex >= 0 &&
                                        currentIndex !== root.ruleEditor.reportIndex)
                                        root.ruleEditor.setReportIndex(currentIndex);
                                }
                            }
                            Text {
                                text: "测量上限"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }
                            TextField {
                                objectName: "budget"
                                Layout.preferredWidth: 110
                                implicitHeight: 28
                                text: root.ruleEditor ? root.ruleEditor.budget : ""
                                horizontalAlignment: TextInput.AlignRight
                                color: Theme.textPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                                background: Rectangle {
                                    color: Theme.fieldBg
                                    border.color: Theme.controlBorder
                                    radius: Theme.radius
                                }
                                onTextChanged: {
                                    if (root.ruleEditor && text !== root.ruleEditor.budget)
                                        root.ruleEditor.setBudget(text);
                                }
                            }
                            Item { Layout.fillWidth: true }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: root.ruleEditor && root.ruleEditor.widthOptionsVisible
                            spacing: 8

                            CheckBox {
                                objectName: "checkNecks"
                                text: "颈缩"
                                checked: root.ruleEditor ? root.ruleEditor.checkNecks : false
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                                onToggled: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setCheckNecks(checked);
                                }
                            }
                            CheckBox {
                                objectName: "checkSpikes"
                                text: "尖刺"
                                checked: root.ruleEditor ? root.ruleEditor.checkSpikes : false
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                                onToggled: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setCheckSpikes(checked);
                                }
                            }
                            Text {
                                text: "过滤百分比"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                            }
                            TextField {
                                objectName: "widthFailurePercent"
                                Layout.preferredWidth: 72
                                implicitHeight: 28
                                text: root.ruleEditor ? root.ruleEditor.failurePercent : ""
                                horizontalAlignment: TextInput.AlignRight
                                color: Theme.textPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                                background: Rectangle {
                                    color: Theme.fieldBg
                                    border.color: Theme.controlBorder
                                    radius: Theme.radius
                                }
                                onTextChanged: {
                                    if (root.ruleEditor && text !== root.ruleEditor.failurePercent)
                                        root.ruleEditor.setFailurePercent(text);
                                }
                            }
                            Text {
                                text: "%"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            CheckBox {
                                objectName: "required"
                                text: "必检"
                                checked: root.ruleEditor ? root.ruleEditor.required : false
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                                onToggled: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setRequired(checked);
                                }
                            }
                            CheckBox {
                                objectName: "allowEmpty"
                                text: "允许无适用对象"
                                checked: root.ruleEditor ? root.ruleEditor.allowEmpty : false
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSmall
                                onToggled: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setAllowEmpty(checked);
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.ruleEditor && root.ruleEditor.presenceOnly
                                  ? "命中即为红色违规，无需设置距离阈值。"
                                  : "红、黄、绿阈值按当前显示单位输入，保存时统一转换为 DBU。"
                            color: Theme.textMuted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fontSmall
                            wrapMode: Text.WordWrap
                        }
                        Item { Layout.fillHeight: true }
                    }
                }
            }
        }
    }

    footer: Rectangle {
        implicitHeight: 54
        color: Theme.chromeBg

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 1
            color: Theme.panelLine
        }

        RowLayout {
            anchors.fill: parent
            anchors.margins: 10
            spacing: 8

            Text {
                objectName: "ruleHint"
                Layout.fillWidth: true
                text: root.ruleEditor ? root.ruleEditor.message : ""
                color: root.ruleEditor && root.ruleEditor.error ? Theme.danger : Theme.textSecondary
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSmall
                elide: Text.ElideRight
                ToolTip.visible: hintPointer.hovered && text.length > 0
                ToolTip.text: text

                HoverHandler {
                    id: hintPointer
                }
            }

            Button {
                objectName: "cancelDfm"
                text: "取消"
                implicitHeight: 30
                onClicked: root.close()
            }
            Button {
                objectName: "saveGroup"
                text: "保存规则组"
                implicitHeight: 30
                palette.button: Theme.checkBg
                palette.buttonText: Theme.textOnAccent
                onClicked: {
                    if (root.ruleEditor)
                        root.ruleEditor.save();
                }
            }
        }
    }

    FileDialog {
        id: importDialog
        title: "导入规则组"
        fileMode: FileDialog.OpenFile
        nameFilters: ["JSON (*.json)", "所有文件 (*)"]
        onAccepted: {
            if (root.ruleEditor)
                root.ruleEditor.importFromUrl(selectedFile);
        }
    }

    FileDialog {
        id: exportDialog
        title: "导出规则组"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["JSON (*.json)"]
        onAccepted: {
            if (root.ruleEditor)
                root.ruleEditor.exportToUrl(selectedFile);
        }
    }

    Dialog {
        id: confirmDialog
        title: "确认绑定"
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Yes | Dialog.No
        background: Rectangle {
            color: Theme.panelBg
            border.color: Theme.controlBorder
            radius: Theme.radiusLarge
        }
        onAccepted: {
            if (root.ruleEditor)
                root.ruleEditor.confirmSave();
        }
        contentItem: Text {
            width: 420
            text: "已核对导入规则的 Step 和图层绑定，确认保存？"
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }
    }

    Dialog {
        id: errorDialog
        property string message
        title: "规则校验"
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok
        background: Rectangle {
            color: Theme.panelBg
            border.color: Theme.controlBorder
            radius: Theme.radiusLarge
        }
        contentItem: Text {
            width: 440
            text: errorDialog.message
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }
    }
}
