#include "gerber.hpp"
#include "db/feature_bounds.hpp"
#include "dfm/ops/geometry.hpp"
#include <dbPolygonGenerators.h>
#include <dbPolygonTools.h>
#include <algorithm>
#include <iomanip>
#include <map>
#include <sstream>

namespace easydrc::io {
using namespace easydrc::db;
namespace {
void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

// FSLAX46 uses nanometres. Even a valid DB coordinate can exceed signed int in nm.
int64_t nm(int64_t value) {
    static_assert(kUnitsPerMm == 500000);
    return value * 2;
}
std::string sizeText(double mm) {
    require(mm >= 0.000001 && mm < 10000, "无效光圈尺寸");
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(6) << mm;
    return s.str();
}
struct Writer {
    std::ostream &out;
    std::map<std::string, int> codes;
    int selected = 0;
    bool negative = false;
    size_t zeroApertures = 0;
    void aperture(const std::string &key) {
        auto [it, added] = codes.emplace(key, int(codes.size()) + 10);
        if (added) out << "%ADD" << it->second << key << "*%\n";
        if (selected != it->second) {
            selected = it->second;
            out << 'D' << selected << "*\n";
        }
    }
    void xy(Point p) { out << 'X' << nm(p.x()) << 'Y' << nm(p.y()); }
    void point(Point p, int op) {
        xy(p);
        out << "D0" << op << "*\n";
    }
    template<class It> void ring(It first, It end, bool fill) {
        require(first != end, "空轮廓");
        if (fill) out << "G36*\n";
        point(*first, 2);
        auto i = first;
        while (++i != end) point(*i, 1);
        point(*first, 1);
        if (fill) out << "G37*\n";
    }
    void region(::db::Region r, bool profile) {
        require(!r.empty(), "图形为空");
        if (profile) aperture("C,0.050000");
        for (auto p = r.begin(); !p.at_end(); ++p) {
            if (profile || !p->holes()) {
                ring(p->begin_hull(), p->end_hull(), !profile);
                for (unsigned h = 0; h < p->holes(); ++h)
                    ring(p->begin_hole(h), p->end_hole(h), false);
            } else {
                // A local hole must not erase earlier artwork underneath.
                ::db::SimplePolygonContainer parts;
                ::db::decompose_trapezoids(*p, ::db::TD_simple, parts);
                require(!parts.polygons().empty(), "孔洞分解失败");
                for (const auto &part : parts.polygons()) ring(part.begin_hull(), part.end_hull(), true);
            }
        }
    }
    void feature(const ReadView &v, EntityRef ref, const dfm::Job &job) {
        bool clear = dfm::featureHeader(v, ref).polarity == Polarity::Negative;
        if (negative != clear) out << (clear ? "%LPC*%\n" : "%LPD*%\n");
        negative = clear;
        using S = SymbolDefinition;
        auto symbol = [&](EntityId id) {
            auto s = v.find<S>(id);
            require(!id.valid() || (s && s->decode_ok), "缺少可用光圈");
            return s;
        };
        if (ref.type == EntityType::Flash) {
            auto &f = *v.find<Flash>(ref.id);
            auto s = symbol(f.symbol_id);
            require(s && f.scale > 0 && std::isfinite(f.rotation_deg), "焊盘符号或变换无效");
            if (s->zero_aperture()) {
                ++zeroApertures;
                return;
            }
            if (s->shape == S::Shape::Circle) {
                aperture("C," + sizeText(s->width_mm * f.scale));
            } else if (s->shape == S::Shape::Rectangle && std::fmod(f.rotation_deg, 90.) == 0) {
                double w = s->width_mm, h = s->height_mm;
                if (std::fmod(f.rotation_deg, 180.) != 0) std::swap(w, h);
                aperture("R," + sizeText(w * f.scale) + "X" + sizeText(h * f.scale));
            } else return region(dfm::featureShape(v, ref, job), false);
            point(f.location, 3);
            return;
        }
        if (ref.type == EntityType::LineStroke) {
            auto &l = *v.find<LineStroke>(ref.id);
            auto s = symbol(l.symbol_id);
            if (s && s->zero_aperture() && l.width_mm == 0) {
                ++zeroApertures;
                return;
            }
            if (!s || s->shape == S::Shape::Circle) {
                aperture("C," + sizeText(circular_width(l.width_mm, s)));
                if (l.seg.p1() == l.seg.p2()) return point(l.seg.p1(), 3);
                point(l.seg.p1(), 2);
                return point(l.seg.p2(), 1);
            }
        }
        if (ref.type == EntityType::ArcStroke) {
            auto &a = *v.find<ArcStroke>(ref.id);
            auto s = symbol(a.symbol_id);
            if (s && s->zero_aperture() && a.width_mm == 0) {
                ++zeroApertures;
                return;
            }
            if (!s || s->shape == S::Shape::Circle) {
                const auto &arc = a.arc;
                auto c = arc.center;
                double r = std::hypot(double(arc.end.x()) - c.x(), double(arc.end.y()) - c.y());
                require(r > 0 && std::abs(r - arc.radius()) <= 2, "圆弧半径不一致");
                aperture("C," + sizeText(circular_width(a.width_mm, s)));
                point(arc.start, 2);
                out << (arc.clockwise ? "G02*\n" : "G03*\n");
                auto segment = [&](int64_t x, int64_t y, int64_t i, int64_t j) {
                    require(x >= kCoordMin && x <= kCoordMax && y >= kCoordMin && y <= kCoordMax,
                            "圆弧超出坐标范围");
                    out << 'X' << nm(x) << 'Y' << nm(y) << 'I' << nm(i) << 'J' << nm(j) << "D01*\n";
                };
                int64_t i = int64_t(c.x()) - arc.start.x(), j = int64_t(c.y()) - arc.start.y();
                if (arc.start == arc.end) {
                    segment(int64_t(c.x()) + i, int64_t(c.y()) + j, i, j);
                    i = -i;
                    j = -j;
                }
                segment(arc.end.x(), arc.end.y(), i, j);
                out << "G01*\n";
                return;
            }
        }
        region(dfm::featureShape(v, ref, job), false);
    }
};
} // namespace

std::vector<GerberLayer> gerberLayers(const ReadView &v, EntityId step) {
    std::vector<GerberLayer> result;
    if (auto ids = v.by_type(EntityType::LayerDefinition)) {
        for (auto id : *ids) {
            auto l = v.find<LayerDefinition>(id);
            auto refs = v.by_layer(step, id);
            if (!refs || refs->empty()) continue;
            switch (l->matrix_type) {
            case LayerType::Signal: case LayerType::PowerGround: case LayerType::Mixed:
            case LayerType::SolderMask: case LayerType::SolderPaste: case LayerType::SilkScreen:
                result.push_back({id, l->name});
                break;
            default: break;
            }
        }
    }
    if (v.profiles_of(step)) result.push_back({{}, "Profile"});
    return result;
}

void writeGerber(std::ostream &out, const ReadView &v, EntityId step, EntityId layer,
                 const std::string &fileFunction) {
    auto def = v.find<StepDefinition>(step);
    require(def && !v.instances_of(step), "请选择不含拼板实例的 Step");
    out.imbue(std::locale::classic());
    if (!fileFunction.empty()) {
        require(fileFunction.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789,")
                    == std::string::npos, "无效 Gerber 文件用途");
        out << "%TF.FileFunction," << fileFunction << "*%\n";
        out << (fileFunction.rfind("Soldermask,", 0) == 0 ? "%TF.FilePolarity,Negative*%\n"
                                                         : "%TF.FilePolarity,Positive*%\n");
        out << "%TF.Part,Single*%\n";
    }
    out << "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\nG75*\nG01*\n";
    Writer w{out};
    dfm::Job job;
    if (!layer.valid()) {
        w.region(dfm::profile(v, step, job), true);
    } else {
        auto l = v.find<LayerDefinition>(layer);
        auto refs = v.by_layer(step, layer);
        require(l && l->valid && refs && !refs->empty(), "图层无效或为空");
        const bool reverse = l->polarity == Polarity::Negative;
        require(!reverse || l->matrix_type == LayerType::PowerGround || l->matrix_type == LayerType::Signal ||
                l->matrix_type == LayerType::Mixed, "非铜负片的作用范围未确认");
        auto &missing = def->incomplete_layers;
        require(std::find(missing.begin(), missing.end(), l->name) == missing.end(), "源图层解析不完整");
        auto ordered = *refs;
        auto order = [&](EntityRef r) { return dfm::featureHeader(v,r).draw_order; };
        std::stable_sort(ordered.begin(), ordered.end(), [&](auto a, auto b) { return order(a) < order(b); });
        if (std::any_of(ordered.begin(), ordered.end(), [&](auto r) {
            return dfm::featureHeader(v,r).polarity == Polarity::Negative;
        })) {
            DrawOrder last = -1;
            for (auto r : ordered) {
                require(order(r) > last, "负曝光顺序不明确");
                last = order(r);
            }
        }
        // Negative copper is the complement of the finished image within the
        // board, including its cutouts. Batch only adjacent equal exposures.
        ::db::Region film, batch;
        bool clear = false;
        auto flush = [&] {
            if (batch.empty()) return;
            batch.merge();
            if (clear) film -= batch;
            else film += batch;
            batch.clear();
        };
        for (auto r : ordered) {
            try {
                if (!reverse) {
                    w.feature(v, r, job);
                    continue;
                }
                bool next = dfm::featureHeader(v, r).polarity == Polarity::Negative;
                if (clear != next) flush();
                clear = next;
                auto part = dfm::featureShape(v, r, job);
                if (part.empty()) ++w.zeroApertures;
                else batch += part;
            }
            catch (const std::exception &e) {
                throw std::runtime_error(l->name + " #" + r.id.to_string() + " " + e.what());
            }
        }
        if (reverse) {
            flush();
            auto copper = dfm::profile(v, step, job) - film;
            copper.merge();
            w.region(copper, false);
        }
    }
    if (w.zeroApertures)
        out << "G04 Zero-area ODB features: " << w.zeroApertures << "*\n";
    out << "M02*\n";
    require(out.good(), "Gerber 写入失败");
}
} // namespace easydrc::io
