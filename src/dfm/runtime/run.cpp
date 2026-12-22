#include "dfm/plan/plan.hpp"
#include "dfm/ops/geometry.hpp"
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
    std::optional<kl::Region> merged;
    std::optional<BoundaryIndex> boundary;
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
kl::Region mergedMaterial(const Material &m, const Job &job) {
    kl::Region result;
    for (auto &o : m.objects) {
        check(job);
        for (auto it = o.shape.begin(); !it.at_end(); ++it)
            result.insert(*it);
    }
    result.merge(false);
    return result;
}
bool knownSpan(const Drill &d) {
    return d.span_confirmed && d.z_min_mm < d.z_max_mm;
}
// Count disjoint depth intervals independently of the XY search. Even distant
// blind holes on opposite faces are inapplicable, not passing measurements.
uint64_t disjointPairs(const std::vector<const Drill *> &drills) {
    std::vector<double> ends;
    for (auto d : drills)
        if (knownSpan(*d))
            ends.push_back(d->z_max_mm);
    std::sort(ends.begin(), ends.end());
    uint64_t count = 0;
    for (auto d : drills)
        if (knownSpan(*d))
            count += std::lower_bound(ends.begin(), ends.end(), d->z_min_mm) - ends.begin();
    return count;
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

// Nominal drawing aperture, independent of net class, copper overlap and arc tessellation.
static std::optional<Finding> apertureWidth(const ReadView &view, EntityRef ref) {
    using DPoint = ::db::DPoint;
    const FeatureHeader *header;
    EntityId symbol;
    double fallback, x, y, nx, ny;
    if (ref.type == EntityType::LineStroke) {
        const auto &line = *view.find<LineStroke>(ref.id);
        header = &line.header;
        symbol = line.symbol_id;
        fallback = line.width_mm;
        const DPoint a(line.seg.p1()), b(line.seg.p2());
        x = (a.x() + b.x()) / 2;
        y = (a.y() + b.y()) / 2;
        double length = std::hypot(b.x() - a.x(), b.y() - a.y());
        nx = length ? (a.y() - b.y()) / length : 1;
        ny = length ? (b.x() - a.x()) / length : 0;
    } else if (ref.type == EntityType::ArcStroke) {
        const auto &stroke = *view.find<ArcStroke>(ref.id);
        header = &stroke.header;
        symbol = stroke.symbol_id;
        fallback = stroke.width_mm;
        const auto &arc = stroke.arc;
        const auto [start, sweep] = arc.angles();
        nx = std::cos(start + sweep / 2);
        ny = std::sin(start + sweep / 2);
        x = arc.center.x() + nx * arc.radius();
        y = arc.center.y() + ny * arc.radius();
    } else {
        return {};
    }
    if (header->polarity != Polarity::Positive)
        return {};
    Finding f;
    f.a.ref = f.b.ref = ref;
    f.a.source = f.b.source = header->source;
    double mm = fallback;
    if (symbol.valid()) {
        auto brush = view.find<SymbolDefinition>(symbol);
        if (!brush || !brush->decode_ok)
            throw Missing{"无法解析线条光圈", f.a};
        if (brush->zero_aperture())
            return {};
        mm = brush->width_mm;
        if (brush->shape != SymbolDefinition::Shape::Circle) {
            if (brush->shape != SymbolDefinition::Shape::Rectangle)
                throw Missing{"自定义光圈没有明确的标称线宽", f.a};
            // A rectangular aperture is specified by its shorter side.
            if (brush->height_mm != mm) {
                nx = mm < brush->height_mm ? 1 : 0;
                ny = 1 - nx;
                mm = std::min(mm, brush->height_mm);
            }
        }
    }
    if (!(mm > 0) || !std::isfinite(mm) || mm * kUnitsPerMm >= kCoordMax)
        throw Missing{"无效的线条光圈尺寸", f.a};
    f.value = mm * kUnitsPerMm;
    if (std::abs(f.value - std::round(f.value)) < 1e-8)
        f.value = std::round(f.value);
    f.a.point = DPoint(x - nx * f.value / 2, y - ny * f.value / 2);
    f.b.point = DPoint(x + nx * f.value / 2, y + ny * f.value / 2);
    return f;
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
                    if (next.definition->coverage != Coverage::Layer || next.definition->id == "R2D-001")
                        continue;
                    auto &entry = out.rules[next.rule].entry;
                    consumers.push_back(entry.key);
                    c.outputs.push_back(
                        {&entry, {next.definition->program.back(), l.step, l.layer, 0, 0, 0, {entry.key}}});
                }
                auto &merge = start(e, l, "merge@1", m.objects.size());
                merge.consumers = consumers;
                auto begin = Clock::now();
                // Copper meeting at a corner remains a single island.
                if (!c.merged)
                    c.merged.emplace(mergedMaterial(m, job));
                const auto &copper = *c.merged;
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
                        else if (o.stat.op == "mask_web@1")
                            gaps(input, *o.entry, GapScope::MaskWeb, job, o.stat, emitFinding);
                        else if (o.stat.op == "acid_trap@1" || o.stat.op == "copper_sliver@1")
                            copperDefects(input, *o.entry, job, o.stat, emitFinding);
                        else if (o.stat.op == "copper_profile@1") {
                            auto board = profile(view, l.stepId, job);
                            for (auto p = input.copper.begin(); !p.at_end(); ++p) {
                                check(job);
                                ++o.stat.input;
                                auto f = distance(kl::Region(*p), board, true, job);
                                auto owner = sources.owner(f.a.edge, f.a.point, SourceMatch::Point);
                                if (owner < m.objects.size()) {
                                    f.a.ref = m.objects[owner].evidence.ref;
                                    f.a.source = m.objects[owner].evidence.source;
                                }
                                emitFinding(std::move(f));
                                ++o.stat.output;
                            }
                        } else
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
    static uint64_t pairCount(size_t n) { return n ? n * (n - 1) / 2 : 0; }
    template <class Measure>
    void pairs(const std::vector<Box> &boxes, const Entry &e, LayerResult &l, Stat &stat, Measure measure) {
        auto &u = l.units;
        // Pairs involving unreadable objects have already been counted as unknown.
        u.planned = pairCount(boxes.size()) + u.get(Status::Unknown);
        u.known = true;
        std::vector<std::pair<Box, size_t>> items;
        items.reserve(boxes.size());
        for (size_t i = 0; i < boxes.size(); ++i)
            items.emplace_back(boxes[i], i);
        Index tree(std::move(items));
        Coord margin = Coord(std::ceil(e.bands.green + errorDbu)) + 1;
        l.search = margin;
        for (size_t i = 0; i < boxes.size(); ++i) {
            check(job);
            tree.query(boxes[i].enlarged(Vector(margin, margin)), [&](size_t j) {
                if (j <= i)
                    return;
                if (measure(i, j))
                    ++stat.output;
            });
        }
        if (u.done() < u.planned) {
            u.add(Status::Pass, u.planned - u.done());
            l.lower = e.bands.green;
        }
    }
    void drillPairs(const std::vector<EntityId> *ids, const Entry &e, LayerResult &layer, Stat &stat,
                    const ReportIssue &issue, const std::function<void()> &spend, const Emit &submit) {
        std::vector<DrillShape> shapes;
        std::vector<const Drill *> drills;
        std::vector<Box> boxes;
        auto &units = layer.units;
        units.known = false;
        if (ids) {
            shapes.reserve(ids->size());
            drills.reserve(ids->size());
            boxes.reserve(ids->size());
            for (auto id : *ids) {
                check(job);
                auto &d = *view.find<Drill>(id);
                try {
                    shapes.push_back(drillShape(d));
                } catch (const std::runtime_error &x) {
                    issue(x.what(), drillEvidence(d));
                    continue;
                }
                drills.push_back(&d);
                boxes.push_back(shapes.back().bounds());
            }
            units.add(Status::Unknown, pairCount(ids->size()) - pairCount(drills.size()));
        }
        units.add(Status::Empty, disjointPairs(drills));
        pairs(boxes, e, layer, stat, [&](size_t i, size_t j) {
            auto &a = *drills[i], &b = *drills[j];
            if (knownSpan(a) && knownSpan(b) && (a.z_min_mm > b.z_max_mm || b.z_min_mm > a.z_max_mm))
                return false;
            spend();
            auto f = drillSpacing(shapes[i], shapes[j]);
            f.a.ref = {EntityType::Drill, a.header.id};
            f.a.source = a.header.source;
            f.b.ref = {EntityType::Drill, b.header.id};
            f.b.source = b.header.source;
            submit(std::move(f));
            return true;
        });
    }
    void runDrills(const Task &t, const Entry &e, LayerResult &l, const ReportIssue &issue,
                   const std::function<void()> &spend, const Emit &submit) {
        const auto &program = t.definition->program;
        auto &u = l.units;
        auto ids = view.drills_of(l.stepId);
        if (!t.step->machining_complete)
            throw Missing{"加工记录不完整"};
        u.known = true;
        u.planned = ids ? ids->size() : 0;
        auto [node, fresh] = drillSources.emplace(l.stepId, stats.size());
        if (fresh)
            start(e, l, "drills@1", u.planned).output = u.planned;
        else
            stats[node->second].consumers.push_back(e.key);
        const auto &op = program.back();
        const bool round = op == "finished_diameter@1";
        const bool slot = op == "slot_width@1";
        const bool ring = op == "terminal_ring@1";
        if (t.source && ids && !ids->empty()) {
            auto &m = get(e, l, *t.source);
            if (!cache.merged)
                cache.merged.emplace(mergedMaterial(m, job));
            if (!cache.boundary)
                cache.boundary.emplace(*cache.merged, job);
            l.search = e.bands.green;
        }
        const size_t selection = stats.size();
        if (round)
            start(e, l, program[1], u.planned);
        auto &stat = start(e, l, op, u.planned);
        auto begin = Clock::now();
        if (op == "drill_spacing@1") {
            drillPairs(ids, e, l, stat, issue, spend, submit);
        } else if (op == "duplicate_drill@1") {
            duplicateDrills(view, l.stepId, job, u, stat, issue, [&](Finding f) {
                spend();
                submit(std::move(f));
            });
        } else if (ids && !ids->empty()) {
            kl::Region board;
            if (op == "profile_clearance@1")
                board = profile(view, l.stepId, job);
            for (auto id : *ids) {
                check(job);
                auto &d = *view.find<Drill>(id);
                if ((round && d.kind == DrillKind::Slot) ||
                    (slot && d.kind != DrillKind::Slot && d.kind != DrillKind::Unknown)) {
                    u.add(Status::Empty);
                    --stat.input;
                    continue;
                }
                auto src = drillEvidence(d);
                try {
                    if (t.source && !drillApplies(d, *t.step, *t.source, ring)) {
                        u.add(Status::Empty);
                        --stat.input;
                        continue;
                    }
                    spend();
                    Finding f;
                    if (round || slot) {
                        f.value = round ? finishedDiameter(d) : drillShape(d).radius * 2;
                        f.a = src;
                        f.line = false;
                        if (round)
                            ++stats[selection].output;
                    } else {
                        if (t.source) {
                            auto result = cache.boundary->drillClearance(drillShape(d), ring, e.bands.green, job);
                            if (!result) {
                                l.lower = e.bands.green;
                                u.add(Status::Pass);
                                continue;
                            }
                            f = std::move(*result);
                        } else {
                            f = distance(hole(d), board, true, job);
                        }
                        f.a.ref = src.ref;
                        f.a.source = src.source;
                    }
                    submit(std::move(f));
                    ++stat.output;
                } catch (const std::runtime_error &x) {
                    u.add(Status::Unknown);
                    issue(x.what(), src);
                }
            }
        }
        stat.ms = elapsed(begin);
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
            f.limitDbu = presenceCheck(e) ? 0 : assignedLimit(f.value, e.bands);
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
        auto issue = [&](const std::string &message, const Evidence &src) {
            incomplete = true;
            diag(r.coverage == Coverage::Hole ? "drill" : "attribute", message, src);
        };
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
            else if (incomplete && l.status == Status::Empty)
                l.status = Status::Unknown;
            l.complete = u.known && !incomplete && !u.get(Status::Error) && !u.get(Status::Cancelled) &&
                         !u.get(Status::Skipped) && !u.get(Status::Unknown);
        };
        auto begin = Clock::now();
        size_t first = stats.size();
        try {
            check(job);
            if (program.back() == "aperture_width@1") {
                const auto &missing = t.step->incomplete_layers;
                if (std::find(missing.begin(), missing.end(), l.layer) != missing.end())
                    throw Missing{l.layer + " 图层导入不完整"};
                auto refs = view.by_layer(l.stepId, l.layerId);
                auto count = refs ? refs->size() : 0;
                start(e, l, program.front(), count).output = count;
                auto &stat = start(e, l, program.back(), count);
                if (refs) {
                    for (auto ref : *refs) {
                        check(job);
                        auto f = apertureWidth(view, ref);
                        if (!f)
                            continue;
                        ++stat.output;
                        // Keep an exact minimum even when every stroke clears all bands.
                        if (f->value >= e.bands.green && l.minimum && f->value >= l.minimum->value) {
                            ++l.grades[size_t(Grade::Clear)];
                            continue;
                        }
                        if (f->value < e.bands.green)
                            spend();
                        submit(std::move(*f));
                    }
                }
                stat.ms = elapsed(begin);
                finish(!l.minimum ? Status::Empty : l.grades[0] ? Status::Fail : Status::Pass);
                return;
            }
            if (r.coverage == Coverage::Hole) {
                runDrills(t, e, l, issue, spend, submit);
            } else {
                auto &m = get(e, l, *t.source);
                if (t.target) {
                    auto &missing = t.step->incomplete_layers;
                    if (std::find(missing.begin(), missing.end(), l.target) != missing.end())
                        throw Missing{l.target + " 阻焊层导入不完整"};
                    auto &stat = start(e, l, program.back(), m.objects.size());
                    begin = Clock::now();
                    auto mask = resolve(view, l.stepId, l.targetId, job);
                    if (!mask.issue.empty())
                        throw Missing{l.target + " " + mask.issue, mask.source};
                    if (m.unresolvedText)
                        diag("text", "丝印含未展开的文字，已检查可还原的图形，文字需转为笔画后复核", m.source);
                    maskChecks(m, mask, e, job, l, stat, issue, spend, submit);
                    stat.ms = elapsed(begin);
                    finish(Status::Empty);
                    return;
                }
                if (r.coverage == Coverage::Layer) {
                    if (cache.empty) {
                        finish(Status::Empty);
                        return;
                    }
                    bool gap = program.back() == "minimum_gap@1" || program.back() == "minimum_notch@1" ||
                               program.back() == "mask_web@1";
                    l.search = gap ? gapSearch(e.bands) : 0;
                    auto &output = copperResult(t, e, l, m);
                    stats.push_back(std::move(output.stat));
                    for (auto &f : output.findings) {
                        spend();
                        submit(std::move(f));
                    }
                    if (output.error)
                        std::rethrow_exception(output.error);
                    if (!l.minimum && e.id != "R2D-007")
                        l.lower = e.bands.green;
                    finish(l.grades[0] ? Status::Fail : Status::Pass);
                    return;
                }
                std::vector<const Object *> pads;
                size_t unresolved = 0;
                for (const auto &o : m.objects) {
                    check(job);
                    if (o.smd < 0) {
                        issue("无法解析 .smd 属性", o.evidence);
                        ++unresolved;
                    } else if (o.smd) {
                        pads.push_back(&o);
                    }
                }
                u.add(Status::Unknown, pairCount(pads.size() + unresolved) - pairCount(pads.size()));
                start(e, l, program[2], m.objects.size()).output = pads.size();
                std::vector<Box> boxes;
                boxes.reserve(pads.size());
                for (auto pad : pads)
                    boxes.push_back(pad->box);
                auto &pairStat = start(e, l, program[program.size() - 2], pads.size());
                pairStat.output = pairCount(pads.size());
                auto &stat = start(e, l, program.back(), pairStat.output);
                begin = Clock::now();
                pairs(boxes, e, l, stat, [&](size_t i, size_t j) {
                    spend();
                    auto &x = *pads[i], &y = *pads[j];
                    auto f = distance(x.shape, y.shape, false, job);
                    f.a.ref = x.evidence.ref;
                    f.b.ref = y.evidence.ref;
                    f.a.source = x.evidence.source;
                    f.b.source = y.evidence.source;
                    submit(std::move(f));
                    return true;
                });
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
            if (t.definition->coverage != Coverage::Layer || t.definition->id == "R2D-001")
                return false; // mixed plans also need the material during submission
            if (!i || !sameLayer(t, tasks[i - 1])) {
                starts.push_back(i);
                weight = 0;
            }
            ++weight;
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
                c.merged.reset();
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
        if (e.id == "R2D-007")
            key << '/' << e.maxAngleDeg;
        if (e.id == "R2D-021")
            key << '/' << e.includeNonSmd;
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
