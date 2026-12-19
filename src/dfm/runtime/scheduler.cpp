#include "scheduler.hpp"
#include <taskflow/taskflow.hpp>
#include <algorithm>
#include <atomic>
#include <thread>

namespace easydrc::dfm {
struct Scheduler::Impl {
    tf::Executor executor;
    explicit Impl(unsigned n) : executor(n) {}
};
Scheduler::Scheduler(unsigned requested) {
    const auto count = std::clamp(requested ? requested : std::thread::hardware_concurrency(), 1u, 16u);
    if (count > 1)
        impl = std::make_unique<Impl>(count);
}
Scheduler::~Scheduler() = default;
unsigned Scheduler::workers() const {
    return impl ? unsigned(impl->executor.num_workers()) : 1;
}

void Scheduler::parallel(size_t count, const std::function<void(size_t)> &work, unsigned concurrency) {
    const auto lanes = std::min<size_t>(count, concurrency ? std::min(concurrency, workers()) : workers());
    if (lanes <= 1) {
        for (size_t i = 0; i < count; ++i)
            work(i);
        return;
    }
    // Bound the task graph even when a layer contains thousands of small groups.
    std::atomic_size_t next{0};
    tf::Taskflow flow;
    for (size_t lane = 0; lane < lanes; ++lane) {
        flow.emplace([&] {
            try {
                for (;;) {
                    auto i = next.fetch_add(1, std::memory_order_relaxed);
                    if (i >= count)
                        break;
                    work(i);
                }
            } catch (...) {
                next.store(count, std::memory_order_relaxed);
                throw;
            }
        });
    }
    auto &executor = impl->executor;
    // A worker waiting for a nested marker merge also runs queued tasks.
    if (executor.this_worker_id() >= 0)
        executor.corun(flow);
    else
        executor.run(flow).get();
}
} // namespace easydrc::dfm
