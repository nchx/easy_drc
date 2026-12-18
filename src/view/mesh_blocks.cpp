#include "mesh_blocks.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace easydrc::view {
namespace {
// Median BVH in preorder. Every subtree is one contiguous draw range. Splitting
// only between triangles avoids interpolation changes at tile boundaries.
constexpr size_t minimumTriangles = 256;
constexpr size_t leafTriangles = 48;
struct Triangle {
    uint32_t first;
    float left, bottom, right, top;
};
uint32_t build(std::vector<MeshBlock>& tree, std::vector<Triangle>& triangles,
               uint32_t begin, uint32_t end) {
    const auto id = uint32_t(tree.size());
    auto b = triangles[begin];
    for (auto i=begin+1; i<end; ++i) {
        const auto& t = triangles[i];
        b.left = std::min(b.left,t.left);
        b.bottom = std::min(b.bottom,t.bottom);
        b.right = std::max(b.right,t.right);
        b.top = std::max(b.top,t.top);
    }
    tree.push_back({b.left,b.bottom,b.right,b.top,3*begin,3*(end-begin),0});
    if (end-begin > leafTriangles) {
        const auto mid = begin+(end-begin)/2;
        const bool horizontal = b.right-b.left >= b.top-b.bottom;
        std::nth_element(triangles.begin()+begin,triangles.begin()+mid,triangles.begin()+end,
            [horizontal](const Triangle& a, const Triangle& b) {
                return horizontal ? a.left+a.right < b.left+b.right : a.bottom+a.top < b.bottom+b.top;
            });
        build(tree,triangles,begin,mid);
        build(tree,triangles,mid,end);
    }
    tree[id].next = uint32_t(tree.size());
    return id;
}

template<class T, class Position>
void partition(std::vector<MeshBlock>& tree, std::vector<T>& stream, Position position) {
    tree.clear();
    if (stream.size() < 3*minimumTriangles || stream.size()>std::numeric_limits<uint32_t>::max()) return;
    std::vector<Triangle> triangles;
    triangles.reserve(stream.size()/3);
    for (size_t i=0; i+2<stream.size(); i+=3) {
        const auto a=position(stream[i]), b=position(stream[i+1]), c=position(stream[i+2]);
        triangles.push_back({uint32_t(i),std::min({a[0],b[0],c[0]}),std::min({a[1],b[1],c[1]}),
                             std::max({a[0],b[0],c[0]}),std::max({a[1],b[1],c[1]})});
    }
    build(tree,triangles,0,uint32_t(triangles.size()));
    std::vector<T> sorted;
    sorted.reserve(stream.size());
    for (const auto& t : triangles)
        sorted.insert(sorted.end(),stream.begin()+t.first,stream.begin()+t.first+3);
    stream.swap(sorted);
}
} // namespace

void partitionMesh(Mesh& mesh) {
    partition(mesh.interiorBlocks,mesh.indices,[&](uint32_t i){ return mesh.vertices[i]; });
    partition(mesh.curveBlocks,mesh.curves,[](const CurveVertex& v){ return v.position; });
}

LocalView localView(const Instance& instance, double x, double y, double hw, double hh) {
    // Invert the exact order used by primitive.vert and curve.vert.
    x -= instance.ax;
    y -= instance.ay;
    if (instance.mirror) y = -y;
    const double c = std::cos(double(instance.angle))/instance.bx;
    const double s = std::sin(double(instance.angle))/instance.bx;
    const double u = c*x+s*y, v = c*y-s*x;
    const double pad = 32*std::numeric_limits<float>::epsilon()*(1+std::abs(u)+std::abs(v)+hw+hh);
    const double du = std::abs(c)*hw+std::abs(s)*hh+pad;
    const double dv = std::abs(s)*hw+std::abs(c)*hh+pad;
    return {u-du,v-dv,u+du,v+dv};
}

void BlockRanges::append(uint32_t first, uint32_t count) {
    if (!count) return;
    if (size && (size == ranges.size() || ranges[size-1].first+ranges[size-1].count == first)) {
        auto& last = ranges[size-1];
        last.count = first+count-last.first;
    } else ranges[size++] = {first,count};
}

// Only span gaps within one stream of one draw. The gap contains culled
// triangles, so this trades vertex work for fewer driver calls without
// changing exposure order, blending, or which visible triangles are covered.
void BlockRanges::coalesce(uint32_t triangleBudget) {
    if (size < 2) return;
    size_t end = 0;
    for (size_t i=1; i<size; ++i) {
        auto& last = ranges[end];
        const auto next = ranges[i];
        const uint32_t gap = (next.first-last.first-last.count)/3;
        if (gap <= triangleBudget)
            last.count = next.first+next.count-last.first;
        else
            ranges[++end] = next;
    }
    size = end+1;
}

void BlockRanges::optimize(double halfWidth, bool curve) {
    if (size<2) return;
    // Price the skipped work in vertex/index bytes. A patch fetches three
    // 24-byte vertices. Indexed fill shares vertices across neighbouring faces.
    const uint32_t cost = curve ? 72 : 28;
    const auto callBytes = uint32_t(std::clamp(halfWidth*21504.,7168.,114688.));
    uint32_t useful = 0;
    for (size_t i=0; i<size; ++i) useful += ranges[i].count/3;
    // Merge cheapest gaps first. Bound total invisible work even with many
    // discontinuities. Never cross streams, instances or exposure boundaries.
    uint32_t credit = std::min<uint32_t>(callBytes*2/cost,256+useful);
    while (size>1) {
        uint32_t gap = std::numeric_limits<uint32_t>::max();
        size_t best = 0;
        for (size_t i=1; i<size; ++i) {
            const auto skip = (ranges[i].first-ranges[i-1].first-ranges[i-1].count)/3;
            if (skip<gap) { gap=skip; best=i; }
        }
        if (gap>credit || gap>callBytes/cost) break;
        auto& prev=ranges[best-1];
        prev.count=ranges[best].first+ranges[best].count-prev.first;
        credit-=gap;
        for (size_t j=best+1; j<size; ++j) ranges[j-1]=ranges[j];
        --size;
    }
}

BlockRanges selectBlocks(const std::vector<MeshBlock>& tree, uint32_t count, const LocalView& v) {
    BlockRanges ranges;
    if (tree.empty()) ranges.append(0,count);
    for (size_t i=0; i<tree.size();) {
        const auto& b = tree[i];
        if (b.right<v.left || b.left>v.right || b.top<v.bottom || b.bottom>v.top) {
            i = b.next;
        } else if (b.next==i+1 || (b.left>=v.left && b.right<=v.right && b.bottom>=v.bottom && b.top<=v.top)) {
            ranges.append(b.first,b.count);
            i = b.next;
        } else ++i;
    }
    return ranges;
}
} // namespace easydrc::view
