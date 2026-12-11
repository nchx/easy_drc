#include "window_helper.hpp"

#include <QQuickWindow>

namespace easydrc::app {

WindowHelper::WindowHelper(QObject* parent) : QObject(parent) {}

void WindowHelper::startMove(QObject* window) {
    if (auto* quickWindow = qobject_cast<QQuickWindow*>(window))
        quickWindow->startSystemMove();
}

void WindowHelper::startResize(QObject* window, int edges) {
    if (auto* quickWindow = qobject_cast<QQuickWindow*>(window))
        quickWindow->startSystemResize(Qt::Edges(edges));
}

} // namespace easydrc::app
