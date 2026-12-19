#include "dfm/plan/plan.hpp"
#include "scheduler.hpp"
#include <chrono>
#include <mutex>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <iomanip>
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
    bool empty = true; // objects are released before parallel results are submitted
    size_t stat = 0;   // resolve_material follows features, zero means unresolved
    struct Output {
        const Entry *entry;
        Stat stat;
        std::vector<Finding> findings;
        std::exception_ptr error;
    };
    std::vector<Output> outputs;
    std::exception_ptr prepareError;
};
// The plan groups tasks by step and source. A single cache is sufficient
// even when SMD and copper checks are interleaved on the same layer.
bool sameLayer(const Task &a, const Task &b) {
    return a.step == b.step && a.source == b.source;
}

unsigned layerCapacity(unsigned requested, unsigned workers, unsigned bands) {
    unsigned slots = std::min({requested, workers, maxLayerSlots});
#ifdef _WIN32
    MEMORYSTATUSEX memory{sizeof(MEMORYSTATUSEX)};
    if (!GlobalMemoryStatusEx(&memory))
        return 1;
    // Leave half of available physical RAM for the rest of the process and OS.
    constexpr auto bandBytes = 384ull * 1024 * 1024;
    slots = std::min(slots, unsigned(memory.ullAvailPhys / 2 / bandBytes / bands));
#else
    slots = std::min(slots, 2u / bands);
#endif
    return std::max(1u, slots);
}

struct Runner {
    const ReadView &view;
    const Job &job;
    Record &out;
    const std::vector<Task> &tasks;
    std::vector<Stat> &stats;
    std::shared_ptr<Scheduler> scheduler;
    bool preparing = false;
    Cache cache;
    std::map<size_t, uint64_t> consumed;
    std::map<EntityId, size_t> drillSources;
    size_t index = 0, total = 0;
    uint64_t sequence = 0;
    Stat &start(const Entry &e, const LayerResult &l, std::string op, uint64_t n) {
        check(job);
        if (!preparing && job.progress)
            job.progress({lookup(e.id)->name + " · " + l.step + (l.layer.empty() ? "" : " / " + l.layer) + " · " + op,
                          index, total});
        check(job);
        stats.push_back({op, l.step, l.layer, n, 0, 0, {e.key}});
        return stats.back();
    }
    const Material &get(const Entry &e, const LayerResult &l, const LayerDefinition &layer) {
        auto &c = cache;
        if (!c.stat) {
            auto refs = view.by_layer(l.stepId, layer.header.id);
            const auto count = refs ? refs->size() : 0;
            start(e, l, "features@1", count).output = count;
            auto &stat = start(e, l, "resolve_material@1", count);
            c.stat = stats.size() - 1;
            auto begin = Clock::now();
            auto &missing = view.find<StepDefinition>(l.stepId)->incomplete_layers;
            try {
                if (std::find(missing.begin(), missing.end(), layer.name) != missing.end())
                    c.material.issue = "图层导入不完整";
                else
                    c.material = resolve(view, l.stepId, layer.header.id, job);
            } catch (const std::exception &x) {
                c.material.issue = x.what();
            }
            c.empty = c.material.objects.empty();
            stat.output = c.material.objects.size();
            stat.ms = elapsed(begin);
            stat.error = c.material.issue;
        } else if (stats[c.stat].consumers.front() != e.key) {
            for (auto i : {c.stat - 1, c.stat})
                stats[i].consumers.push_back(e.key);
        }
        if (!c.material.issue.empty())
            throw Missing{layer.name + " " + c.material.issue, c.material.source};
        return c.material;
    }
    // bind() sorts by step and source layer. Compute the layer once and commit
    // results later in binding order, including intervening SMD checks.
    Cache::Output &copperResult(const Task &t, const Entry &e, const LayerResult &l, const Material &m) {
        auto &c = cache;
        if (c.prepareError)
            std::rethrow_exception(c.prepareError);
        if (c.outputs.empty()) {
            try {
                std::vector<std::string> consumers;
                for (size_t i = index; i < total; ++i) {
                    auto &next = tasks[i];
                    if (!sameLayer(next, t))
                        break;
                    if (next.definition->coverage != Coverage::Layer)
                        continue;
                    auto &entry = out.rules[next.rule].entry;
                    consumers.push_back(entry.key);
                    c.outputs.push_back(
                        {&entry, {next.definition->program.back(), l.step, l.layer, 0, 0, 0, {entry.key}}});
                }
                auto &merge = start(e, l, "merge@1", m.objects.size());
                merge.consumers = consumers;
                auto begin = Clock::now();
                kl::Region copper;
                for (auto &o : m.objects) {
                    check(job);
                    for (auto it = o.shape.begin(); !it.at_end(); ++it)
                        copper.insert(*it);
                }
                // Copper meeting at a corner remains a single island.
                copper.merge(false);
                merge.output = copper.count();
                merge.ms = elapsed(begin);
                auto &edges = start(e, l, "source_edges@1", m.objects.size());
                edges.consumers = consumers;
                begin = Clock::now();
                SourceEdges sources(m, job);
                edges.output = sources.edges.size();
                edges.ms = elapsed(begin);
                if (!scheduler)
                    scheduler = std::make_shared<Scheduler>(job.gap.workers);
                // KLayout uses lazy internal caches. Clone before dispatch, never
                // access the same Region concurrently from two checks.
                std::vector<kl::Region> copies;
                if (scheduler->workers() > 1)
                    copies.assign(c.outputs.size() - 1, copper);
                if (!preparing && job.progress) {
                    std::string stage = l.step + " / " + l.layer;
                    for (auto &o : c.outputs)
                        stage += " · " + lookup(o.entry->id)->name;
                    job.progress({stage, index, total});
                }
                scheduler->parallel(c.outputs.size(), [&](size_t i) {
                    auto &o = c.outputs[i];
                    auto started = Clock::now();
                    try {
                        check(job);
                        CopperInput input{i && !copies.empty() ? copies[i - 1] : copper, m, sources, *scheduler};
                        auto emitFinding = [&](Finding f) {
                            check(job);
                            if (o.findings.size() >= o.entry->budget)
                                throw Budget{};
                            o.findings.push_back(std::move(f));
                        };
                        if (o.stat.op == "minimum_gap@1")
                            gaps(input, *o.entry, GapScope::BetweenIslands, job, o.stat, emitFinding);
                        else if (o.stat.op == "minimum_notch@1")
                            gaps(input, *o.entry, GapScope::WithinIsland, job, o.stat, emitFinding);
                        else if (o.stat.op == "minimum_width@1")
                            widths(input, *o.entry, job, o.stat, emitFinding);
                        else
                            throw std::logic_error("Unknown copper operator");
                    } catch (...) {
                        o.error = std::current_exception();
                    }
                    o.stat.ms = elapsed(started);
                });
            } catch (...) {
                c.prepareError = std::current_exception();
                throw;
            }
        }
        for (auto &o : c.outputs)
            if (o.entry == &e)
                return o;
        throw std::logic_error("Missing copper operator result");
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
        size_t first = stats.size();
        try {
            check(job);
            if (program.front() == "drills@1") {
                auto ids = view.drills_of(l.stepId);
                if (!t.step->machining_complete)
                    throw Missing{"加工记录不完整"};
                u.known = true;
                u.planned = ids ? ids->size() : 0;
                auto [node, fresh] = drillSources.emplace(l.stepId, stats.size());
                if (fresh)
                    start(e, l, program.front(), u.planned).output = u.planned;
                else
                    stats[node->second].consumers.push_back(e.key);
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
                                ++stats[stats.size() - 2].output;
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
                if (r.coverage == Coverage::Layer) {
                    if (cache.empty) {
                        finish(Status::Empty);
                        return;
                    }
                    bool width = program.back() == "minimum_width@1";
                    l.search = width ? std::ceil(e.bands.green) : gapSearch(e.bands);
                    auto &output = copperResult(t, e, l, m);
                    stats.push_back(std::move(output.stat));
                    for (auto &f : output.findings) {
                        spend();
                        submit(std::move(f));
                    }
                    if (output.error)
                        std::rethrow_exception(output.error);
                    if (!l.minimum && (!width || (e.failurePercent == 0 && e.checkNecks)))
                        l.lower = e.bands.green;
                    finish(l.grades[0] ? Status::Fail : Status::Pass);
                    return;
                }
                std::vector<const Object *> pads;
                for (auto &o : m.objects) {
                    if (o.smd < 0)
                        throw Missing{"无法解析 .smd 属性", o.evidence};
                    if (o.smd)
                        pads.push_back(&o);
                }
                start(e, l, program[2], m.objects.size()).output = pads.size();
                u.planned = pads.empty() ? 0 : pads.size() * (pads.size() - 1) / 2;
                u.known = true;
                auto &pairs = start(e, l, program[program.size() - 2], pads.size());
                pairs.output = u.planned;
                begin = Clock::now();
                std::vector<std::pair<Box, size_t>> boxes;
                boxes.reserve(pads.size());
                for (size_t j = 0; j < pads.size(); ++j)
                    boxes.emplace_back(pads[j]->box, j);
                Index tree(std::move(boxes));
                pairs.ms = elapsed(begin);
                auto &stat = start(e, l, program.back(), u.planned);
                begin = Clock::now();
                Coord margin = Coord(std::ceil(e.bands.green + errorDbu)) + 1;
                l.search = margin;
                for (size_t i = 0; i < pads.size(); ++i) {
                    check(job);
                    auto &x = *pads[i];
                    uint64_t hits = 0;
                    tree.query(x.box.enlarged(Vector(margin, margin)), [&](size_t j) {
                        if (j <= i)
                            return;
                        spend();
                        ++hits;
                        auto &y = *pads[j];
                        auto f = distance(x.shape, y.shape, false, job);
                        f.a.ref = x.evidence.ref;
                        f.b.ref = y.evidence.ref;
                        f.a.source = x.evidence.source;
                        f.b.source = y.evidence.source;
                        submit(std::move(f));
                        ++stat.output;
                    });
                    auto skipped = pads.size() - i - 1 - hits;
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
            if (first < stats.size() && stats.back().error.empty()) {
                stats.back().error = msg;
                if (stats.back().ms == 0)
                    stats.back().ms = elapsed(begin);
            }
            diag("operator", msg, src);
            if (r.coverage == Coverage::Layer && l.grades[0])
                u.add(Status::Fail);
            finish(status);
        }
    }
    // The workers own all geometry. Only compact outputs survive until serial
    // submission, which keeps numbering, budgets and diagnostics in plan order.
    bool prepareLayers() {
        if (total < 2 || job.maxLayers <= 1 || job.gap.workers == 1)
            return false;
        std::vector<size_t> starts;
        unsigned weight = 0, maxWeight = 1;
        for (size_t i = 0; i < total; ++i) {
            auto &t = tasks[i];
            if (t.definition->coverage != Coverage::Layer)
                return false; // mixed plans also need the material during submission
            if (!i || !sameLayer(t, tasks[i - 1])) {
                starts.push_back(i);
                weight = 0;
            }
            auto &e = out.rules[t.rule].entry;
            weight += e.id == "R2D-001" ? 1 + (e.bands.red != e.bands.yellow) + (e.bands.yellow != e.bands.green) : 1;
            maxWeight = std::max(maxWeight, weight);
        }
        if (starts.size() < 2)
            return false;
        scheduler = std::make_shared<Scheduler>(job.gap.workers);
        const auto slots =
            layerCapacity(std::min(job.maxLayers, unsigned(starts.size())), scheduler->workers(), maxWeight);
        if (slots < 2)
            return false;
        out.layerSlots = slots;
        struct Prepared {
            std::vector<Stat> stats;
            Cache cache;
        };
        // Give arcs extra weight for tessellation. Start stroke-heavy
        // layers first, leaving short jobs to fill the tail. Never reorder output.
        std::vector<size_t> order(starts.size()), cost(starts.size());
        std::iota(order.begin(), order.end(), size_t{0});
        for (auto n : order) {
            auto &t = tasks[starts[n]];
            check(job);
            auto refs = view.by_layer(t.step->header.id, t.source->header.id);
            if (!refs)
                continue;
            for (auto ref : *refs) {
                check(job);
                if (ref.type == EntityType::ArcStroke)
                    cost[n] += 4;
                else if (ref.type == EntityType::LineStroke) {
                    auto line = view.find<LineStroke>(ref.id);
                    if (line && !line->seg.is_degenerate())
                        ++cost[n];
                }
            }
        }
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return cost[a] > cost[b]; });
        std::vector<Prepared> layers(starts.size());
        std::mutex progress;
        size_t done = 0;
        scheduler->parallel(
            order.size(),
            [&](size_t slot) {
                check(job);
                auto n = order[slot];
                auto &t = tasks[starts[n]];
                auto &r = out.rules[t.rule];
                auto &l = r.layers[t.scope];
                if (job.progress) {
                    std::lock_guard lock(progress);
                    job.progress({l.step + " / " + l.layer, done, total});
                }
                auto &layer = layers[n];
                Runner worker{view, job, out, tasks, layer.stats, scheduler, true};
                worker.index = starts[n];
                worker.total = total;
                try {
                    auto &m = worker.get(r.entry, l, *t.source);
                    if (!m.objects.empty())
                        worker.copperResult(t, r.entry, l, m);
                } catch (const Missing &) {
                    // get() saved the source and error for ordered submission.
                } catch (...) {
                    if (!worker.cache.prepareError)
                        throw;
                }
                auto &c = worker.cache;
                std::vector<Object>().swap(c.material.objects);
                layer.cache = std::move(c);
                std::lock_guard lock(progress);
                done += (n + 1 < starts.size() ? starts[n + 1] : total) - starts[n];
            },
            slots);
        check(job);
        for (size_t n = 0; n < layers.size(); ++n) {
            auto &layer = layers[n];
            layer.cache.stat += stats.size();
            stats.insert(stats.end(), std::make_move_iterator(layer.stats.begin()),
                         std::make_move_iterator(layer.stats.end()));
            cache = std::move(layer.cache);
            size_t end = n + 1 < starts.size() ? starts[n + 1] : total;
            while (index < end) {
                run(tasks[index]);
                ++index;
            }
        }
        return true;
    }
    void execute() {
        total = tasks.size();
        if (prepareLayers())
            return;
        for (; index < total; ++index) {
            if (index && !sameLayer(tasks[index - 1], tasks[index]))
                cache = {};
            run(tasks[index]);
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
        auto definition = lookup(e.id);
        key << (definition ? definition->program.back() : e.id) << '/' << std::quoted(e.step) << '/'
            << std::quoted(e.layer) << '/' << std::quoted(e.target) << '/' << e.mask << '/' << e.bands.red << '/'
            << e.bands.yellow << '/' << e.bands.green;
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
    result.state = "阻塞";
    try {
        if (!job.group || !job.doc)
            throw std::invalid_argument("缺少工程或规则组");
        result.groupId = job.group->id;
        result.groupName = job.group->name;
        result.groupRevision = job.group->revision;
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
                Runner{view, job, result, tasks, result.stats}.execute();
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
