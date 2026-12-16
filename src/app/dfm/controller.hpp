#pragma once
#include "dfm/dfm.hpp"
#include <QObject>
#include <QTimer>
#include <atomic>
namespace easydrc::app {
class DfmController : public QObject {
    Q_OBJECT
  public:
    explicit DfmController(std::shared_ptr<db::PcbDocument>);
    ~DfmController() override;
    bool busy() const { return bool(job_); }
    void start();
    void cancel();
    bool current(const dfm::Record &) const;
    QString progress() const { return progress_; }
    const auto &history() const { return history_; }
    const auto &groups() const { return groups_; }
    const dfm::Group &group() const { return *groups_[active_]; }
    void select(size_t);
    void save(dfm::Group);
    db::ReadView read() const { return doc_ ? doc_->read() : db::ReadView{}; }
  Q_SIGNALS:
    void changed();
    void progressChanged();
    void finished();

  private:
    std::shared_ptr<db::PcbDocument> doc_;
    std::vector<std::shared_ptr<const dfm::Group>> groups_;
    size_t active_ = 0;
    uint64_t session_ = 0, run_ = 0;
    std::shared_ptr<dfm::Job> job_;
    std::vector<std::shared_ptr<const dfm::Record>> history_;
    QString progress_;
    QTimer timer_;
};
} // namespace easydrc::app
