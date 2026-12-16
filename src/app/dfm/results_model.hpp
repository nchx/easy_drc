#pragma once

#include <QAbstractTableModel>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

#include <memory>

namespace easydrc::app {

class ProjectSession;

// QML-facing results view model. It owns a snapshot of the current record and
// exposes the same history/scope/filter presentation as the old Results dock.
class DfmResultsModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList histories READ histories NOTIFY changed)
    Q_PROPERTY(QVariantList scopes READ scopes NOTIFY changed)
    Q_PROPERTY(QStringList filters READ filters NOTIFY changed)
    Q_PROPERTY(int historyIndex READ historyIndex WRITE setHistoryIndex NOTIFY changed)
    Q_PROPERTY(int scopeIndex READ scopeIndex WRITE setScopeIndex NOTIFY changed)
    Q_PROPERTY(int filterIndex READ filterIndex WRITE setFilterIndex NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(QString summaryTooltip READ summaryTooltip NOTIFY changed)
    Q_PROPERTY(QString countText READ countText NOTIFY changed)
    Q_PROPERTY(QString overview READ overview NOTIFY changed)
    Q_PROPERTY(bool minimumVisible READ minimumVisible NOTIFY changed)
    Q_PROPERTY(bool minimumEnabled READ minimumEnabled NOTIFY changed)
    Q_PROPERTY(QString minimumText READ minimumText NOTIFY changed)
    Q_PROPERTY(QUrl suggestedExportBaseUrl READ suggestedExportBaseUrl NOTIFY changed)
    Q_PROPERTY(int sortColumn READ sortColumn NOTIFY changed)
    Q_PROPERTY(bool sortAscending READ sortAscending NOTIFY changed)
    Q_PROPERTY(QAbstractTableModel* findings READ findings CONSTANT)

public:
    explicit DfmResultsModel(ProjectSession* session, QObject* parent = nullptr);
    ~DfmResultsModel() override;

    QStringList histories() const;
    QVariantList scopes() const;
    QStringList filters() const;
    int historyIndex() const;
    int scopeIndex() const;
    int filterIndex() const;
    QString summary() const;
    QString summaryTooltip() const;
    QString countText() const;
    QString overview() const;
    bool minimumVisible() const;
    bool minimumEnabled() const;
    QString minimumText() const;
    QString lastError() const;
    QUrl suggestedExportBaseUrl() const;
    int sortColumn() const;
    bool sortAscending() const;
    QAbstractTableModel* findings() const;

    Q_INVOKABLE void setHistoryIndex(int index);
    Q_INVOKABLE void setScopeIndex(int index);
    Q_INVOKABLE void setFilterIndex(int index);
    void refresh();
    Q_INVOKABLE void locateRow(int row);
    Q_INVOKABLE void locateMinimum();
    Q_INVOKABLE void exportToUrl(const QUrl& url);
    Q_INVOKABLE void sortFindings(int column, bool ascending);

Q_SIGNALS:
    void changed();
    void errorOccurred(const QString& message);

private:
    struct Private;
    std::unique_ptr<Private> d;

    void bindSession();
    void rebuildRecord();
    void rebuildView();
    void rebuildHistory();
    void clearRecord();
};

} // namespace easydrc::app
