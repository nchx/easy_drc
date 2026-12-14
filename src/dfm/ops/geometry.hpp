#pragma once
#include "dfm/dfm.hpp"
#include "dbRegion.h"
namespace easydrc::dfm {
namespace kl = ::db;
constexpr double chord = .001, error = 2 * (chord + 3 * kQ_MM) + 1e-6;
struct Cancelled {};
inline void check(const Job &job) {
    if (job.cancel)
        throw Cancelled{};
}
struct Object {
    Evidence evidence;
    kl::Region shape;
    Box box;
    std::string net;
    int smd = 0;
};
struct Material {
    std::vector<Object> objects;
    std::string issue;
    Evidence source;
};
Material resolve(const ReadView &, EntityId, EntityId, const Job &);
kl::Region profile(const ReadView &, EntityId, const Job &);
kl::Region hole(const Drill &);
Finding distance(const kl::Region &, const kl::Region &, bool, const Job &);
using Emit = std::function<void(Finding)>;
void gaps(const kl::Region &, const Material &, double, const Job &, Stat &, const Emit &);
void mergeGapMarkers(const std::vector<Polygon> &, Coord cellWidth, const Job &, GapMerge, GapStats &, kl::Region &);
class Index {
    struct Node {
        Box box;
        int left = -1, right = -1;
        size_t item = 0;
    };
    std::vector<Node> nodes;
    int build(std::vector<std::pair<Box, size_t>> &, size_t, size_t);
    void visit(int, const Box &, const std::function<void(size_t)> &) const;

  public:
    explicit Index(std::vector<std::pair<Box, size_t>>);
    void query(const Box &b, const std::function<void(size_t)> &f) const {
        if (!nodes.empty())
            visit(0, b, f);
    }
};
} // namespace easydrc::dfm
