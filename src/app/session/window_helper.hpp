// ============================================================================
// app/session/window_helper.hpp — 无边框窗口的原生拖拽/缩放桥
//
// QML 的 Window 只负责布局；标题栏拖动与 8 向缩放交给平台窗口系统，
// 这样 Windows 的贴边、最大化、多屏 DPI 行为都与原生窗口一致。
// ============================================================================
#pragma once

#include <QObject>

namespace easydrc::app {

class WindowHelper : public QObject {
    Q_OBJECT
public:
    explicit WindowHelper(QObject* parent = nullptr);
    Q_INVOKABLE void startMove(QObject* window);
    Q_INVOKABLE void startResize(QObject* window, int edges);
};

} // namespace easydrc::app
