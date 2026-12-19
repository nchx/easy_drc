#pragma once
#include <cstddef>
#include <functional>
#include <memory>

namespace easydrc::dfm {
class Scheduler {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    explicit Scheduler(unsigned requested);
    ~Scheduler();
    unsigned workers() const;
    // At most concurrency items are active. Nested calls share the same executor.
    void parallel(size_t count, const std::function<void(size_t)> &work, unsigned concurrency = 0);
};
} // namespace easydrc::dfm
