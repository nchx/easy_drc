import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EasyDRC 1.0
import "../../components"

ColumnLayout {
    id: panel
    required property ProjectSession session
    signal focusCanvas()
    property var fields: ({})
    property var keys: []
    property string error: ""
    property bool updating: false
    property bool endpoints: false
    readonly property string kind: fields.kind || ""
    readonly property var labels: ({
        x: kind === "line" ? "起点 X" : kind === "rect" ? "角点 X" : "中心 X",
        y: kind === "line" ? "起点 Y" : kind === "rect" ? "角点 Y" : "中心 Y",
        x1: "起点 X", y1: "起点 Y",
        x2: kind === "rect" ? "对角 X" : "终点 X", y2: kind === "rect" ? "对角 Y" : "终点 Y",
        radius: "半径", start: "起始角 °", sweep: "扫角 °", rotation: "旋转 °",
        width: kind === "circle" ? "直径" : kind === "pad" ? "宽度" : "线宽", height: "高度",
        dx: "X 偏移", dy: "Y 偏移", scale: "缩放比例"})
    spacing: 4
    function format(key, value) {
        if (value === "" || value === undefined) return "";
        if (["start", "sweep", "scale", "rotation"].includes(key))
            return String(Number(Number(value).toPrecision(13)));
        return session.camLengthText(value);
    }
    function refresh() {
        if (updating) return;
        updating = true;
        preview.stop();
        if (session) session.previewCamFields({});
        error = "";
        fields = session && session.hasPickedObject ? session.camSelection() : {};
        const next = !kind ? [] : Object.keys(labels).filter(k => fields[k] !== undefined &&
            (kind !== "arc" || !(endpoints ? ["radius", "start", "sweep"] : ["x1", "y1", "x2", "y2"]).includes(k)));
        // Keep existing editors alive when tabbing between fields after a commit.
        if (keys.join() !== next.join()) keys = next;
        for (let i = 0; i < inputs.count; ++i) inputs.itemAt(i).sync();
        updating = false;
    }
    function edits(polarity) {
        if (updating || !kind) return null;
        const values = Object.assign({}, fields);
        let changed = false;
        for (let i = 0; i < inputs.count; ++i) {
            const field = inputs.itemAt(i);
            if (field.text !== field.initial) {
                values[keys[i]] = field.text;
                changed = true;
            }
        }
        if (polarity !== undefined && fields.negative !== polarity) {
            values.negative = polarity;
            changed = true;
        }
        return changed ? values : null;
    }
    function submit(polarity) {
        const values = edits(polarity);
        if (!values) return;
        preview.stop();
        updating = true;
        error = session.applyCamFields(values);
        updating = false;
        if (error) session.previewCamFields({});
        else refresh();
    }
    function tabTo(event, next) {
        if (next < 0 || next >= inputs.count) {
            event.accepted = false;
            return;
        }
        // Committing refreshes the inspector's ListView. Set focus after its model changes.
        submit();
        const row = inputs.itemAt(next);
        if (row) row.focusInput();
        event.accepted = true;
    }
    Timer {
        id: preview
        interval: 90
        onTriggered: if (panel.visible && panel.session) panel.session.previewCamFields(panel.edits() || {});
    }
    Component.onCompleted: refresh()
    onSessionChanged: refresh()
    Connections {
        target: panel.session
        function onObjectPropertiesChanged() { panel.refresh(); }
    }
    component Caption: Label {
        color: Theme.textSecondary
        font.pixelSize: Theme.fontCaption
        font.family: Theme.fontFamily
    }
    Caption {
        visible: panel.session && panel.session.hasPickedObject
        Layout.fillWidth: true
        Layout.topMargin: 6
        color: panel.kind ? Theme.accent : Theme.textSecondary
        text: panel.fields.error || ((panel.kind === "batch" ? "批量修改" : panel.fields.layer || "")
              + "    ·    " + panel.session.unit)
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }
    RowLayout {
        visible: panel.kind === "arc"
        ToolbarButton {
            text: "半径与角度"
            checked: !panel.endpoints
            onClicked: { panel.endpoints = false; panel.refresh(); }
        }
        ToolbarButton {
            text: "端点坐标"
            checked: panel.endpoints
            onClicked: { panel.endpoints = true; panel.refresh(); }
        }
    }
    GridLayout {
        visible: !!panel.kind
        Layout.fillWidth: true
        columns: 1
        rowSpacing: 3
        Repeater {
            id: inputs
            model: panel.keys
            delegate: RowLayout {
                required property int index
                required property string modelData
                property string initial: ""
                readonly property alias text: field.text
                function focusInput() { field.forceActiveFocus(Qt.TabFocusReason); field.selectAll(); }
                function sync() {
                    initial = panel.format(modelData, panel.fields[modelData]);
                    if (field.text !== initial) field.text = initial;
                    if (!field.activeFocus) field.cursorPosition = 0;
                }
                Component.onCompleted: sync()
                Layout.fillWidth: true
                Caption { Layout.preferredWidth: 58; text: panel.labels[modelData] }
                TextField {
                    id: field
                    objectName: "camField_" + modelData
                    Layout.fillWidth: true
                    Layout.minimumWidth: 60
                    Layout.preferredHeight: 26
                    selectByMouse: true
                    autoScroll: activeFocus
                    placeholderText: panel.kind === "batch" && modelData === "width" ? "保留原值" : ""
                    font.family: Theme.numberFont
                    font.pixelSize: Theme.fontBody
                    color: Theme.textPrimary
                    background: Rectangle {
                        radius: 3
                        color: Theme.fieldBg
                        border.color: field.activeFocus ? Theme.accent : Theme.controlBorder
                    }
                    onTextEdited: { panel.error = ""; preview.restart(); }
                    onEditingFinished: panel.submit()
                    onAccepted: {
                        panel.submit();
                        if (!panel.error) panel.focusCanvas();
                    }
                    Keys.onTabPressed: event => panel.tabTo(event, index + 1)
                    Keys.onBacktabPressed: event => panel.tabTo(event, index - 1)
                    Keys.onEscapePressed: panel.refresh()
                }
            }
        }
    }
    RowLayout {
        visible: !!panel.kind
        Layout.fillWidth: true
        Caption { text: "极性"; Layout.preferredWidth: 58 }
        Repeater {
            model: ["正", "负"]
            ToolbarButton {
                required property int index
                required property string modelData
                text: modelData
                objectName: index ? "camNegative" : "camPositive"
                checked: panel.fields.negative === (index === 1)
                onClicked: {
                    panel.submit(index === 1);
                    if (!panel.error) panel.focusCanvas();
                }
            }
        }
        Caption { visible: panel.kind === "batch" && panel.fields.negative === undefined; text: "混合" }
    }
    Caption {
        visible: !!panel.kind && !panel.error
        text: "回车或切换输入框生效，Esc 取消输入"
        Layout.fillWidth: true
        wrapMode: Text.Wrap
    }
    Caption {
        Layout.fillWidth: true
        visible: !!panel.error
        text: panel.error
        color: Theme.dfmRed
        wrapMode: Text.Wrap
    }
}
