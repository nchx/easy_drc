// ============================================================================
// src/app/session/project_tree_model.hpp — “工程”树的扁平行模型
//
// 树结构只在这里存在一次；QML 侧用 ListView + 缩进展示，不做递归组件，
// 这样展开/折叠不会重建整棵 QML 对象树，长器件/网络列表也能保持性能。
// ============================================================================
#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QString>
#include <QVector>

namespace easydrc::app {

class ProjectTreeModel : public QAbstractListModel {
    Q_OBJECT
public:
    struct Node {
        QString label;
        QString badge;
        QString kind; // job / group / step / board / item / placeholder
        QString key;
        bool expandable = false;
        bool expanded = false;
        bool selected = false;
        bool muted = false;
        bool dot = false;
        QVector<Node> children;
    };

    enum Roles {
        LabelRole = Qt::UserRole + 1,
        BadgeRole,
        KindRole,
        DepthRole,
        ExpandedRole,
        ExpandableRole,
        SelectedRole,
        MutedRole,
        DotRole,
        KeyRole
    };
    Q_ENUM(Roles)

    explicit ProjectTreeModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setRoots(QVector<Node> roots);
    void setSelected(const QString& key);
    void setBadge(const QString& key, const QString& badge);
    bool updateNode(const QString& key, const QString& label, const QString& badge,
                    bool muted, bool dot);
    bool setExpanded(const QString& key, bool expanded);
    void toggle(int row);

private:
    struct Row {
        Node* node = nullptr;
        int depth = 0;
    };
    Node* find(QVector<Node>& nodes, const QString& key);
    static bool clearSelected(Node& node);
    static void appendVisible(Node& node, int depth, QVector<Row>& rows);
    static int visibleDescendants(const Node& node);

    QVector<Node> roots_;
    QVector<Row> rows_;
    QHash<QString, bool> userExpansion_;
};

} // namespace easydrc::app
