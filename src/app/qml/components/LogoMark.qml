import QtQuick
import EasyDRC 1.0

// EasyDRC 菱形标记：用 Canvas 画线，避免引入位图资源。
Canvas {
    id: mark
    width: 16
    height: 16
    antialiasing: true

    onPaint: {
        const ctx = getContext("2d");
        ctx.reset();
        ctx.strokeStyle = Theme.accent;
        ctx.fillStyle = Theme.accent;
        ctx.lineWidth = 1.3;
        ctx.beginPath();
        ctx.moveTo(width / 2, 1.5);
        ctx.lineTo(width - 1.5, height / 2);
        ctx.lineTo(width / 2, height - 1.5);
        ctx.lineTo(1.5, height / 2);
        ctx.closePath();
        ctx.stroke();
        ctx.beginPath();
        ctx.arc(width / 2, height / 2, 1.6, 0, Math.PI * 2);
        ctx.fill();
    }
}
