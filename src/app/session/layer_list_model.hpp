// ============================================================================
// app/session/layer_list_model.hpp — 图层面板的行模型
//
// 只承载“图层清单 + 显隐 + 活动层”这类视图状态；图层定义与几何仍来自
// db::PcbDocument 的只读快照。Session 负责把文档换算成模型，面板 QML
// 因此可以保持纯展示、可复用。
// ============================================================================
#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QHash>
#include <QString>
#include <QVector>

namespace easydrc::app {

struct LayerEntry {
    QString name;         // 源图层名
    QString type;         // ODB++ 矩阵类型（SIGNAL/DRILL/...）
    QColor color;         // 图层色标
    int featureCount = 0; // 当前 Step 中该层的可见对象数
    bool visible = true;
};

class LayerListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        TypeRole,
        ColorRole,
        VisibleRole,
        ActiveRole,
        CountRole
    };
    Q_ENUM(Roles)

    explicit LayerListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void reset(QVector<LayerEntry> entries, const QString& active);
    void setVisible(int row, bool visible);
    void setAllVisible(bool visible);
    void invertVisibility();
    void setActive(const QString& name);

    int rowOf(const QString& name) const;
    QString nameAt(int row) const;
    QString activeName() const { return active_; }
    bool visibleAt(int row) const;

Q_SIGNALS:
    // 一次勾选变化；Session 用它维护 activeLayerVisible。
    void visibilityChanged(const QString& name, bool visible);

private:
    QVector<LayerEntry> entries_;
    QString active_;
};

} // namespace easydrc::app
