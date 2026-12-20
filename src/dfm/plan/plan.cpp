#include "plan.hpp"
#include "dfm/ops/geometry.hpp"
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
        {"R2D-003",
         "1.0.0",
         "最小铜凹槽",
         Role::Copper,
         Coverage::Layer,
         {},
         {"features@1", "resolve_material@1", "merge@1", "minimum_notch@1"}},
        {"R2D-011",
         "1.0.0",
         "SMD 间距",
         Role::Copper,
         Coverage::Pair,
         {1524, 2032, 2540},
         {"features@1", "resolve_material@1", "select_smd@1", "unique_pairs@1", "clearance@1"}},
        {"R2D-007", "1.0.0", "酸陷阱", Role::Copper, Coverage::Layer, {1000, 1500, 2000},
         {"features@1", "resolve_material@1", "merge@1", "acid_trap@1"}},
        {"R2D-008", "1.0.0", "铜碎片", Role::Copper, Coverage::Layer, {750, 1000, 1250},
         {"features@1", "resolve_material@1", "merge@1", "copper_sliver@1"}},
        {"R2D-012",
         "1.0.0",
         "最小成品圆孔径",
         Role::None,
         Coverage::Hole,
         {},
         {"drills@1", "select_round@1", "finished_diameter@1"}},
        {"R2D-013", "1.0.0", "孔到板边", Role::None, Coverage::Hole, {}, {"drills@1", "profile_clearance@1"}},
        {"R2D-014", "1.0.0", "最小孔间距", Role::None, Coverage::Hole, {},
         {"drills@1", "drill_spacing@1"}},
        {"R2D-015", "1.0.0", "最小成品槽宽", Role::None, Coverage::Hole, {},
         {"drills@1", "slot_width@1"}},
        {"R2D-016", "1.0.0", "重复钻孔", Role::None, Coverage::Hole, {},
         {"drills@1", "duplicate_drill@1"}},
        {"R2D-004", "1.0.0", "铜到板边", Role::Copper, Coverage::Layer, {},
         {"features@1", "resolve_material@1", "merge@1", "copper_profile@1"}},
        {"R2D-005", "1.0.0", "非金属化孔到铜", Role::Copper, Coverage::Hole, {},
         {"features@1", "resolve_material@1", "npth_clearance@1"}},
        {"R2D-006", "1.0.0", "金属化孔端层铜环", Role::Copper, Coverage::Hole, {},
         {"features@1", "resolve_material@1", "terminal_ring@1"}},
        {"R2D-020", "1.0.0", "最小阻焊桥", Role::SolderMask, Coverage::Layer, {750, 1000, 1250},
         {"features@1", "resolve_material@1", "merge@1", "mask_web@1"}},
        {"R2D-021", "1.0.0", "阻焊漏开窗", Role::Copper, Coverage::Feature, {},
         {"features@1", "resolve_material@1", "missing_mask@1"}},
        {"R2D-022", "1.0.0", "丝印压窗", Role::SilkScreen, Coverage::Feature, {1, 500, 1000},
         {"features@1", "resolve_material@1", "silk_mask@1"}}};
    return defs;
}
const Definition *lookup(const std::string &id) {
    for (auto &d : library())
        if (d.id == id)
            return &d;
    return nullptr;
}
Entry makeEntry(const Definition &d, std::string key) {
    Entry e;
    e.key = std::move(key);
    e.id = d.id;
    e.version = d.version;
    e.mask = d.coverage == Coverage::Feature;
    e.bands = d.defaults;
    return e;
}
bool matches(const LayerDefinition &l, Role r) {
    if (!l.valid || l.polarity != Polarity::Positive || l.matrix_context == LayerContext::Misc)
        return false;
    auto t = l.matrix_type;
    if (r == Role::SilkScreen)
        return t == LayerType::SilkScreen;
    if (r == Role::SolderMask)
        return t == LayerType::SolderMask;
    return r == Role::Copper && (t == LayerType::Signal || t == LayerType::PowerGround || t == LayerType::Mixed);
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
enum class Port { Start, Features, Material, Merged, Selected, Pairs, Drills, Round, LayerValue, PairValue, HoleValue, FeatureValue };
bool valid(const Definition &d) {
    using P = Port;
    static const std::map<std::string, std::pair<P, P>> registry = {{"features@1", {P::Start, P::Features}},
                                                                    {"resolve_material@1", {P::Features, P::Material}},
                                                                    {"merge@1", {P::Material, P::Merged}},
                                                                    {"minimum_gap@1", {P::Merged, P::LayerValue}},
                                                                    {"minimum_notch@1", {P::Merged, P::LayerValue}},
                                                                    {"minimum_width@1", {P::Merged, P::LayerValue}},
                                                                    {"copper_profile@1", {P::Merged, P::LayerValue}},
                                                                    {"acid_trap@1", {P::Merged, P::LayerValue}},
                                                                    {"copper_sliver@1", {P::Merged, P::LayerValue}},
                                                                    {"duplicate_drill@1", {P::Drills, P::HoleValue}},
                                                                    {"missing_mask@1", {P::Material, P::FeatureValue}},
                                                                    {"silk_mask@1", {P::Material, P::FeatureValue}},
                                                                    {"mask_web@1", {P::Merged, P::LayerValue}},
                                                                    {"npth_clearance@1", {P::Material, P::HoleValue}},
                                                                    {"terminal_ring@1", {P::Material, P::HoleValue}},
                                                                    {"select_smd@1", {P::Material, P::Selected}},
                                                                    {"unique_pairs@1", {P::Selected, P::Pairs}},
                                                                    {"clearance@1", {P::Pairs, P::PairValue}},
                                                                    {"drills@1", {P::Start, P::Drills}},
                                                                    {"drill_spacing@1", {P::Drills, P::HoleValue}},
                                                                    {"slot_width@1", {P::Drills, P::HoleValue}},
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
    return p == (d.coverage == Coverage::Feature ? P::FeatureValue
                 : d.coverage == Coverage::Layer  ? P::LayerValue
                 : d.coverage == Coverage::Pair ? P::PairValue
                                                : P::HoleValue);
}
} // namespace
bool sameParameters(const Entry &a, const Entry &b) {
    auto common = [](const Entry &e) {
        return std::tie(e.id, e.version, e.enabled, e.required, e.allowEmpty, e.redOnly, e.redYellow, e.budget);
    };
    if (common(a) != common(b))
        return false;
    if (!presenceCheck(a) && std::tie(a.bands.red, a.bands.yellow, a.bands.green) !=
                                  std::tie(b.bands.red, b.bands.yellow, b.bands.green))
        return false;
    if (a.id == "R2D-001")
        return std::tie(a.checkNecks, a.checkSpikes, a.failurePercent) ==
               std::tie(b.checkNecks, b.checkSpikes, b.failurePercent);
    if (a.id == "R2D-007")
        return a.maxAngleDeg == b.maxAngleDeg;
    if (a.id == "R2D-021" || a.id == "R2D-022")
        return a.target == b.target && (a.id != "R2D-021" || a.includeNonSmd == b.includeNonSmd);
    return true;
}
BoardSides::BoardSides(const ReadView &v, const StepDefinition &step) {
    for (auto l : all<LayerDefinition>(v, EntityType::LayerDefinition)) {
        if (!belongs(step, *l) || l->row < 0 || !l->valid || l->matrix_context == LayerContext::Misc)
            continue;
        auto t = l->matrix_type;
        if (t != LayerType::Signal && t != LayerType::PowerGround && t != LayerType::Mixed)
            continue;
        first = first < 0 ? l->row : std::min(first, l->row);
        last = std::max(last, l->row);
    }
}
bool BoardSides::outer(const LayerDefinition &l) const {
    return first < 0 || l.row == first || l.row == last;
}
int BoardSides::side(const LayerDefinition &l) const {
    if (first < 0 || l.row < 0 || (first == last && l.row == first))
        return 0;
    return l.row <= first ? -1 : l.row >= last ? 1 : 0;
}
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
    using BindingKey = std::tuple<EntityId, EntityId, std::string>;
    std::map<BindingKey, const Entry *> bindings;
    std::set<BindingKey> conflicts;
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
        if (!d || d->version != e.version || !valid(*d)) {
            reject("version", "规则版本或算子定义无效");
            continue;
        }
        auto b = e.bands;
        if (!validBands(b)) {
            reject("parameters", "要求 0 < 红 ≤ 黄 ≤ 绿，单位 DBU，且搜索范围不能超限");
            continue;
        }
        if (e.id == "R2D-007" && !validTrapAngle(e.maxAngleDeg)) {
            reject("max_angle_deg", "酸陷阱角度须大于 0° 且不超过 90°");
            continue;
        }
        if (e.id == "R2D-001") {
            if (!validFailurePercent(e.failurePercent)) {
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
                std::vector<const LayerDefinition *> sources;
                if (d->source == Role::None) {
                    sources.push_back(nullptr);
                } else {
                    for (auto layer : layers)
                        if (belongs(*s, *layer) && (e.layer.empty() || layer->name == e.layer) &&
                            matches(*layer, d->source))
                            sources.push_back(layer);
                    const bool allCopper = e.layer.empty() && d->coverage == Coverage::Pair;
                    if (sources.empty() || (!allCopper && (e.layer.empty() || sources.size() != 1))) {
                        reject("layer", s->name + " 源层缺失、重名、负片或层类型不符");
                        continue;
                    }
                }
                for (auto l : sources) {
                    const LayerDefinition *target = nullptr;
                    if (d->coverage == Coverage::Feature) {
                        BoardSides sides(v, *s);
                        if (d->source == Role::Copper && !sides.outer(*l)) {
                            reject("layer", s->name + " 阻焊漏开窗仅适用于外层铜");
                            continue;
                        }
                        for (auto mask : layers) {
                            if (!belongs(*s, *mask) || !matches(*mask, Role::SolderMask) ||
                                (!e.target.empty() && mask->name != e.target))
                                continue;
                            int face = sides.side(*l), other = sides.side(*mask);
                            if (face && other && face != other)
                                continue;
                            if (e.target.empty() && (!face || !other) && sides.first != sides.last)
                                continue;
                            if (target) {
                                target = nullptr;
                                break;
                            }
                            target = mask;
                        }
                        if (!target) {
                            reject("target_layer", s->name + " / " + l->name +
                                   " 缺少同面正片阻焊层或匹配不唯一，请指定阻焊层");
                            continue;
                        }
                    }
                    if (l && d->coverage != Coverage::Pair) {
                        BindingKey key{s->header.id, l->header.id, d->id};
                        auto [it, inserted] = bindings.emplace(key, &e);
                        if (!inserted) {
                            if (!sameParameters(*it->second, e)) {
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
                                   bool conflict =
                                       t.source && t.definition->coverage != Coverage::Pair &&
                                       conflicts.count({t.step->header.id, t.source->header.id, t.definition->id});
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
