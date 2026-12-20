#pragma once

#include "dfm/dfm.hpp"

#include <QAbstractListModel>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

#include <memory>
#include <optional>

namespace easydrc::app {

class ProjectSession;

// QML-facing state machine for the DFM rule manager. The model owns an
// editable copy of the active group; the controller only receives a complete,
// validated group.
class DfmRuleEditorModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString groupName READ groupName WRITE setGroupName NOTIFY changed)
    Q_PROPERTY(int currentRule READ currentRule NOTIFY changed)
    Q_PROPERTY(int currentScope READ currentScope NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool error READ error NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString description READ description NOTIFY changed)
    Q_PROPERTY(QString objectLabel READ objectLabel NOTIFY changed)
    Q_PROPERTY(QString measurementLabel READ measurementLabel NOTIFY changed)
    Q_PROPERTY(QString methodLabel READ methodLabel NOTIFY changed)
    Q_PROPERTY(QString versionText READ versionText NOTIFY changed)
    Q_PROPERTY(QString stateText READ stateText NOTIFY changed)
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(bool scopeEnabled READ scopeEnabled WRITE setScopeEnabled NOTIFY changed)
    Q_PROPERTY(bool hasLayers READ hasLayers NOTIFY changed)
    Q_PROPERTY(QString layerCountText READ layerCountText NOTIFY changed)
    Q_PROPERTY(QVariantList ranges READ ranges NOTIFY changed)
    Q_PROPERTY(QString red READ red WRITE setRed NOTIFY changed)
    Q_PROPERTY(QString yellow READ yellow WRITE setYellow NOTIFY changed)
    Q_PROPERTY(QString green READ green WRITE setGreen NOTIFY changed)
    Q_PROPERTY(QString budget READ budget WRITE setBudget NOTIFY changed)
    Q_PROPERTY(int reportIndex READ reportIndex WRITE setReportIndex NOTIFY changed)
    Q_PROPERTY(bool required READ required WRITE setRequired NOTIFY changed)
    Q_PROPERTY(bool allowEmpty READ allowEmpty WRITE setAllowEmpty NOTIFY changed)
    Q_PROPERTY(bool checkNecks READ checkNecks WRITE setCheckNecks NOTIFY changed)
    Q_PROPERTY(bool checkSpikes READ checkSpikes WRITE setCheckSpikes NOTIFY changed)
    Q_PROPERTY(QString failurePercent READ failurePercent WRITE setFailurePercent NOTIFY changed)
    Q_PROPERTY(bool presenceOnly READ presenceOnly NOTIFY changed)
    Q_PROPERTY(bool angleVisible READ angleVisible NOTIFY changed)
    Q_PROPERTY(QString maxAngle READ maxAngle WRITE setMaxAngle NOTIFY changed)
    Q_PROPERTY(bool maskOptionsVisible READ maskOptionsVisible NOTIFY changed)
    Q_PROPERTY(bool padOptionsVisible READ padOptionsVisible NOTIFY changed)
    Q_PROPERTY(bool includeNonSmd READ includeNonSmd WRITE setIncludeNonSmd NOTIFY changed)
    Q_PROPERTY(QStringList maskLayers READ maskLayers NOTIFY changed)
    Q_PROPERTY(int maskIndex READ maskIndex NOTIFY changed)
    Q_PROPERTY(bool widthOptionsVisible READ widthOptionsVisible NOTIFY changed)
    Q_PROPERTY(QString totalLoaded READ totalLoaded NOTIFY changed)
    Q_PROPERTY(QAbstractListModel* catalog READ catalog CONSTANT)
    Q_PROPERTY(QAbstractListModel* layers READ layers CONSTANT)
    Q_PROPERTY(QVariantList scopes READ scopes NOTIFY changed)
    Q_PROPERTY(QVariantList steps READ steps NOTIFY changed)
    Q_PROPERTY(int currentStep READ currentStep NOTIFY changed)
    Q_PROPERTY(bool canRemoveScope READ canRemoveScope NOTIFY changed)
    Q_PROPERTY(QString unitName READ unitName NOTIFY changed)

public:
    explicit DfmRuleEditorModel(ProjectSession* session, QObject* parent = nullptr);
    ~DfmRuleEditorModel() override;

    QString groupName() const;
    int currentRule() const;
    int currentScope() const;
    QString message() const;
    bool error() const;
    QString focusField() const;
    QString title() const;
    QString description() const;
    QString objectLabel() const;
    QString measurementLabel() const;
    QString methodLabel() const;
    QString versionText() const;
    QString stateText() const;
    bool enabled() const;
    bool scopeEnabled() const;
    bool hasLayers() const;
    QString layerCountText() const;
    QVariantList ranges() const;
    QString red() const;
    QString yellow() const;
    QString green() const;
    QString budget() const;
    int reportIndex() const;
    bool required() const;
    bool allowEmpty() const;
    bool checkNecks() const;
    bool checkSpikes() const;
    QString failurePercent() const;
    bool presenceOnly() const;
    bool angleVisible() const;
    QString maxAngle() const;
    bool maskOptionsVisible() const;
    bool padOptionsVisible() const;
    bool includeNonSmd() const;
    QStringList maskLayers() const;
    int maskIndex() const;
    Q_INVOKABLE void setMaxAngle(const QString& value);
    Q_INVOKABLE void setIncludeNonSmd(bool value);
    Q_INVOKABLE void selectMask(int index);
    bool widthOptionsVisible() const;
    QString totalLoaded() const;
    bool importNeedsConfirmation() const;
    QAbstractListModel* catalog() const;
    QAbstractListModel* layers() const;
    QVariantList scopes() const;
    QVariantList steps() const;
    int currentStep() const;
    bool canRemoveScope() const;
    QString unitName() const;

    Q_INVOKABLE void beginEdit();
    Q_INVOKABLE void newGroup();
    Q_INVOKABLE void duplicateGroup();
    Q_INVOKABLE void selectRule(int index);
    Q_INVOKABLE bool selectRuleByName(const QString& nameOrIndex);
    Q_INVOKABLE void setRuleEnabled(int index, bool enabled);
    Q_INVOKABLE void selectScope(int index);
    Q_INVOKABLE void addScope();
    Q_INVOKABLE void removeScope();
    Q_INVOKABLE void selectStep(int index);
    Q_INVOKABLE void setLayerChecked(int index, bool checked);
    Q_INVOKABLE void selectAllLayers();
    Q_INVOKABLE void clearLayers();
    Q_INVOKABLE void setGroupName(const QString& value);
    Q_INVOKABLE void setRed(const QString& value);
    Q_INVOKABLE void setYellow(const QString& value);
    Q_INVOKABLE void setGreen(const QString& value);
    Q_INVOKABLE void setBudget(const QString& value);
    Q_INVOKABLE void setReportIndex(int value);
    Q_INVOKABLE void setRequired(bool value);
    Q_INVOKABLE void setAllowEmpty(bool value);
    Q_INVOKABLE void setScopeEnabled(bool value);
    Q_INVOKABLE void setCheckNecks(bool value);
    Q_INVOKABLE void setCheckSpikes(bool value);
    Q_INVOKABLE void setFailurePercent(const QString& value);
    Q_INVOKABLE void resetBands();
    Q_INVOKABLE void importFromUrl(const QUrl& url);
    Q_INVOKABLE void exportToUrl(const QUrl& url);
    Q_INVOKABLE bool save();
    Q_INVOKABLE bool confirmSave();

Q_SIGNALS:
    void changed();
    void saved();
    void confirmationRequired();
    void errorOccurred(const QString& message);

private:
    struct Private;
    std::unique_ptr<Private> d;

    void loadGroup(const dfm::Group& group);
    void refreshAll();
    void refreshCatalog();
    void refreshLayers();
    void refreshScopes();
    void refreshSteps();
    void setInfo(const QString& text);
    void setError(const QString& text, const QString& focusField = {});
    void clearError();
    void focusScope(int ruleIndex, int scopeIndex);
    std::optional<dfm::Group> collect();
    bool commit(bool confirmed);
    QStringList availableLayers(const dfm::Entry& entry, bool masks = false) const;
    QString scopeText(int index) const;
};

} // namespace easydrc::app
