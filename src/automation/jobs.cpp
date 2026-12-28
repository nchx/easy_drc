#include "service.hpp"
#include "dfm/files.hpp"
#include <QJsonDocument>
#include <mutex>
#include <thread>

namespace easydrc::ipc {
struct Worker {
    dfm::Job job;
    std::mutex mutex;
    JobState status;
    Report report;
    std::thread thread;
    bool finished = false;

    ~Worker() {
        job.cancel = true;
        if (thread.joinable()) thread.join();
    }

    void execute() {
        try {
            auto record = dfm::execute(job);
            report.set_json(QJsonDocument(app::report(record)).toJson(QJsonDocument::Compact).toStdString());
            std::lock_guard lock(mutex);
            if (record.state == "完成") status.set_done(status.total());
            status.set_state(record.state == "取消" ? "cancelled" :
                             record.state == "失败" ? "failed" :
                             record.state == "阻塞" ? "blocked" : "completed");
            finished = true;
        } catch (const std::exception& ex) {
            std::lock_guard lock(mutex);
            status.set_state("failed");
            status.set_error(ex.what());
            finished = true;
        }
    }
};

void Service::check(const Request& req, Response& out) {
    const auto& q = req.job();
    if (req.has_check() || q.op() == JobRequest::START) {
        if (worker_) {
            std::lock_guard lock(worker_->mutex);
            require(worker_->finished, "BUSY", "A DFM job is running");
        }
        const auto& input = req.has_check() ? req.check() : q.check();
        require(offline_.doc && offline_.doc->session_id() == input.project_id(), "DOCUMENT_CLOSED", "Missing board");
        auto next = std::make_shared<Worker>();
        auto& job = next->job;
        job.doc = offline_.doc;
        job.revision = job.doc->current_revision();
        job.run = ++run_;
        QString notice;
        try {
            job.group = std::make_shared<dfm::Group>(app::decode(QByteArray::fromStdString(input.group_json()), notice));
        } catch (const std::runtime_error& ex) {
            throw Failure{"INVALID_GROUP", ex.what()};
        }
        next->report.set_notice(notice.toStdString());
        if (req.has_check()) {
            next->execute();
            require(next->status.error().empty(), "DFM_FAILED", next->status.error());
            out.mutable_report()->Swap(&next->report);
            return;
        }
        worker_ = std::move(next);
        auto w = worker_.get();
        w->status.set_id(db::DocSessionId::generate().to_string());
        w->status.set_state("running");
        job.progress = [w](dfm::Progress p) {
            std::lock_guard lock(w->mutex);
            w->status.set_stage(p.stage);
            w->status.set_done(p.done);
            w->status.set_total(p.total);
        };
        *out.mutable_job() = w->status;
        // Worker joins before its members are destroyed. Avoid owning itself from the thread.
        try {
            w->thread = std::thread([w] { w->execute(); });
        } catch (...) {
            worker_.reset();
            throw;
        }
        return;
    }
    require(bool(worker_), "JOB_NOT_FOUND", "No current job");
    auto& w = *worker_;
    std::lock_guard lock(w.mutex);
    require(w.status.id() == q.id(), "JOB_NOT_FOUND", "Unknown or expired job");
    if (q.op() == JobRequest::CANCEL && !w.finished) {
        w.job.cancel = true;
        w.status.set_state("cancelling");
    } else if (q.op() == JobRequest::RESULT) {
        require(w.finished, "BUSY", "Job is running");
        require(w.status.error().empty(), "DFM_FAILED", w.status.error());
    } else require(q.op() == JobRequest::STATUS || q.op() == JobRequest::CANCEL, "INVALID_ARGUMENT", "Unknown job action");
    *out.mutable_job() = w.status;
    if (q.op() == JobRequest::RESULT) *out.mutable_job()->mutable_report() = w.report;
}
} // namespace easydrc::ipc
