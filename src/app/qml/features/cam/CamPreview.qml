import QtQuick
import EasyDRC 1.0

Canvas {
    id: preview
    required property Item host
    readonly property var editor: host.cam
    readonly property var inputs: !editor ? [] : [host.cameraState, editor.first, editor.via, editor.cursor,
        editor.segments, editor.arcSegment, editor.tool, editor.tracking, editor.negative, editor.strokeMm,
        editor.diameterMm, editor.padWidthMm, editor.padHeightMm, editor.rotationDeg, editor.clockwise, editor.snapped]
    onInputsChanged: requestPaint()
    onPaint: {
        const ctx = getContext("2d");
        ctx.clearRect(0, 0, width, height);
        if (!editor || !editor.drawing || !editor.tracking) return;
        const zoom = host.board.zoom;
        const mirror = host.board.mirrored;
        const p = host.screenAt(editor.cursor);
        ctx.strokeStyle = editor.negative ? Theme.dfmRed : Theme.accent;
        ctx.fillStyle = ctx.strokeStyle;
        ctx.lineWidth = 1.5;
        if (editor.snapped) ctx.strokeRect(p.x - 4, p.y - 4, 8, 8);
        ctx.beginPath();
        if (editor.transformTool && !editor.translating) {
            if (editor.tool === "mirrorX") { ctx.moveTo(0, p.y); ctx.lineTo(width, p.y); }
            if (editor.tool === "mirrorY") { ctx.moveTo(p.x, 0); ctx.lineTo(p.x, height); }
            ctx.stroke();
            return;
        }
        if (editor.pad) {
            if (editor.tool === "circle") ctx.arc(p.x, p.y, editor.diameterMm * zoom / 2, 0, 2 * Math.PI);
            else {
                ctx.save();
                ctx.translate(p.x, p.y);
                ctx.rotate((mirror ? 1 : -1) * editor.rotationDeg * Math.PI / 180);
                const w = editor.padWidthMm * zoom, h = editor.padHeightMm * zoom;
                ctx.strokeRect(-w/2, -h/2, w, h);
                ctx.restore();
            }
            ctx.stroke();
            return;
        }
        if (!editor.first) return;
        const start = host.screenAt(editor.first);
        ctx.fillRect(start.x - 3, start.y - 3, 6, 6);
        if (editor.tool === "rect") {
            ctx.strokeRect(start.x, start.y, p.x - start.x, p.y - start.y);
            return;
        }
        if (editor.stroke) ctx.lineWidth = Math.max(1.5, editor.strokeMm * zoom);
        ctx.moveTo(start.x, start.y);
        let last = editor.first;
        function segment(end, via) {
            const centered = editor.tool === "centerArc";
            const arc = !via ? null : centered ? preview.host.session.camCenterArc(last, via, end, editor.clockwise)
                                                 : preview.host.session.camArc(last, via, end);
            if (arc && !arc.error) {
                const center = preview.host.screenAt(arc.center);
                const angle = mirror ? Math.PI + arc.start : -arc.start;
                const sweep = mirror ? arc.sweep : -arc.sweep;
                if (centered) { const a = preview.host.screenAt(via); ctx.moveTo(a.x, a.y); }
                ctx.arc(center.x, center.y, arc.radius * zoom, angle, angle + sweep, sweep < 0);
            } else {
                const b = preview.host.screenAt(end);
                ctx.lineTo(b.x, b.y);
            }
            last = end;
        }
        for (const part of editor.segments) segment(part.end, part.via);
        segment(editor.cursor, editor.via);
        ctx.stroke();
        if (editor.via) {
            const v = host.screenAt(editor.via);
            ctx.fillRect(v.x - 3, v.y - 3, 6, 6);
        }
    }
}
