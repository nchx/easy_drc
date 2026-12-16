#include "plan.hpp"
#include <cmath>
#include <set>
#include <tuple>
namespace easydrc::dfm {
const std::vector<Definition> &library() {
    static const std::vector<Definition> defs = {
        {"R2D-002",
         "3.0.0",
         "最小铜间距",
         Role::Copper,
         Coverage::Layer,
         {},
         {"features@1", "resolve_material@1", "merge@1", "minimum_gap@1"}},
        {"R2D-001",
         "1.0.0",
         "最小铜宽",
         Role::Copper,
         Coverage::Layer,
         {},
         {"features@1", "resolve_material@1", "merge@1", "minimum_width@1"}},
        {"R2D-011",
         "1.0.0",
         "SMD 间距",
         Role::Copper,
         Coverage::Pair,
         {1524, 2032, 2540},
         {"features@1", "resolve_material@1", "select_smd@1", "unique_pairs@1", "clearance@1"}},
        {"R2D-012",
         "1.0.0",
         "最小成品圆孔径",
         Role::None,
         Coverage::Hole,
         {},
         {"drills@1", "select_round@1", "finished_diameter@1"}},
        {"R2D-013", "1.0.0", "孔到板边", Role::None, Coverage::Hole, {}, {"drills@1", "profile_clearance@1"}}};
    return defs;
}
const Definition *lookup(const std::string &id) {
    for (auto &d : library())
        if (d.id == id)
            return &d;
    return nullptr;
}
std::string Definition::fingerprint() const {
    std::string s = id + "@" + version;
    for (auto &op : program)
        s += "/" + op;
    return s;
}
Entry makeEntry(const Definition &d, std::string key) {
    Entry e;
    e.key = key;
    e.id = d.id;
    e.version = d.version;
    e.fingerprint = d.fingerprint();
    e.bands = d.defaults;
    return e;
}
bool matches(const LayerDefinition &l, Role r) {
    if (!l.valid || l.polarity != Polarity::Positive || l.matrix_context == LayerContext::Misc)
        return false;
    auto t = l.matrix_type;
    if (r == Role::Copper)
        return t == LayerType::Signal || t == LayerType::PowerGround || t == LayerType::Mixed;
    return r == Role::Silk ? t == LayerType::SilkScreen : r == Role::Mask && t == LayerType::SolderMask;
}
namespace {
template <class T> std::vector<const T *> all(const ReadView &v, EntityType type) {
    std::vector<const T *> out;
    if (auto ids = v.by_type(type))
        for (auto id : *ids)
            if (auto x = v.find<T>(id))
                out.push_back(x);
    return out;
}
bool belongs(const StepDefinition &s, const LayerDefinition &l) {
    return !l.header.definition_id.valid() || l.header.definition_id == s.header.id;
}
bool positive(const ReadView &v, EntityRef r) {
    auto draws = [&](const auto &f) {
        auto s = v.find<SymbolDefinition>(f.symbol_id);
        return f.header.polarity == Polarity::Positive && (!s || !s->zero_aperture());
    };
    switch (r.type) {
    case EntityType::Flash:
        return draws(*v.find<Flash>(r.id));
    case EntityType::LineStroke:
        return draws(*v.find<LineStroke>(r.id));
    case EntityType::ArcStroke:
        return draws(*v.find<ArcStroke>(r.id));
    case EntityType::Surface:
        return v.find<Surface>(r.id)->header.polarity == Polarity::Positive;
    default:
        return false;
    }
}
enum class Port { Start, Features, Material, Merged, Selected, Pairs, Drills, Round, LayerValue, PairValue, HoleValue };
bool valid(const Definition &d) {
    using P = Port;
    static const std::map<std::string, std::pair<P, P>> registry = {{"features@1", {P::Start, P::Features}},
                                                                    {"resolve_material@1", {P::Features, P::Material}},
                                                                    {"merge@1", {P::Material, P::Merged}},
                                                                    {"minimum_gap@1", {P::Merged, P::LayerValue}},
                                                                    {"minimum_width@1", {P::Merged, P::LayerValue}},
                                                                    {"cross_pairs@1", {P::Material, P::Pairs}},
                                                                    {"select_smd@1", {P::Material, P::Selected}},
                                                                    {"unique_pairs@1", {P::Selected, P::Pairs}},
                                                                    {"clearance@1", {P::Pairs, P::PairValue}},
                                                                    {"drills@1", {P::Start, P::Drills}},
                                                                    {"select_round@1", {P::Drills, P::Round}},
                                                                    {"finished_diameter@1", {P::Round, P::HoleValue}},
                                                                    {"profile_clearance@1", {P::Drills, P::HoleValue}}};
    P p = P::Start;
    for (auto &name : d.program) {
        auto op = registry.find(name);
        if (op == registry.end() || op->second.first != p)
            return false;
        p = op->second.second;
    }
    return p == (d.coverage == Coverage::Layer  ? P::LayerValue
                 : d.coverage == Coverage::Pair ? P::PairValue
                                                : P::HoleValue);
}
bool same(const Entry &a, const Entry &b) {
    auto fields = [](auto &e) {
        return std::tie(e.enabled, e.required, e.allowEmpty, e.bands.red, e.bands.yellow, e.bands.green, e.redOnly,
                        e.redYellow, e.budget);
    };
    if (fields(a) != fields(b))
        return false;
    return a.id != "R2D-001" ||
           std::tie(a.checkNecks, a.checkSpikes, a.failurePercent) ==
               std::tie(b.checkNecks, b.checkSpikes, b.failurePercent);
}
} // namespace
Group defaults(const ReadView &v) {
    Group g{"default", "默认铜间距"};
    auto layers = all<LayerDefinition>(v, EntityType::LayerDefinition);
    auto steps = all<StepDefinition>(v, EntityType::StepDefinition);
    std::stable_sort(layers.begin(), layers.end(), [](auto a, auto b) { return a->row < b->row; });
    for (auto l : layers)
        if (matches(*l, Role::Copper))
            for (auto s : steps)
                if (belongs(*s, *l)) {
                    auto e = makeEntry(library().front(), "1");
                    e.step = s->name;
                    e.layer = l->name;
                    if (g.entries.empty())
                        g.entries.push_back(e);
                    if (auto refs = v.by_layer(s->header.id, l->header.id))
                        for (auto r : *refs)
                            if (positive(v, r)) {
                                g.entries.front() = e;
                                return g;
                            }
                }
    return g;
}
std::vector<Task> bind(const ReadView &v, const Job &job, Record &rec) {
    auto steps = all<StepDefinition>(v, EntityType::StepDefinition);
    auto layers = all<LayerDefinition>(v, EntityType::LayerDefinition);
    std::vector<Task> tasks;
    using CopperKey = std::tuple<EntityId, EntityId, std::string>;
    std::map<CopperKey, const Entry *> copper;
    std::set<CopperKey> conflicts;
    std::set<size_t> duplicates;
    std::set<std::string> keys;
    for (auto &e : job.group->entries) {
        check(job);
        auto d = lookup(e.id);
        size_t ri = rec.rules.size();
        if (e.enabled)
            rec.rules.push_back({e, d ? d->coverage : Coverage::Layer});
        auto reject = [&](std::string field, std::string msg) {
            if (e.enabled) {
                rec.diagnostics.push_back({e.key, field, "binding", msg});
                rec.rules[ri].units.known = false;
            }
        };
        if (e.key.empty() || !keys.insert(e.key).second) {
            reject("key", "条目 ID 缺失或重复");
            continue;
        }
        if (!d || d->version != e.version || d->fingerprint() != e.fingerprint || !valid(*d)) {
            reject("version", "规则版本、指纹或算子定义无效");
            continue;
        }
        auto b = e.bands;
        if (!validBands(b)) {
            reject("parameters", "要求 0 < 红 ≤ 黄 ≤ 绿，单位 DBU，且搜索范围不能超限");
            continue;
        }
        if (e.id == "R2D-001") {
            if (!std::isfinite(e.failurePercent) || e.failurePercent < 0 || e.failurePercent > 100) {
                reject("failure_percent", "过滤百分比须为 0 到 100 之间的有限数值");
                continue;
            }
            if (!e.checkNecks && !e.checkSpikes) {
                reject("width_types", "最小铜宽至少选择颈缩或尖刺中的一种");
                continue;
            }
        }
        auto selected = [&](auto s) { return e.step == "*" || s->name == e.step; };
        if (e.step != "*" && std::count_if(steps.begin(), steps.end(), selected) != 1) {
            reject("step", "Step 缺失或重名");
            continue;
        }
        for (auto s : steps)
            if (selected(s)) {
                check(job);
                auto pick = [&](Role role, const std::string &name) {
                    std::vector<const LayerDefinition *> out;
                    for (auto l : layers)
                        if (belongs(*s, *l) && (name.empty() || l->name == name) && matches(*l, role))
                            out.push_back(l);
                    return out;
                };
                auto sources = pick(d->source, e.layer);
                if (d->source == Role::None)
                    sources = {nullptr};
                else if (sources.empty() ||
                         ((e.layer.empty() || sources.size() != 1) &&
                          !(e.layer.empty() && d->program.back() == "clearance@1" && d->source == Role::Copper))) {
                    reject("layer", s->name + " 源层缺失、重名、负片或层类型不符");
                    continue;
                }
                const LayerDefinition *target = nullptr;
                if (d->source == Role::Silk) {
                    auto targets = pick(e.mask ? Role::Mask : Role::Copper, e.target);
                    if (e.target.empty() || e.layer == e.target || targets.size() != 1) {
                        reject("target_layer", s->name + " 需绑定不同的有效目标层");
                        continue;
                    }
                    target = targets.front();
                }
                for (auto l : sources) {
                    if (d->coverage == Coverage::Layer) {
                        CopperKey key{s->header.id, l->header.id, d->id};
                        auto [it, inserted] = copper.emplace(key, &e);
                        if (!inserted) {
                            if (!same(*it->second, e)) {
                                conflicts.insert(key);
                                rec.diagnostics.push_back({e.key, "layer", "conflict",
                                                           "同层规则配置冲突 " + it->second->key, s->name, l->name});
                            } else {
                                if (e.enabled)
                                    duplicates.insert(ri);
                                continue;
                            }
                        }
                    }
                    if (e.enabled)
                        tasks.push_back({ri, 0, d, s, l, target});
                }
            }
    }
    tasks.erase(std::remove_if(tasks.begin(), tasks.end(),
                               [&](auto &t) {
                                   bool conflict = t.definition->coverage == Coverage::Layer &&
                                                   conflicts.count(
                                                       {t.step->header.id, t.source->header.id, t.definition->id});
                                   if (conflict)
                                       rec.rules[t.rule].units.known = false;
                                   return conflict;
                               }),
                tasks.end());
    // Overlapping wildcard and explicit bindings may leave a completely
    // redundant entry. Keep partial entries and remap the remaining tasks.
    std::vector<size_t> remap(rec.rules.size());
    for (auto &t : tasks)
        duplicates.erase(t.rule);
    std::vector<RuleResult> unique;
    for (size_t i = 0; i < rec.rules.size(); ++i) {
        if (duplicates.count(i) && rec.rules[i].units.known)
            continue;
        remap[i] = unique.size();
        unique.push_back(std::move(rec.rules[i]));
    }
    for (auto &t : tasks)
        t.rule = remap[t.rule];
    rec.rules = std::move(unique);
    std::stable_sort(tasks.begin(), tasks.end(), [](auto &a, auto &b) {
        return std::make_pair(a.step->header.id, a.source ? a.source->header.id : EntityId{}) <
               std::make_pair(b.step->header.id, b.source ? b.source->header.id : EntityId{});
    });
    for (auto &t : tasks) {
        auto &r = rec.rules[t.rule];
        t.scope = r.layers.size();
        LayerResult l;
        l.step = t.step->name;
        l.stepId = t.step->header.id;
        if (t.source) {
            l.layer = t.source->name;
            l.layerId = t.source->header.id;
        }
        if (t.target) {
            l.target = t.target->name;
            l.targetId = t.target->header.id;
        }
        if (t.definition->coverage == Coverage::Layer)
            l.units.planned = 1;
        else
            l.units.known = false;
        r.layers.push_back(std::move(l));
    }
    return tasks;
}
} // namespace easydrc::dfm
