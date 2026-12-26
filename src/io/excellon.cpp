#include "excellon.hpp"
#include "dfm/ops/geometry.hpp"
#include <algorithm>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace easydrc::io {
using namespace easydrc::db;
namespace {
std::string folded(std::string s) {
    for (auto &c : s) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
    return s;
}
std::string mm(int64_t nm) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    if (nm < 0) out << '-';
    nm = std::abs(nm);
    out << nm / 1000000 << '.' << std::setfill('0') << std::setw(6) << nm % 1000000;
    return out.str();
}
std::string xy(Point p) {
    static_assert(kUnitsPerMm == 500000);
    return "X" + mm(2LL*p.x()) + "Y" + mm(2LL*p.y());
}
} // namespace

std::vector<DrillFile> drillFiles(const std::vector<Drill> &drills, const std::vector<std::string> &copper,
                                  const std::map<SourceLocator, Edge> &sourceSlots) {
    using Group = std::tuple<Plating,int,int>;
    std::map<Group, std::map<int64_t, std::vector<Edge>>> groups;
    std::map<std::string,int> layer;
    for (size_t i = 0; i < copper.size(); ++i)
        if (copper[i].empty() || !layer.emplace(folded(copper[i]), int(i)+1).second)
            throw std::runtime_error("铜层名称缺失或重复");
    std::set<std::tuple<int,int,Coord,Coord,Coord,Coord>> axes;
    for (const auto &d : drills) {
        auto fail = [&](const std::string &why) {
            throw std::runtime_error("Drill #" + d.header.id.to_string() + " " + xy(d.location) + " " + why);
        };
        if (d.plating == Plating::Unknown) fail("镀孔属性未知或冲突");
        if (!d.span_confirmed || d.kind == DrillKind::Unknown) fail("孔类型或起止层未确认");
        auto start = layer.find(folded(d.start_layer)), end = layer.find(folded(d.end_layer));
        if (start == layer.end() || end == layer.end() || start == end) fail("无效起止层");
        int a = std::min(start->second, end->second), b = std::max(start->second, end->second);
        bool top = a == 1, bot = b == int(copper.size());
        bool slot = d.kind == DrillKind::Slot;
        auto expected = top && bot ? DrillKind::Through : top || bot ? DrillKind::Blind : DrillKind::Buried;
        if (!slot && d.kind != expected) fail("孔类型与铜层跨度不符");
        if ((!top || !bot) && (slot || d.plating == Plating::Unplated)) fail("需要独立的控深加工说明");
        auto shape = dfm::drillShape(d);
        Point p = shape.axis.p1(), q = shape.axis.p2();
        // An odd number of DBUs between endpoints puts the midpoint off grid.
        // Preserve the stored endpoints if the physical slot still agrees.
        auto it = sourceSlots.find(d.header.source);
        if (slot && it != sourceSlots.end()) {
            auto near = [](Point x, Point y) {
                return std::abs(int64_t(x.x()) - y.x()) <= 1 && std::abs(int64_t(x.y()) - y.y()) <= 1;
            };
            auto u = it->second.p1(), v = it->second.p2();
            if (!(near(p,u) && near(q,v)) && !(near(p,v) && near(q,u))) fail("槽中心线与加工记录不一致");
            p = u;
            q = v;
        }
        if (slot && p == q) fail("槽中心线退化");
        if (q < p) std::swap(p,q);
        if (!axes.emplace(a,b,p.x(),p.y(),q.x(),q.y()).second) fail("同跨度重复或冲突的孔槽");
        auto diameter = std::llround((slot ? d.slot_width_mm : d.diameter_mm)*1e6);
        if (diameter <= 0) fail("无效成品孔径");
        groups[{d.plating,a,b}][diameter].emplace_back(p,q);
    }
    std::vector<DrillFile> result;
    for (auto &[key, tools] : groups) {
        auto [plating,a,b] = key;
        std::string type = plating == Plating::Plated ? "PTH" : "NPTH";
        DrillFile f;
        f.from = a; f.to = b; f.plating = plating;
        f.name = type + "-L" + std::to_string(a) + "-L" + std::to_string(b) + ".drl";
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "M48\n;" << type << " L" << a << "-L" << b << " FINISHED SIZES\nMETRIC\n";
        int tool = 0;
        for (auto &[diameter, hits] : tools)
            out << 'T' << std::setw(2) << std::setfill('0') << ++tool << 'C' << mm(diameter) << '\n';
        out << "%\nG90\nG05\n";
        tool = 0;
        for (auto &[diameter, hits] : tools) {
            out << 'T' << std::setw(2) << ++tool << '\n';
            for (const auto &e : hits) {
                out << xy(e.p1());
                if (e.p1() != e.p2()) {
                    out << "G85" << xy(e.p2()) << "\nG05";
                    ++f.slots;
                } else ++f.holes;
                out << '\n';
            }
        }
        out << "M30\n";
        f.contents = out.str();
        result.push_back(std::move(f));
    }
    return result;
}
} // namespace easydrc::io
