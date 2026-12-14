#include "geometry.hpp"
#include <algorithm>
#include <chrono>
#include <future>
#include <numeric>
#include <system_error>
#include <thread>
#include <unordered_map>

namespace easydrc::dfm {
namespace {
using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Components {
    std::vector<size_t> parent, sizes;
    explicit Components(size_t n) : parent(n), sizes(n, 1) {
        std::iota(parent.begin(), parent.end(), size_t{0});
    }
    size_t root(size_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    }
    void join(size_t a, size_t b) {
        a = root(a);
        b = root(b);
        if (a == b)
            return;
        if (sizes[a] < sizes[b])
            std::swap(a, b);
        parent[b] = a;
        sizes[a] += sizes[b];
    }
};

struct GroupWork {
    std::vector<size_t> indices;
    std::vector<Polygon> merged;
    double mergeMs = 0;
};

// Grid cells only identify independent sets of polygons. They never replace
// the actual geometry, split a long marker, or determine witness membership.
std::vector<GroupWork> partition(const std::vector<Polygon> &polys, Coord width, const Job &job, GapStats &stats) {
    const size_t n = polys.size();
    Components sets(n);
    std::unordered_map<uint64_t, size_t> first;
    auto cell = [width](int64_t x) { return x / width - (x % width < 0); };
    // Bound temporary storage and work even for extremely long parallel edges.
    const size_t maxVisits = std::min<size_t>(16 * n + 1024, 4'000'000);
    first.reserve(std::min(n, maxVisits));
    for (size_t i = 0; i < n; ++i) {
        check(job);
        const auto box = polys[i].box();
        if (box.empty()) {
            stats.fallback = "empty-marker";
            return {};
        }
        // Include a grid unit on both sides for integer intersection rounding.
        const auto x0 = cell(int64_t(box.left()) - 1), x1 = cell(int64_t(box.right()) + 1);
        const auto y0 = cell(int64_t(box.bottom()) - 1), y1 = cell(int64_t(box.top()) + 1);
        if (x1 - x0 >= 4096 || y1 - y0 >= 4096 ||
            size_t((x1 - x0 + 1) * (y1 - y0 + 1)) > std::min<size_t>(4096, maxVisits - stats.cellVisits)) {
            stats.fallback = "grid-budget";
            return {};
        }
        for (auto x = x0; x <= x1; ++x)
            for (auto y = y0; y <= y1; ++y) {
                ++stats.cellVisits;
                auto key = (uint64_t(uint32_t(x)) << 32) | uint32_t(y);
                auto [it, added] = first.try_emplace(key, i);
                if (!added)
                    sets.join(i, it->second);
            }
    }

    std::vector<GroupWork> groups;
    std::vector<size_t> slot(n, n);
    for (size_t i = 0; i < n; ++i) {
        check(job);
        auto r = sets.root(i);
        if (slot[r] == n) {
            slot[r] = groups.size();
            groups.emplace_back().indices.reserve(sets.sizes[r]);
            stats.largestGroup = std::max(stats.largestGroup, sets.sizes[r]);
        }
        groups[slot[r]].indices.push_back(i);
    }
    stats.groups = groups.size();
    if (groups.size() == 1 || stats.largestGroup > n * 9 / 10) {
        stats.fallback = "dominant-group";
        return {};
    }
    return groups;
}

void mergeGroups(std::vector<GroupWork> &groups, const std::vector<Polygon> &polys, const Job &job, GapStats &stats) {
    // Schedule expensive groups first, but gather in original candidate order.
    std::vector<size_t> order(groups.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t i, size_t j) {
        return groups[i].indices.size() > groups[j].indices.size();
    });
    const unsigned requested = job.gap.workers ? job.gap.workers : std::max(1u, std::thread::hardware_concurrency());
    stats.workers = unsigned(std::min<size_t>({groups.size(), requested, 4}));
    std::atomic_size_t next{0};
    auto worker = [&] {
        try {
            for (;;) {
                check(job);
                auto i = next.fetch_add(1);
                if (i >= order.size())
                    break;
                auto &g = groups[order[i]];
                kl::Region local;
                local.reserve(g.indices.size());
                for (auto id : g.indices) {
                    check(job);
                    local.insert(polys[id]);
                }
                auto start = Clock::now();
                local.merge(true);
                g.mergeMs = msSince(start);
                check(job);
                for (auto p = local.begin(); !p.at_end(); ++p)
                    g.merged.emplace_back(*p);
            }
        } catch (...) {
            next.store(order.size());
            throw;
        }
    };
    // Futures join on unwinding too. No subtask acquires a ReadView, writes
    // stats, or accesses a Region belonging to another thread.
    std::vector<std::future<void>> jobs;
    for (unsigned i = 1; i < stats.workers; ++i) {
        try {
            jobs.push_back(std::async(std::launch::async, worker));
        } catch (const std::system_error &ex) {
            if (ex.code() != std::errc::resource_unavailable_try_again)
                throw;
            // The caller and any already launched workers can drain the queue.
            stats.workers = i;
            break;
        }
    }
    worker();
    for (auto &f : jobs)
        f.get();
}
} // namespace

void mergeGapMarkers(const std::vector<Polygon> &polys, Coord cellWidth, const Job &job, GapMerge mode,
                     GapStats &stats, kl::Region &out) {
    check(job);
    auto start = Clock::now();
    std::vector<GroupWork> groups;
    if (cellWidth <= 0)
        stats.fallback = "invalid-grid";
    else if (mode == GapMerge::Auto && polys.size() < 4096)
        stats.fallback = "small-input";
    else if (mode != GapMerge::Global)
        groups = partition(polys, cellWidth, job, stats);
    stats.groupMs = msSince(start);
    start = Clock::now();
    if (groups.empty()) {
        stats.workers = 1;
        out.reserve(polys.size());
        for (auto &p : polys) {
            check(job);
            out.insert(p);
        }
        check(job);
        auto before = Clock::now();
        out.merge(true);
        stats.longestMergeMs = msSince(before);
    } else {
        mergeGroups(groups, polys, job, stats);
        out.set_min_coherence(true);
        for (auto &g : groups) {
            check(job);
            stats.longestMergeMs = std::max(stats.longestMergeMs, g.mergeMs);
            for (auto &p : g.merged)
                out.insert(p);
        }
    }
    stats.mergeMs = msSince(start);
    check(job);
}
} // namespace easydrc::dfm
