import QtQuick
import QtQuick.Controls
import EasyDRC 1.0
import "../../components"

// One command bar for the active document. Points in the draft are world mm.
Rectangle {
    id: editor
    objectName: "camToolbar"
    required property ProjectSession session
    signal focusCanvas()
    signal propertiesRequested()
    property int angleStep: 0
    property int snapMask: 3
    property int snapped: 0
    property real gridMm: 0.1
    property bool clockwise: false
    property real rotateBy: 90
    readonly property bool transformTool: ["move", "copy", "rotate", "mirrorX", "mirrorY"].includes(tool)
    readonly property bool translating: tool === "move" || tool === "copy"
    readonly property bool stroke: tool === "line" || tool === "arc" || tool === "centerArc"
    readonly property bool editable: session && session.hasPickedObject && !!session.camSelection().kind
    property string tool: "select"
    property string message: ""
    property bool negative: false
    property bool arcMode: false
    property real strokeMm: 0.2
    property real diameterMm: 1
    property real padWidthMm: 1
    property real padHeightMm: 0.6
    property real rotationDeg: 0
    property var first: null
    property var via: null
    property var segments: []
    property point cursor
    property bool tracking: false
    readonly property var tail: segments.length ? segments[segments.length - 1].end : first
    readonly property bool drawing: tool !== "browse" && tool !== "select"
    readonly property bool arcSegment: tool === "arc" || (tool === "contour" && arcMode)
    readonly property bool pad: tool === "circle" || tool === "pad"
    readonly property real unitFactor: session && session.unit ? session.canvasLengthToDisplay(1) : 1
    readonly property string hint: {
        if (message) return message;
        if (tool === "browse") return "浏览 · 单击查看，左键平移";
        if (tool === "select") return "选择 · 框选或 Ctrl / Shift 点选，M 移动，Delete 删除";
        if (tool === "move") return first ? "松开左键落位 · Esc 或右键取消" : "按住左键拖动选中图形 · Esc 或右键退出";
        if (tool === "copy") return first ? "指定目标点 · 右键取消" : "点选基准点";
        if (tool === "rotate") return "点选旋转中心 · 正角度逆时针";
        if (tool === "mirrorX" || tool === "mirrorY") return "点击确定镜像轴经过的位置";
        if (tool === "centerArc") return !first ? "取圆心" : !via ? "取起点" : "取终点方向 · 与起点同向绘制整圆";
        if (pad) return "点选中心放置焊盘 · 右键结束";
        if (tool === "rect") return first ? "点选对角点" : "点选矩形角点";
        let next = !first ? "取起点" : arcSegment && !via ? "取弧上点" : "取终点";
        return next + (tool === "contour" ? " · A 切换线/弧，退格回退，Enter 闭合" : " · 右键结束连续绘制");
    }
    readonly property string coordinates: {
        if (!tracking) return "";
        const digits = session.camLengthDecimals;
        const delta = first ? "    ΔX " + ((cursor.x - first.x) * unitFactor).toFixed(digits)
                             + "  ΔY " + ((cursor.y - first.y) * unitFactor).toFixed(digits) : "";
        return (snapped ? ["", "端点", "圆心", "", "网格"][snapped] + "  " : "") + "X " + (cursor.x * unitFactor).toFixed(digits) + "    Y " + (cursor.y * unitFactor).toFixed(digits)
               + delta + " " + session.unit;
    }
    implicitHeight: commands.height + settings.height + 20
    color: Theme.panelBandBg
    function resetDraft() {
        first = null;
        snapped = 0;
        via = null;
        segments = [];
        message = "";
    }
    function choose(kind) {
        resetDraft();
        tool = kind;
        arcMode = false;
        focusCanvas();
        if (drawing && !transformTool) session.clearPicked();
    }
    function cancel() {
        if (drawing) choose("select");
        else { message = ""; session.clearPicked(); }
    }
    function switchSegment() {
        arcMode = !arcMode;
        via = null;
        message = "";
        focusCanvas();
    }
    function back() {
        message = "";
        if (via) via = null;
        else if (segments.length) segments = segments.slice(0, -1);
        else first = null;
    }
    function action(name) {
        focusCanvas();
        resetDraft();
        if (name === "undo" && !session.canUndo || name === "redo" && !session.canRedo) return;
        message = session.camEdit(name, name === "delete" ? session.camSelection() : {});
    }
    function add(data) {
        data.negative = negative;
        message = session.camEdit("add", data);
        return !message;
    }
    function closeContour() {
        if (!first || tool !== "contour") return;
        let parts = segments;
        if (via) parts = parts.concat([{via: via, end: first}]);
        if (add({kind: "contour", first: first, segments: parts})) resetDraft();
    }
    function track(raw, zoom) {
        tracking = true;
        if (!drawing) {
            cursor = session.camPoint(raw);
            snapped = 0;
            return;
        }
        const constrained = tail && (tool === "line" || (tool === "contour" && !arcMode));
        const result = session.camSnap(raw, zoom, snapMask, gridMm, tail || Qt.point(0, 0), constrained ? angleStep : 0);
        cursor = result.point;
        snapped = result.kind;
    }
    function beginMove() {
        message = "";
        first = Qt.point(cursor.x, cursor.y);
    }
    function finishMove() {
        const base = first;
        const target = Qt.point(cursor.x, cursor.y);
        resetDraft();
        if (base.x === target.x && base.y === target.y) return;
        message = session.camTransform("move", base, target, 0);
    }
    function place(raw, zoom) {
        if (tool === "move") return;
        track(raw, zoom);
        // Keep a value copy. A reference to the QML point property follows the next mouse move.
        const p = Qt.point(cursor.x, cursor.y);
        if (transformTool) {
            if (tool === "copy" && !first) { first = p; return; }
            message = session.camTransform(tool, first || p, p, rotateBy);
            if (!message) choose("select");
            return;
        }
        message = "";
        if (pad) {
            add({kind: tool, x: p.x * unitFactor, y: p.y * unitFactor, rotation: rotationDeg,
                 width: (tool === "circle" ? diameterMm : padWidthMm) * unitFactor, height: padHeightMm * unitFactor});
            return;
        }
        if (!first) { first = p; return; }
        if (tool === "contour" && Math.hypot(p.x - first.x, p.y - first.y) * zoom < 6) {
            closeContour();
            return;
        }
        if (tool === "centerArc" && via) {
            if (add({kind: tool, first: first, via: via, end: p, clockwise: clockwise, width: strokeMm * unitFactor})) resetDraft();
            return;
        }
        if (tail.x === p.x && tail.y === p.y) { message = "请取不同的点"; return; }
        if ((arcSegment || tool === "centerArc") && !via) { via = p; return; }
        if (tool === "contour") {
            if (via) {
                const arc = session.camArc(tail, via, p);
                if (arc.error) { message = arc.error; return; }
            }
            segments = segments.concat([via ? {via: via, end: p} : {end: p}]);
        } else {
            const data = tool === "arc" ? {kind: "arc3", first: first, via: via, end: p}
                       : {kind: tool, x: first.x * unitFactor, y: first.y * unitFactor,
                          x2: p.x * unitFactor, y2: p.y * unitFactor};
            data.width = strokeMm * unitFactor;
            if (!add(data)) return;
            first = tool === "rect" ? null : p;
        }
        via = null;
    }
    onVisibleChanged: if (!visible) { resetDraft(); tool = "select"; tracking = false; }
    onSessionChanged: { resetDraft(); tool = "select"; tracking = false; negative = false; }
    Connections {
        target: editor.session
        function onStepChanged() { editor.resetDraft(); }
        function onActiveLayerChanged() { editor.resetDraft(); }
        function onRevisionChanged() {
            if (editor.tool === "contour") editor.resetDraft();
        }
        function onPickedChanged() {
            editor.message = "";
            if (editor.tool === "move" && editor.first) editor.resetDraft();
            if (!editor.session.hasPickedObject && editor.transformTool) {
                editor.resetDraft(); editor.tool = "select";
            }
        }
        function onUnitChanged() { editor.message = ""; }
    }
    component Command: ToolbarButton {
        opacity: enabled ? 1 : 0.42
    }
    component Caption: Text {
        height: 30
        verticalAlignment: Text.AlignVCenter
        color: Theme.textSecondary
        font.pixelSize: Theme.fontCaption
        font.family: Theme.fontFamily
    }
    component Parameter: TextField {
        id: preset
        required property string parameter
        readonly property bool degrees: parameter === "rotationDeg" || parameter === "rotateBy"
        readonly property real factor: degrees ? 1 : editor.unitFactor
        readonly property real displayed: editor[parameter] * factor
        readonly property string formatted: degrees || !editor.session ? String(displayed) : editor.session.camLengthText(displayed)
        objectName: "camPreset_" + parameter
        TextMetrics { id: measure; font: preset.font; text: preset.formatted }
        width: Math.max(92, Math.ceil(measure.advanceWidth) + leftPadding + rightPadding + 8)
        height: 30
        autoScroll: activeFocus
        selectByMouse: true
        font.family: Theme.numberFont
        font.pixelSize: Theme.fontBody
        color: Theme.textPrimary
        background: Rectangle { color: Theme.fieldBg; radius: 3; border.color: parent.activeFocus ? Theme.accent : Theme.controlBorder }
        function sync() { text = formatted; cursorPosition = 0; }
        Component.onCompleted: sync()
        onFormattedChanged: sync()
        onEditingFinished: {
            if (text === formatted) return;
            const value = Number(text);
            const next = degrees ? value % 360 : editor.session.camPresetMm(value);
            if (text.trim() && isFinite(next) && (degrees || next > 0)) {
                editor[parameter] = next;
                editor.message = "";
            } else editor.message = "输入无效，已恢复上一次设置";
            sync();
        }
        Keys.onEscapePressed: { sync(); editor.focusCanvas(); }
        onAccepted: editor.focusCanvas()
    }
    Flow {
        id: commands
        x: 10; y: 6
        width: parent.width - 20
        spacing: 5
        Caption { text: "CAM"; color: Theme.accent; font.bold: true; width: 36 }
        Repeater {
            model: ["select", "browse", "line", "arc", "centerArc", "contour", "rect", "circle", "pad"]
            Command {
                required property string modelData
                required property int index
                objectName: "camTool_" + modelData
                text: ["选择", "浏览", "直线", "三点弧", "圆心弧", "轮廓面", "矩形面", "圆焊盘", "矩形焊盘"][index]
                checked: editor.tool === modelData
                onClicked: editor.choose(modelData)
            }
        }
        Rectangle { width: 1; height: 30; color: Theme.controlBorder }
        Repeater {
            model: ["move", "copy", "rotate", "mirrorX", "mirrorY"]
            Command {
                required property string modelData
                required property int index
                objectName: "camTool_" + modelData
                text: ["移动", "复制", "旋转", "水平轴镜像", "垂直轴镜像"][index]
                checked: editor.tool === modelData
                enabled: editor.editable
                onClicked: editor.choose(modelData)
            }
        }
        Command { objectName: "cam_delete"; text: "删除"; enabled: editor.editable; onClicked: editor.action("delete") }
        Command { objectName: "cam_undo"; text: "撤销"; enabled: editor.session.canUndo; onClicked: editor.action("undo") }
        Command { objectName: "cam_redo"; text: "重做"; enabled: editor.session.canRedo; onClicked: editor.action("redo") }
    }
    Flow {
        id: settings
        x: 10; y: commands.y + commands.height + 7
        width: parent.width - 20
        spacing: 6
        Caption { text: "工作层  " + editor.session.activeLayer; width: Math.min(148, implicitWidth + 6); elide: Text.ElideRight }
        Command { visible: editor.drawing && !editor.transformTool; checked: editor.negative; text: checked ? "负极性" : "正极性"; onClicked: { editor.negative = !editor.negative; editor.focusCanvas(); } }
        Command { objectName: "camSegment"; visible: editor.tool === "contour"; text: editor.arcMode ? "弧段 (A)" : "直线段 (A)"; checked: editor.arcMode; onClicked: editor.switchSegment() }
        Command { visible: editor.tool === "contour"; text: "回退"; onClicked: { editor.back(); editor.focusCanvas(); } }
        Command { objectName: "camFinish"; visible: editor.tool === "contour"; text: "闭合"; onClicked: { editor.closeContour(); editor.focusCanvas(); } }
        Caption { visible: editor.pad || editor.stroke; text: editor.pad ? (editor.tool === "pad" ? "宽" : "直径") : "线宽" }
        Parameter { visible: editor.stroke; parameter: "strokeMm" }
        Parameter { visible: editor.tool === "circle"; parameter: "diameterMm" }
        Parameter { visible: editor.tool === "pad"; parameter: "padWidthMm" }
        Caption { text: "高"; visible: editor.tool === "pad" }
        Parameter { visible: editor.tool === "pad"; parameter: "padHeightMm" }
        Caption { text: editor.session.unit; visible: editor.pad || editor.stroke }
        Caption { text: "角度 °"; visible: editor.tool === "pad" }
        Parameter { visible: editor.tool === "pad"; parameter: "rotationDeg" }
        Caption { visible: editor.tool === "rotate"; text: "旋转 °" }
        Parameter { visible: editor.tool === "rotate"; parameter: "rotateBy" }
        Command {
            visible: editor.tool === "centerArc"
            text: editor.clockwise ? "顺时针" : "逆时针"
            onClicked: { editor.clockwise = !editor.clockwise; editor.focusCanvas(); }
        }
        Command {
            visible: editor.tool === "line" || editor.tool === "contour"
            text: editor.angleStep ? editor.angleStep + "°" : "自由角度"
            checked: !!editor.angleStep
            onClicked: {
                editor.angleStep = !editor.angleStep ? 45 : editor.angleStep === 45 ? 90 : 0;
                editor.focusCanvas();
            }
        }
        Caption { visible: editor.drawing; text: "  吸附" }
        Repeater {
            model: [1, 2, 4]
            Command {
                required property int modelData
                required property int index
                visible: editor.drawing
                checked: (editor.snapMask & modelData) !== 0
                text: ["端点", "圆心", "网格"][index]
                onClicked: { editor.snapMask ^= modelData; editor.focusCanvas(); }
            }
        }
        Parameter { visible: editor.drawing && !!(editor.snapMask & 4); parameter: "gridMm" }
        Caption { visible: editor.drawing && !!(editor.snapMask & 4); text: editor.session.unit }
        Command { visible: editor.drawing; text: "结束"; onClicked: editor.choose("select") }
        Caption { visible: !editor.drawing; text: "   已选 " + editor.session.pickedCount + " 项" }
        Command { visible: !editor.drawing; text: "全选参与层"; onClicked: { editor.choose("select"); editor.session.camSelectAll(); } }
        Command { visible: !editor.drawing; text: "属性"; onClicked: editor.propertiesRequested() }
    }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.chromeLine }
}
