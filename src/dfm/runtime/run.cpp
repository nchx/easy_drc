#include "dfm/plan/plan.hpp"
#include <chrono>
#include <numeric>
#include <sstream>
namespace easydrc::dfm {
using Clock = std::chrono::steady_clock;
static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
static int64_t now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}
Grade classify(double value, Bands b) {
    if (value < b.red)
        return Grade::Red;
    if (value < b.yellow)
        return Grade::Yellow;
    if (value < b.green)
        return Grade::Green;
    return Grade::Clear;
}
double assignedLimit(double value, Bands b) {
    if (value < b.red)
        return b.red;
    if (value < b.yellow)
        return b.yellow;
    if (value < b.green)
        return b.green;
    return 0;
}
uint64_t Counts::done() const {
    return std::accumulate(count.begin(), count.end(), uint64_t{});
}
namespace {
struct Budget {};
struct Missing {
    std::string message;
    Evidence source;
};
struct Cache {
    Material material;
    size_t stat = 0;
    kl::Region copper;
    size_t mergeStat = 0;
    bool merged = false;
};
using Key = std::pair<EntityId, EntityId>;
struct Runner {
    const ReadView &view;
    const Job &job;
    Record &out;
    std::map<Key, Cache> cache;
    std::map<Key, size_t> last;
    std::map<size_t, uint64_t> consumed;
    std::map<EntityId, size_t> drillSources;
    size_t index = 0, total = 0;
    uint64_t sequence = 0;
    Stat &start(const Entry &e, const LayerResult &l, std::string op, uint64_t n) {
        check(job);
        if (job.progress)
            job.progress({lookup(e.id)->name + " · " + l.step + (l.layer.empty() ? "" : " / " + l.layer) + " · " + op,
                          index, total});
        check(job);
        out.stats.push_back({op, l.step, l.layer, n, 0, 0, {e.key}});
        return out.stats.back();
    }
    const Material &get(const Entry &e, const LayerResult &l, const LayerDefinition &layer) {
        Key key{l.stepId, layer.header.id};
        auto [it, inserted] = cache.try_emplace(key);
        auto &c = it->second;
        if (inserted) {
            auto refs = view.by_layer(key.first, key.second);
            auto &src = start(e, l, "features@1", refs ? refs->size() : 0);
            src.layer = layer.name;
            src.output = src.input;
            c.stat = out.stats.size();
            auto &stat = start(e, l, "resolve_material@1", src.output);
            stat.layer = layer.name;
            auto begin = Clock::now();
            auto &missing = view.find<StepDefinition>(key.first)->incomplete_layers;
            try {
                if (std::find(missing.begin(), missing.end(), layer.name) != missing.end())
                    c.material.issue = "图层导入不完整";
                else
                    c.material = resolve(view, key.first, key.second, job);
            } catch (const std::exception &x) {
                c.material.issue = x.what();
            }
            stat.output = c.material.objects.size();
            stat.ms = elapsed(begin);
            stat.error = c.material.issue;
        } else {
            for (auto i : {c.stat - 1, c.stat})
                out.stats[i].consumers.push_back(e.key);
        }
        if (!c.material.issue.empty())
            throw Missing{layer.name + " " + c.material.issue, c.material.source};
        return c.material;
    }
    const kl::Region &merged(const Entry &e, const LayerResult &l, const Material &material) {
        Key key{l.stepId, l.layerId};
        auto &c = cache.at(key);
        if (!c.merged) {
            auto &merge = start(e, l, "merge@1", material.objects.size());
            auto begin = Clock::now();
            kl::Region copper;
            for (auto &o : material.objects) {
                check(job);
                for (auto it = o.shape.begin(); !it.at_end(); ++it)
                    copper.insert(*it);
            }
            check(job);
            // Joined-at-a-corner copper is one region. Both minimum-gap and
            // minimum-width consume this same maximum-coherence extraction.
            copper.merge(false);
            check(job);
            for (auto it = copper.begin(); !it.at_end(); ++it)
                ++merge.output;
            merge.ms = elapsed(begin);
            c.copper = std::move(copper);
            c.mergeStat = out.stats.size() - 1;
            c.merged = true;
        } else {
            out.stats[c.mergeStat].consumers.push_back(e.key);
        }
        return c.copper;
    }
    void run(const Task &t) {
        auto &r = out.rules[t.rule];
        auto &l = r.layers[t.scope];
        auto &e = r.entry;
        auto &u = l.units;
        auto &program = t.definition->program;
        auto diag = [&](std::string code, std::string msg, Evidence src = {}) {
            out.diagnostics.push_back({e.key, "geometry", code, msg, l.step, l.layer, src});
        };
        auto spend = [&] {
            check(job);
            if (consumed[t.rule] >= e.budget)
                throw Budget{};
            ++consumed[t.rule];
        };
        auto submit = [&](Finding f) {
            f.limitDbu = assignedLimit(f.value, e.bands);
            f.grade = classify(f.value, e.bands);
            f.number = ++sequence;
            std::ostringstream key;
            key.precision(17);
            key << l.step << '/' << l.layer << '/' << l.target << '/' << int(f.widthKind) << '/' << f.areaDbu2 << '/'
                << f.limitDbu;
            for (auto side : {&f.a, &f.b})
                key << '/' << int(side->ref.type) << '.' << side->ref.id.to_string() << '/' << side->point.x() << ','
                    << side->point.y();
            f.key = key.str();
            if (!l.minimum || f.value < l.minimum->value)
                l.minimum = f;
            if (r.coverage != Coverage::Layer)
                u.add(f.grade == Grade::Red ? Status::Fail : Status::Pass);
            ++l.grades[size_t(f.grade)];
            if (f.grade != Grade::Clear)
                l.findings.push_back(std::move(f));
        };
        bool incomplete = false;
        auto finish = [&](Status fallback) {
            if (u.known && u.done() < u.planned)
                u.add(fallback, u.planned - u.done());
            l.status = Status::Empty;
            for (auto s :
                 {Status::Fail, Status::Error, Status::Cancelled, Status::Skipped, Status::Unknown, Status::Pass})
                if (u.get(s)) {
                    l.status = s;
                    break;
                }
            if (!u.known)
                l.status = fallback;
            l.complete = u.known && !incomplete && !u.get(Status::Error) && !u.get(Status::Cancelled) &&
                         !u.get(Status::Skipped) && !u.get(Status::Unknown);
        };
        auto begin = Clock::now();
        size_t first = out.stats.size();
        try {
            check(job);
            if (program.front() == "drills@1") {
                auto ids = view.drills_of(l.stepId);
                if (!t.step->machining_complete)
                    throw Missing{"加工记录不完整"};
                u.known = true;
                u.planned = ids ? ids->size() : 0;
                auto [node, fresh] = drillSources.emplace(l.stepId, out.stats.size());
                if (fresh)
                    start(e, l, program.front(), u.planned).output = u.planned;
                else
                    out.stats[node->second].consumers.push_back(e.key);
                bool round = program[1] == "select_round@1";
                if (round)
                    start(e, l, program[1], u.planned);
                auto &stat = start(e, l, program.back(), u.planned);
                begin = Clock::now();
                kl::Region board;
                if (!round && ids && !ids->empty())
                    board = profile(view, l.stepId, job);
                if (ids)
                    for (auto id : *ids) {
                        check(job);
                        auto &d = *view.find<Drill>(id);
                        if (round && d.kind == DrillKind::Slot) {
                            u.add(Status::Empty);
                            --stat.input;
                            continue;
                        }
                        spend();
                        Evidence src{{EntityType::Drill, id}, d.header.source, {}, kl::DPoint(d.location)};
                        try {
                            Finding f;
                            if (round) {
                                f.value = finishedDiameter(d);
                                f.a = src;
                                f.line = false;
                                ++out.stats[out.stats.size() - 2].output;
                            } else {
                                f = distance(hole(d), board, true, job);
                                f.a.ref = src.ref;
                                f.a.source = src.source;
                            }
                            submit(std::move(f));
                            ++stat.output;
                        } catch (const std::exception &x) {
                            u.add(Status::Unknown);
                            diag("drill", x.what(), src);
                        }
                    }
                stat.ms = elapsed(begin);
            } else {
                auto &m = get(e, l, *t.source);
                if (program.back() == "minimum_gap@1") {
                    if (m.objects.empty()) {
                        finish(Status::Empty);
                        return;
                    }
                    auto &copper = merged(e, l, m);
                    auto &stat = start(e, l, program.back(), 0);
                    begin = Clock::now();
                    double margin = errorDbu + 2;
                    l.search = std::ceil(e.bands.green + margin) + 1;
                    gaps(copper, m, e.bands.green + margin, job, stat, [&](Finding x) {
                        spend();
                        submit(std::move(x));
                    });
                    stat.ms = elapsed(begin);
                    if (!l.minimum)
                        l.lower = e.bands.green;
                    finish(l.grades[0] ? Status::Fail : Status::Pass);
                    return;
                }
                if (program.back() == "minimum_width@1") {
                    if (m.objects.empty()) {
                        finish(Status::Empty);
                        return;
                    }
                    auto &copper = merged(e, l, m);
                    auto &stat = start(e, l, program.back(), 0);
                    begin = Clock::now();
                    l.search = std::ceil(e.bands.green);
                    widths(copper, m, e, job, stat, [&](Finding x) {
                        spend();
                        submit(std::move(x));
                    });
                    stat.ms = elapsed(begin);
                    if (!l.minimum && e.failurePercent == 0 && e.checkNecks)
                        l.lower = e.bands.green;
                    finish(l.grades[0] ? Status::Fail : Status::Pass);
                    return;
                }
                bool same = program[2] == "select_smd@1";
                auto &target = same ? m : get(e, l, *t.target);
                std::vector<const Object *> a, b;
                for (auto &o : m.objects) {
                    if (same && o.smd < 0)
                        throw Missing{"无法解析 .smd 属性", o.evidence};
                    if (!same || o.smd)
                        a.push_back(&o);
                }
                if (same) {
                    b = a;
                    start(e, l, program[2], m.objects.size()).output = a.size();
                } else
                    for (auto &o : target.objects)
                        if (e.mask || o.evidence.ref.type == EntityType::Flash)
                            b.push_back(&o);
                u.planned = same ? a.size() * (a.size() ? a.size() - 1 : 0) / 2 : a.size() * b.size();
                u.known = true;
                auto &pairs = start(e, l, program[program.size() - 2], a.size() + (same ? 0 : b.size()));
                pairs.output = u.planned;
                begin = Clock::now();
                std::vector<std::pair<Box, size_t>> boxes;
                for (size_t j = 0; j < b.size(); ++j)
                    boxes.emplace_back(b[j]->box, j);
                Index tree(std::move(boxes));
                pairs.ms = elapsed(begin);
                auto &stat = start(e, l, program.back(), u.planned);
                begin = Clock::now();
                Coord margin = Coord(std::ceil(e.bands.green + errorDbu)) + 1;
                l.search = margin;
                for (size_t i = 0; i < a.size(); ++i) {
                    check(job);
                    auto &x = *a[i];
                    uint64_t hits = 0;
                    tree.query(x.box.enlarged(Vector(margin, margin)), [&](size_t j) {
                        if (same && j <= i)
                            return;
                        spend();
                        ++hits;
                        auto &y = *b[j];
                        auto f = distance(x.shape, y.shape, false, job);
                        f.a.ref = x.evidence.ref;
                        f.b.ref = y.evidence.ref;
                        f.a.source = x.evidence.source;
                        f.b.source = y.evidence.source;
                        submit(std::move(f));
                        ++stat.output;
                    });
                    auto skipped = (same ? b.size() - i - 1 : b.size()) - hits;
                    u.add(Status::Pass, skipped);
                    if (skipped)
                        l.lower = e.bands.green;
                }
                stat.ms = elapsed(begin);
            }
            finish(Status::Empty);
        } catch (...) {
            incomplete = true;
            Status status = Status::Unknown;
            std::string msg;
            Evidence src;
            try {
                throw;
            } catch (const Cancelled &) {
                status = Status::Cancelled;
                msg = "已取消";
            } catch (const Budget &) {
                status = Status::Skipped;
                msg = "测量预算耗尽";
            } catch (const Missing &x) {
                msg = x.message;
                src = x.source;
            } catch (const std::exception &x) {
                msg = x.what();
            } catch (...) {
                status = Status::Error;
                msg = "几何计算异常";
            }
            if (first < out.stats.size() && out.stats.back().error.empty()) {
                out.stats.back().error = msg;
                out.stats.back().ms = elapsed(begin);
            }
            diag("operator", msg, src);
            if (r.coverage == Coverage::Layer && l.grades[0])
                u.add(Status::Fail);
            finish(status);
        }
    }
    void execute(const std::vector<Task> &tasks) {
        total = tasks.size();
        for (size_t i = 0; i < total; ++i)
            for (auto layer : {tasks[i].source, tasks[i].target})
                if (layer)
                    last[{tasks[i].step->header.id, layer->header.id}] = i;
        for (auto &t : tasks) {
            run(t);
            for (auto layer : {t.source, t.target})
                if (layer) {
                    Key key{t.step->header.id, layer->header.id};
                    if (last[key] == index)
                        cache.erase(key);
                }
            ++index;
        }
    }
};
void summarize(Record &out) {
    out.complete = out.state == "完成" && out.diagnostics.empty() && !out.rules.empty();
    bool clean = true, applicable = false;
    for (auto &r : out.rules) {
        std::ostringstream key;
        const auto &e = r.entry;
        key.precision(17);
        key << e.fingerprint << '/' << e.step << '/' << e.layer << '/' << e.target << '/' << e.mask << '/'
            << e.bands.red << '/' << e.bands.yellow << '/' << e.bands.green;
        if (e.id == "R2D-001")
            key << '/' << e.checkNecks << '/' << e.checkSpikes << '/' << e.failurePercent;
        r.parameterKey = key.str();
        r.complete = r.units.known;
        bool empty = r.layers.empty();
        for (auto &l : r.layers) {
            std::sort(l.findings.begin(), l.findings.end(),
                      [](auto &a, auto &b) { return std::tie(a.value, a.number) < std::tie(b.value, b.number); });
            auto &u = l.units;
            if (u.known && u.done() != u.planned)
                l.complete = false;
            r.complete &= l.complete;
            r.units.known &= u.known;
            r.units.planned += u.planned;
            for (size_t i = 0; i < u.count.size(); ++i)
                r.units.count[i] += u.count[i];
            if (l.status == Status::Empty)
                empty = true;
            else
                applicable = true;
        }
        if (r.entry.required && (!r.complete || (empty && !r.entry.allowEmpty)))
            out.unmet.push_back(r.entry.key);
        out.complete &= r.complete;
        clean &= !r.units.get(Status::Fail);
    }
    out.passed = out.complete && clean && applicable && out.unmet.empty();
}
} // namespace
Record execute(const Job &job) {
    Record result;
    result.started = now();
    result.run = job.run;
    result.session = job.session;
    result.revision = job.revision;
    result.groupId = job.group->id;
    result.groupName = job.group->name;
    result.groupRevision = job.group->revision;
    result.state = "阻塞";
    try {
        auto view = job.doc->read();
        auto begin = Clock::now();
        if (!view.valid() || view.revision() != job.revision)
            result.diagnostics.push_back({{}, "revision", "stale", "工程已关闭或修订已改变"});
        else {
            result.content = view.content_fingerprint();
            auto tasks = bind(view, job, result);
            if (tasks.empty())
                result.diagnostics.push_back({{}, "entries", "empty", "没有可执行的规则，请检查绑定"});
            else {
                Runner{view, job, result}.execute(tasks);
                result.state = "完成";
            }
        }
        result.lockMs = elapsed(begin);
    } catch (const Cancelled &) {
        result.state = "取消";
    } catch (const std::exception &x) {
        result.state = "失败";
        result.diagnostics.push_back({{}, "run", "exception", x.what()});
    } catch (...) {
        result.state = "失败";
    }
    if (job.cancel)
        result.state = "取消";
    summarize(result);
    result.ended = now();
    return result;
}
} // namespace easydrc::dfm
