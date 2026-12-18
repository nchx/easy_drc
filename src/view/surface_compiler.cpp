#include "surface_compiler.hpp"

#include <dbPolygonTools.h>
#include <dbPolygonGenerators.h>
#include <dbRegion.h>
#include <QPointF>
#include <algorithm>

namespace easydrc::view {
namespace {
// The interior below is already normalized by assign_hull/insert_hole.
// Consume each trapezoid immediately in the same order as SimplePolygonContainer.
class InteriorSink final : public ::db::SimplePolygonSink {
    Mesh& mesh;
    double unit;
public:
    InteriorSink(Mesh& output, double scale) : mesh(output), unit(scale) {}
    void put(const ::db::SimplePolygon& part) override {
        const auto base=uint32_t(mesh.vertices.size());
        for (auto it=part.begin_hull(); it!=part.end_hull(); ++it)
            mesh.vertices.push_back({float((*it).x()*unit),float((*it).y()*unit)});
        for (auto i=base+2; i<mesh.vertices.size(); ++i)
            mesh.indices.insert(mesh.indices.end(),{base,i-1,i});
    }
};

using P = QPointF;
P point(db::Point p) { return {db::coord_to_mm(p.x()), db::coord_to_mm(p.y())}; }
double cross(P a, P b) { return a.x()*b.y()-a.y()*b.x(); }
P normal(P d) { return {-d.y(), d.x()}; }

// The circular segment is contained in the triangle (a, tangent intersection, b).
// Parameterize by endpoints and sweep so both ends stay welded after ODB rounding.
struct Piece {
    P a, b, tip;
    double sweep;
    bool convex, fallback = false;
    double left, right, bottom, top;
    Piece(P from, P to, double angle, bool add)
        : a(from), b(to), tip((a+b)*0.5-normal(b-a)*(0.5*std::tan(angle*0.5))),
          sweep(angle), convex(add), left(std::min({a.x(),b.x(),tip.x()})),
          right(std::max({a.x(),b.x(),tip.x()})), bottom(std::min({a.y(),b.y(),tip.y()})),
          top(std::max({a.y(),b.y(),tip.y()})) {}
    P middle() const { return (a+b)*0.5-normal(b-a)*(0.5*std::tan(sweep*0.25)); }
};

// Separating axes of two convex hulls. Shared endpoints/edges have zero area.
bool separates(const Piece& p, const Piece& q) {
    auto axis = [&](P a, P b) {
        const auto d = b-a;
        const double x = cross(d,q.a-a), y = cross(d,q.b-a), z = cross(d,q.tip-a);
        if (!p.sweep) return std::min({x,y,z}) >= 0 || std::max({x,y,z}) <= 0;
        return p.sweep > 0 ? std::max({x,y,z}) <= 0 : std::min({x,y,z}) >= 0;
    };
    if (!p.sweep) return axis(p.a,p.b);
    return axis(p.a,p.tip) || axis(p.tip,p.b) || axis(p.b,p.a);
}

using Rings = std::vector<std::vector<Piece>>;
void resolveOverlaps(Rings& rings) {
    for (int pass=0; pass<=3; ++pass) {
        std::vector<Piece*> sorted;
        for (auto& ring : rings)
            for (auto& piece : ring) sorted.push_back(&piece);
        std::sort(sorted.begin(), sorted.end(), [](auto a, auto b) { return a->left < b->left; });
        bool overlap = false;
        for (size_t i=0; i<sorted.size(); ++i) {
            auto& p = *sorted[i];
            for (size_t j=i+1; j<sorted.size() && sorted[j]->left <= p.right; ++j) {
                auto& q = *sorted[j];
                if ((!p.sweep && !q.sweep) || q.bottom > p.top || q.top < p.bottom ||
                    separates(p,q) || separates(q,p)) continue;
                if (p.sweep) p.fallback = true;
                if (q.sweep) q.fallback = true;
                overlap = true;
            }
        }
        if (!overlap || pass==3) break;
        for (auto& ring : rings) {
            std::vector<Piece> next;
            for (const auto& p : ring) {
                if (!p.fallback) next.push_back(p);
                else {
                    next.emplace_back(p.a,p.middle(),p.sweep/2,p.convex);
                    next.emplace_back(p.middle(),p.b,p.sweep/2,p.convex);
                }
            }
            ring.swap(next);
        }
    }
}

std::vector<Piece> splitRing(const db::Contour& ring, P origin, bool hole, bool reserve=false) {
    std::vector<Piece> out;
    if (reserve) out.reserve(std::max<size_t>(4,ring.size()));
    double twiceArea = 0;
    for (const auto& part : ring) {
        if (const auto* line = std::get_if<db::Edge>(&part)) {
            P a = point(line->p1())-origin, b = point(line->p2())-origin;
            twiceArea += cross(a,b);
            if (a != b) out.emplace_back(a,b,0,false);
            continue;
        }
        const auto& arc = std::get<db::Arc>(part);
        const auto [start,t] = arc.angles();
        const int n = int(std::ceil(std::abs(t)/(db::kPi/2)));
        const P center = point(arc.center)-origin;
        const double r = arc.radius()*db::kQ_MM;
        P a = point(arc.start)-origin;
        for (int i=1; i<=n; ++i) {
            const double angle = start+t*i/n;
            const P b = i==n ? point(arc.end)-origin : center+r*P(std::cos(angle),std::sin(angle));
            const double s = t/n;
            twiceArea += cross(a,b) + r*r*(s-std::sin(s));
            if (a != b) out.emplace_back(a,b,s,false);
            a = b;
        }
    }
    for (auto& p : out) p.convex = ((p.sweep>0) == (twiceArea>0)) != hole;
    return out;
}

void flatten(std::vector<db::Point>& points, const Piece& p, double tol, double unit, int depth=0) {
    const auto mid = p.middle();
    if (depth < 13 && (mid-(p.a+p.b)*0.5).manhattanLength() > tol) {
        flatten(points, Piece(p.a,mid,p.sweep/2,false), tol, unit, depth+1);
        flatten(points, Piece(mid,p.b,p.sweep/2,false), tol, unit, depth+1);
    } else {
        points.emplace_back(db::rounded_coord(p.a.x()/unit),db::rounded_coord(p.a.y()/unit));
    }
}
} // namespace

Mesh compileSurface(const db::OutlineBlock& outline, double tolerance, bool fast) {
    Mesh mesh;
    mesh.tolerance = tolerance;
    const auto box = outline.bbox();
    const P origin = point(box.p1());
    // A local integer grid keeps the KLayout sweep within its 32-bit coordinate range.
    const double extent = std::max((double(box.right())-box.left()),(double(box.top())-box.bottom()))*db::kQ_MM;
    const double unit = std::max(1e-7, extent/5e8);
    auto grid = [unit](P p) { return db::Point(db::rounded_coord(p.x()/unit),db::rounded_coord(p.y()/unit)); };
    auto vertex = [unit](db::Point p) { return Vertex{float(p.x()*unit),float(p.y()*unit)}; };
    for (const auto& island : outline.islands()) {
        Rings rings;
        if (fast) {
            rings.reserve(1+island.holes.size());
            rings.push_back(splitRing(island.outer,origin,false,true));
        } else rings=Rings{splitRing(island.outer,origin,false)};
        for (const auto& hole : island.holes) rings.push_back(splitRing(hole,origin,true,fast));
        // A pair of straight segments never triggers patch overlap handling.
        if (!fast || std::any_of(rings.begin(),rings.end(),[](const auto& ring) {
                return std::any_of(ring.begin(),ring.end(),[](const Piece& p){return p.sweep!=0;});
            })) resolveOverlaps(rings);
        db::Polygon interior;
        for (size_t i=0; i<rings.size(); ++i) {
            std::vector<db::Point> path;
            if (fast) path.reserve(rings[i].size());
            for (const auto& p : rings[i]) {
                const auto a = grid(p.a);
                if (fast && !p.sweep) { path.push_back(a); continue; }
                const auto b = grid(p.b), c = grid(p.tip);
                if (p.fallback || (p.sweep && (a==b || a==c || c==b))) {
                    mesh.adaptive = true;
                    flatten(path,p,std::max(tolerance,unit),unit);
                    continue;
                }
                path.push_back(a);
                if (!p.sweep) continue;
                if (!p.convex) path.push_back(c);
                const float w = float(std::cos(p.sweep/2)*(p.convex ? 1 : -1));
                mesh.curves.push_back({vertex(a),1,0,0,w});
                mesh.curves.push_back({vertex(c),0,1,0,w});
                mesh.curves.push_back({vertex(b),0,0,1,w});
            }
            path.erase(std::unique(path.begin(),path.end()),path.end());
            if (path.size()<3) continue;
            if (i==0) interior.assign_hull(path.begin(),path.end());
            else interior.insert_hole(path.begin(),path.end());
        }
        if (interior.is_empty()) continue;
        if (fast) {
            InteriorSink sink(mesh,unit);
            ::db::decompose_trapezoids(interior,::db::TD_simple,sink);
        } else appendMesh(mesh,interior,0,0,unit);
    }
    return mesh;
}

Mesh sweepArc(const db::Arc& arc, const std::vector<db::Polygon>& brush, double tolerance) {
    Mesh mesh;
    mesh.tolerance = tolerance;
    mesh.adaptive = true;
    const double step = std::abs(arc.angles().second)/(4*db::kMaxSegments);
    const double budget = 2*arc.radius()*db::kQ_MM*std::pow(std::sin(step),2);
    const auto points = db::tessellate_arc(arc,std::max(tolerance,budget*1.000001));
    ::db::Region swept;
    for (size_t i=1; i<points.size(); ++i) {
        if (points[i]==points[i-1]) continue;
        for (const auto& poly : brush)
            swept.insert(::db::minkowski_sum(poly, db::Edge(points[i-1],points[i])));
    }
    const auto center = point(arc.center);
    for (auto it=swept.begin_merged(); !it.at_end(); ++it)
        appendMesh(mesh,*it,center.x(),center.y());
    return mesh;
}
} // namespace easydrc::view
