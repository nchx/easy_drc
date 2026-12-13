#pragma once
#include "dfm/dfm.hpp"
#include <QJsonObject>
#include <QString>
namespace easydrc::app {
inline QString qs(const std::string &s) {
    return QString::fromStdString(s);
}
QString statusText(dfm::Status);
QString gradeText(dfm::Grade);
QJsonObject encode(const dfm::Group &);
dfm::Group decode(const QByteArray &, QString &notice);
QJsonObject report(const dfm::Record &);
void writeFile(QString, const QByteArray &);
void exportReport(const dfm::Record &, QString path);
} // namespace easydrc::app
