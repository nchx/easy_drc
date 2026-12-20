#pragma once
#include "dfm/dfm.hpp"
#include "session/display_unit.hpp"
#include <QJsonObject>
#include <QString>
namespace easydrc::app {
inline QString qs(const std::string &s) {
    return QString::fromStdString(s);
}
QString statusText(dfm::Status);
QString gradeText(dfm::Grade);
QString findingKindText(const dfm::Entry &, const dfm::Finding &);
double findingLimit(const dfm::Entry &, const dfm::Finding &);
bool filteredWidth(const dfm::Entry &);
inline bool hasMinimumPoint(const dfm::LayerResult &layer) {
    return layer.minimum && (!layer.lower || layer.minimum->value <= *layer.lower);
}
QJsonObject encode(const dfm::Group &);
dfm::Group decode(const QByteArray &, QString &notice);
QJsonObject report(const dfm::Record &);
void writeFile(QString, const QByteArray &);
void exportReport(const dfm::Record &, QString path, const DisplayUnit &);
} // namespace easydrc::app
