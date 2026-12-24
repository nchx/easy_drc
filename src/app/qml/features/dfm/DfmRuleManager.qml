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

    component RuleComboBox: AppComboBox {
        font.pixelSize: Theme.fontBody
    }

    component RuleButton: Button {
        id: button
        property bool primary: false
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
        horizontalPadding: 12
        verticalPadding: 3
        implicitWidth: implicitContentWidth + leftPadding + rightPadding
        opacity: enabled ? 1 : 0.45
        contentItem: Text {
            text: button.text
            font: button.font
            color: button.primary ? Theme.windowBg : Theme.textPrimary
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: Theme.radius
            color: button.primary ? Theme.accent : (button.down ? Theme.selectedBg : button.hovered ? Theme.hoverBg : Theme.chromeBg)
            opacity: button.primary && button.down ? 0.75 : 1
            border.color: button.visualFocus || button.hovered ? Theme.accent : Theme.controlBorder
        }
    }

    component RuleCheckBox: CheckBox {
        id: check
        property color labelColor: Theme.textPrimary
        implicitHeight: 28
        implicitWidth: leftPadding + (text ? implicitContentWidth : implicitIndicatorWidth) + rightPadding
        horizontalPadding: 8
        verticalPadding: 0
        spacing: 7
        hoverEnabled: true
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
        indicator: Rectangle {
            implicitWidth: 14
            implicitHeight: 14
            x: check.text ? check.leftPadding : Math.round((check.width - width) / 2)
            y: Math.round((check.height - height) / 2)
            radius: 3
            color: check.checkState === Qt.Unchecked ? Theme.windowBg : Theme.accent
            border.color: check.hovered || check.checkState !== Qt.Unchecked ? Theme.accent : Theme.textMuted
            Rectangle {
                anchors.centerIn: parent
                width: 8
                height: 2
                color: Theme.windowBg
                visible: check.checkState === Qt.PartiallyChecked
            }
            Text {
                anchors.centerIn: parent
                text: "✓"
                font.family: "Segoe UI Symbol"
                font.pixelSize: Theme.fontBody
                font.bold: true
                color: Theme.windowBg
                visible: check.checkState === Qt.Checked
            }
        }
        contentItem: Text {
            leftPadding: check.text ? check.indicator.width + check.spacing : 0
            text: check.text
            font: check.font
            color: check.labelColor
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: Theme.radius
            color: check.hovered ? Theme.hoverBg : "transparent"
            border.color: check.visualFocus ? Theme.accent : "transparent"
        }
    }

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
                font.pixelSize: Theme.fontHeading
                font.bold: true
                verticalAlignment: Text.AlignVCenter
            }

            Text {
                objectName: "dfmRuleDisplayUnit"
                text: root.ruleEditor ? "单位 · " + root.ruleEditor.unitName : "单位 · mm"
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontCaption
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

                RuleButton {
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

                RuleButton {
                    objectName: "duplicateGroup"
                    text: "复制为新组"
                    implicitHeight: 28
                    onClicked: {
                        if (root.ruleEditor)
                            root.ruleEditor.duplicateGroup();
                    }
                }

                RuleButton {
                    objectName: "importGroup"
                    text: "导入…"
                    implicitHeight: 28
                    onClicked: importDialog.open()
                }

                RuleButton {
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
                            font.pixelSize: Theme.fontCaption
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
                                    font.pixelSize: Theme.fontCaption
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

                                RuleCheckBox {
                                    id: ruleCheck
                                    objectName: "ruleCheck_" + index
                                    width: 32
                                    height: parent.height
                                    Accessible.name: model.name
                                    tristate: true
                                    checkState: model.checkState
                                    // Partial is a summary of scopes, never a user-selected state.
                                    nextCheckState: function() {
                                        return checkState === Qt.Checked ? Qt.Unchecked : Qt.Checked;
                                    }
                                    onClicked: {
                                        if (root.ruleEditor)
                                            root.ruleEditor.setRuleEnabled(model.ruleIndex, checkState === Qt.Checked);
                                    }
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
                                    font.pixelSize: Theme.fontCaption
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                }

                                MouseArea {
                                    id: rulePointer
                                    anchors.fill: parent
                                    anchors.leftMargin: ruleCheck.width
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
                        implicitHeight: 126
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
                                font.pixelSize: Theme.fontCaption
                                font.bold: true
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "编号与版本"
                                    color: Theme.textMuted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontCaption
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.versionText : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontCaption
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
                                    font.pixelSize: Theme.fontCaption
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.objectLabel : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontCaption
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
                                    font.pixelSize: Theme.fontCaption
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.measurementLabel : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontCaption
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
                                    font.pixelSize: Theme.fontCaption
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: root.ruleEditor ? root.ruleEditor.methodLabel : ""
                                    color: Theme.textSecondary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontCaption
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }
                }

                ScrollView {
                    id: editorScroll
                    padding: 12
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
                        spacing: 10

                        RowLayout {
                            Layout.fillWidth: true
                            Text {
                                Layout.fillWidth: true
                                text: root.ruleEditor ? root.ruleEditor.title : ""
                                color: Theme.textPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontHeading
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
                                    font.pixelSize: Theme.fontCaption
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

                            RuleComboBox {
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

                            RuleCheckBox {
                                objectName: "scopeEnabled"
                                text: "启用"
                                checked: root.ruleEditor ? root.ruleEditor.scopeEnabled : false
                                visible: root.ruleEditor && root.ruleEditor.scopes.length > 1
                                onToggled: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setScopeEnabled(checked);
                                }
                            }

                            RuleButton {
                                objectName: "addScope"
                                text: "新增范围"
                                implicitHeight: 28
                                onClicked: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.addScope();
                                }
                            }

                            RuleButton {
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
                            RuleComboBox {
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
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideRight
                            }
                            RuleButton {
                                objectName: "selectAllLayers"
                                text: "全选"
                                implicitHeight: 28
                                enabled: root.ruleEditor ? root.ruleEditor.hasLayers : false
                                onClicked: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.selectAllLayers();
                                }
                            }
                            RuleButton {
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
                            Layout.preferredHeight: Math.max(1, Math.min(4, layerList.rows)) * layerList.cellHeight + 8
                            visible: root.ruleEditor && root.ruleEditor.hasLayers
                            color: Theme.windowBg
                            border.color: Theme.controlBorder
                            radius: Theme.radius

                            GridView {
                                id: layerList
                                anchors.fill: parent
                                anchors.margins: 4
                                clip: true
                                model: root.ruleEditor ? root.ruleEditor.layers : null
                                boundsBehavior: Flickable.StopAtBounds
                                readonly property int columns: Math.max(1, Math.min(count, 5, Math.floor((width - 8) / 124)))
                                readonly property int rows: Math.ceil(count / columns)
                                cellWidth: Math.max(5, Math.floor((width - (rows > 4 ? 8 : 0)) / columns))
                                cellHeight: 32

                                delegate: RuleCheckBox {
                                    objectName: "layerCheck_" + index
                                    width: GridView.view.cellWidth - 4
                                    height: GridView.view.cellHeight - 2
                                    text: model.name
                                    checked: model.selected
                                    labelColor: model.missing ? Theme.danger : (checked ? Theme.textPrimary : Theme.textSecondary)
                                    background: Rectangle {
                                        radius: Theme.radius
                                        color: parent.hovered ? Theme.hoverBg : (parent.checked ? Theme.selectedBg : Theme.panelBg)
                                        border.color: parent.visualFocus || parent.hovered ? Theme.accent : Theme.panelLine
                                    }
                                    ToolTip.visible: hovered && contentItem.truncated
                                    ToolTip.text: text
                                    onToggled: {
                                        if (root.ruleEditor)
                                            root.ruleEditor.setLayerChecked(index, checked);
                                    }
                                }

                                ScrollBar.vertical: ScrollBar {
                                    id: layerScrollBar
                                    width: 8
                                    policy: layerList.rows > 4 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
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
                            RuleComboBox {
                                objectName: "targetMask"
                                Layout.fillWidth: true
                                model: root.ruleEditor ? root.ruleEditor.maskLayers : []
                                currentIndex: root.ruleEditor ? root.ruleEditor.maskIndex : -1
                                onActivated: root.ruleEditor.selectMask(currentIndex)
                            }
                        }

                        RuleCheckBox {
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
                                font.family: Theme.numberFont
                                font.pixelSize: Theme.fontBody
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
                                font.pixelSize: Theme.fontCaption
                            }
                            RuleButton {
                                text: "恢复默认阈值"
                                implicitHeight: 28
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
                                    font.pixelSize: Theme.fontCaption
                                }
                                TextField {
                                    objectName: "redLimit"
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    text: root.ruleEditor ? root.ruleEditor.red : ""
                                    horizontalAlignment: TextInput.AlignRight
                                    color: Theme.textPrimary
                                    font.family: Theme.numberFont
                                    font.pixelSize: Theme.fontBody
                                    background: Rectangle {
                                        color: Theme.fieldBg
                                        border.color: parent.activeFocus ? Theme.accent : Theme.controlBorder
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
                                    font.pixelSize: Theme.fontCaption
                                    elide: Text.ElideRight
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "黄 · 警告"
                                    color: Theme.dfmYellow
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontCaption
                                }
                                TextField {
                                    objectName: "yellowLimit"
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    text: root.ruleEditor ? root.ruleEditor.yellow : ""
                                    horizontalAlignment: TextInput.AlignRight
                                    color: Theme.textPrimary
                                    font.family: Theme.numberFont
                                    font.pixelSize: Theme.fontBody
                                    background: Rectangle {
                                        color: Theme.fieldBg
                                        border.color: parent.activeFocus ? Theme.accent : Theme.controlBorder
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
                                    font.pixelSize: Theme.fontCaption
                                    elide: Text.ElideRight
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "绿 · 提示"
                                    color: Theme.dfmGreen
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.fontCaption
                                }
                                TextField {
                                    objectName: "greenLimit"
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    text: root.ruleEditor ? root.ruleEditor.green : ""
                                    horizontalAlignment: TextInput.AlignRight
                                    color: Theme.textPrimary
                                    font.family: Theme.numberFont
                                    font.pixelSize: Theme.fontBody
                                    background: Rectangle {
                                        color: Theme.fieldBg
                                        border.color: parent.activeFocus ? Theme.accent : Theme.controlBorder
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
                                    font.pixelSize: Theme.fontCaption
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
                            RuleComboBox {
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
                                font.family: Theme.numberFont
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
                            spacing: 12

                            RuleCheckBox {
                                objectName: "required"
                                text: "必检"
                                checked: root.ruleEditor ? root.ruleEditor.required : false
                                onToggled: {
                                    if (root.ruleEditor)
                                        root.ruleEditor.setRequired(checked);
                                }
                            }
                            RuleCheckBox {
                                objectName: "allowEmpty"
                                text: "允许无适用对象"
                                checked: root.ruleEditor ? root.ruleEditor.allowEmpty : false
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
                            font.pixelSize: Theme.fontCaption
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
                font.pixelSize: Theme.fontCaption
                elide: Text.ElideRight
                ToolTip.visible: hintPointer.hovered && text.length > 0
                ToolTip.text: text

                HoverHandler {
                    id: hintPointer
                }
            }

            RuleButton {
                objectName: "cancelDfm"
                text: "取消"
                implicitHeight: 30
                onClicked: root.close()
            }
            RuleButton {
                objectName: "saveGroup"
                text: "保存规则组"
                implicitHeight: 30
                primary: true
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
