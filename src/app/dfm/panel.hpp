#pragma once
#include "session/project_session.hpp"
#include <QDockWidget>
class QComboBox;
class QTableView;
class QLabel;
class QPushButton;
namespace easydrc::app {
void manage(QWidget *, ProjectSession *);
class DetailModel;
class Results : public QDockWidget {
  public:
    Results(QWidget *);
    void bind(ProjectSession *);

  private:
    void showRecord(int);
    void refresh();
    void locate(int);
    QPointer<ProjectSession> session;
    QComboBox *history;
    QComboBox *scope;
    QComboBox *filter;
    QLabel *summary;
    QLabel *count;
    QPushButton *minimum;
    QPushButton *save;
    QTableView *findings;
    DetailModel *model;
    std::shared_ptr<const dfm::Record> record;
    std::vector<std::pair<const dfm::RuleResult *, const dfm::LayerResult *>> rows;
    QString overview;
};
} // namespace easydrc::app
