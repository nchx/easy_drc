#include "controller.hpp"
#include <QThreadPool>
#include <QElapsedTimer>
#include <QUuid>
#include <algorithm>
namespace easydrc::app {
using namespace dfm;
namespace {
Group defaultGroup(const ReadView &view, bool hasDocument) {
    Group group = hasDocument ? defaults(view) : Group{"default", "默认铜间距"};
    if (std::any_of(group.entries.begin(), group.entries.end(), [](const Entry &entry) {
            return entry.id == "R2D-001";
        }))
        return group;
    auto definition = lookup("R2D-001");
    if (!definition)
        return group;
    auto entry = makeEntry(*definition, "width-default");
    if (!group.entries.empty()) {
        entry.step = group.entries.front().step;
        entry.layer = group.entries.front().layer;
        entry.enabled = !entry.layer.empty();
    } else {
        entry.enabled = false;
    }
    group.entries.push_back(std::move(entry));
    return group;
}
} // namespace
DfmController::DfmController(std::shared_ptr<db::PcbDocument> doc) : doc_(std::move(doc)) {
    static std::atomic_uint64_t next{0};
    session_ = ++next;
    groups_.push_back(std::make_shared<Group>(defaultGroup(doc_ ? doc_->read() : ReadView{}, doc_ != nullptr)));
}
DfmController::~DfmController() {
    cancel();
}
void DfmController::cancel() {
    if (job_) {
        job_->cancel = true;
        progress_ = "正在取消…";
    }
}
QString DfmController::title() const {
    auto text = QString::fromStdString(group().name);
    QStringList bindings;
    for (auto &e : group().entries)
        if (e.enabled) {
            auto d = lookup(e.id);
            std::string layer = e.layer;
            if (layer.empty())
                layer = d && d->source == Role::None                                      ? "孔槽"
                        : d && d->coverage == Coverage::Pair && d->source == Role::Copper ? "全部铜层"
                                                                                          : "未绑定";
            bindings << QString::fromStdString(e.step + "/" + layer + (e.target.empty() ? "" : " → " + e.target));
        }
    bindings.removeDuplicates();
    return text + " · " + (bindings.isEmpty() ? QString("请配置") : bindings.join("、"));
}
void DfmController::select(size_t i) {
    if (busy() || i >= groups_.size())
        return;
    active_ = i;
    Q_EMIT changed();
}
void DfmController::save(Group g) {
    if (busy() || g.name.empty())
        return;
    if (g.id == group().id) {
        g.revision = group().revision + 1;
        groups_[active_] = std::make_shared<Group>(std::move(g));
    } else {
        g.id = QUuid::createUuid().toString().toStdString();
        g.revision = 1;
        active_ = groups_.size();
        groups_.push_back(std::make_shared<Group>(std::move(g)));
    }
    Q_EMIT changed();
}
bool DfmController::current(const Record &r) const {
    if (!doc_ || r.session != session_ || r.groupId != group().id || r.groupRevision != group().revision)
        return false;
    auto v = read();
    return v.valid() && v.revision() == r.revision;
}
void DfmController::start() {
    if (!doc_ || busy())
        return;
    struct State {
        std::mutex mutex;
        Progress progress{"预检"};
        QElapsedTimer time;
        std::shared_ptr<Record> result;
    };
    auto state = std::make_shared<State>();
    state->time.start();
    auto j = std::make_shared<Job>();
    j->doc = doc_;
    j->group = groups_[active_];
    j->session = session_;
    j->run = ++run_;
    j->revision = doc_->current_revision();
    j->progress = [state](Progress p) {
        std::lock_guard lock(state->mutex);
        state->progress = std::move(p);
    };
    job_ = j;
    progress_ = "预检…";
    timer_.disconnect();
    connect(&timer_, &QTimer::timeout, this, [this, state] {
        Progress p;
        std::shared_ptr<Record> result;
        {
            std::lock_guard lock(state->mutex);
            p = state->progress;
            result = state->result;
        }
        if (!result) {
            if (!job_->cancel)
                progress_ = QString("%1 · %2 · %3 s")
                                .arg(QString::fromStdString(p.stage),
                                     p.total ? QString("%1/%2").arg(p.done).arg(p.total) : QString("…"))
                                .arg(state->time.elapsed() / 1000.);
            Q_EMIT changed();
            return;
        }
        timer_.stop();
        job_.reset();
        progress_.clear();
        if (result->session == session_ && result->run == run_) {
            history_.push_back(result);
            Q_EMIT changed();
            Q_EMIT finished();
        }
    });
    timer_.start(150);
    QThreadPool::globalInstance()->start([state, j] {
        auto result = std::make_shared<Record>(execute(*j));
        std::lock_guard lock(state->mutex);
        state->result = std::move(result);
    });
    Q_EMIT changed();
}
} // namespace easydrc::app
