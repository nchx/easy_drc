#include "qml_types.hpp"

#include "board_geometry.hpp"
#include "board3d/board_model_presentation.hpp"
#include "canvas.hpp"
#include "dfm/results_model.hpp"
#include "dfm/rule_editor.hpp"
#include "session/layer_list_model.hpp"
#include "session/project_session.hpp"
#include "session/project_workspace.hpp"
#include "session/workspace_tree_model.hpp"

#include <QQmlEngine>
#include <QUrl>

namespace easydrc::app {

void registerQmlTypes() {
    qmlRegisterType<easydrc::view::Canvas>("EasyDRC", 1, 0, "BoardLayer");
    qmlRegisterUncreatableType<easydrc::view::BoardGeometry>(
        "EasyDRC", 1, 0, "Board3DGeometry",
        QStringLiteral("Read the geometry from Board3DModelPresentation.geometry"));
    qmlRegisterUncreatableType<Board3DModelPresentation>(
        "EasyDRC", 1, 0, "Board3DModelPresentation",
        QStringLiteral("Read a model presentation from ProjectSession"));
    qmlRegisterUncreatableType<ProjectSession>(
        "EasyDRC", 1, 0, "ProjectSession", QStringLiteral("ProjectSession is created by the application"));
    qmlRegisterUncreatableType<ProjectWorkspace>(
        "EasyDRC", 1, 0, "ProjectWorkspace", QStringLiteral("ProjectWorkspace is created by the application"));
    qmlRegisterUncreatableType<LayerListModel>(
        "EasyDRC", 1, 0, "LayerListModel", QStringLiteral("Read the model from ProjectSession.layers"));
    qmlRegisterUncreatableType<WorkspaceTreeModel>(
        "EasyDRC", 1, 0, "WorkspaceTreeModel",
        QStringLiteral("Read the model from ProjectWorkspace.projectsTree"));
    qmlRegisterUncreatableType<DfmResultsModel>(
        "EasyDRC", 1, 0, "DfmResultsModel", QStringLiteral("Read the model from ProjectSession.results"));
    qmlRegisterUncreatableType<DfmRuleEditorModel>(
        "EasyDRC", 1, 0, "DfmRuleEditorModel", QStringLiteral("Read the model from ProjectSession.ruleEditor"));
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/app/qml/Theme.qml")), "EasyDRC", 1, 0, "Theme");
}

} // namespace easydrc::app
