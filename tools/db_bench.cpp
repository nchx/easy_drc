// ============================================================================
// easydrc_db_bench — 存储内核基准（测试方案 §4 的简化可复现版本）
//
// 用法：easydrc_db_bench [行数，默认 200000] [--transactions]
// 输出：插入、全扫描、随机读、随机删除补回的吞吐与内存计数。
// 说明：单线程、Release；用于比较块大小/布局，不替代正式验收记录。
// ============================================================================
#include "db/document.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string_view>
#include <vector>

using namespace easydrc;
namespace edb = easydrc::db;

namespace {
double millis(std::chrono::steady_clock::time_point begin) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
}
void report_latency(const char* name, std::vector<double>& samples) {
    std::sort(samples.begin(), samples.end());
    std::cout << name << "_p50_us=" << samples[samples.size() / 2] * 1000.0
              << " p95_us=" << samples[samples.size() * 95 / 100] * 1000.0 << '\n';
}

bool bench_transactions(std::shared_ptr<edb::Store> store) {
    edb::PcbDocument document;
    const auto build = std::chrono::steady_clock::now();
    if (!document.adopt(std::move(store), {}, {}).ok)
        return false;
    std::cout << "transaction_index_build_ms=" << millis(build) << '\n';
    std::vector<edb::LineStroke> targets;
    {
        const auto view = document.read();
        const auto* ids = view.by_type(edb::EntityType::LineStroke);
        if (!ids || ids->empty())
            return false;
        for (size_t i = 0; i < std::min<size_t>(ids->size(), 500); ++i)
            targets.push_back(*view.find<edb::LineStroke>((*ids)[i]));
    }
    std::vector<double> edits, undos, redos, batches;
    for (auto& target : targets) {
        target.width_mm += 0.05;
        auto begin = std::chrono::steady_clock::now();
        if (!document.modify(target).ok)
            return false;
        edits.push_back(millis(begin));
    }
    for (size_t i = 0; i < targets.size(); ++i) {
        auto begin = std::chrono::steady_clock::now();
        if (!document.undo().ok)
            return false;
        undos.push_back(millis(begin));
    }
    for (size_t i = 0; i < targets.size(); ++i) {
        auto begin = std::chrono::steady_clock::now();
        if (!document.redo().ok)
            return false;
        redos.push_back(millis(begin));
    }
    for (size_t i = 0; i < 40; ++i) {
        std::vector<edb::ChangeEntry> entries;
        for (size_t j = 0; j < std::min<size_t>(100, targets.size()); ++j) {
            auto& target = targets[j];
            target.width_mm += 0.001;
            edb::ChangeEntry entry;
            entry.op = edb::ChangeEntry::Op::Modify;
            entry.type = target.header.type;
            entry.id = target.header.id;
            entry.after = target;
            entries.push_back(std::move(entry));
        }
        auto key = edb::OperationKey{"bench", "bench", "bench", std::to_string(i)};
        const auto revision = document.current_revision();
        auto begin = std::chrono::steady_clock::now();
        if (!document.commit(revision, key, "bench", std::move(entries)).ok)
            return false;
        batches.push_back(millis(begin));
    }
    report_latency("commit", edits);
    report_latency("undo", undos);
    report_latency("redo", redos);
    report_latency("batch_up_to_100", batches);
    std::cout << "history_bytes=" << document.history_bytes() << '\n';
    return true;
}

} // namespace

int main(int argc, char** argv) {
    size_t count = 200000;
    if (argc > 1)
        count = static_cast<size_t>(std::strtoull(argv[1], nullptr, 10));
    if (count == 0)
        count = 200000;

    auto owner = std::make_shared<edb::Store>();
    auto& store = *owner;
    std::vector<edb::EntityId> ids;
    ids.reserve(count);

    auto begin = std::chrono::steady_clock::now();
    for (size_t i = 0; i < count; ++i) {
        edb::LineStroke line;
        line.header.type = edb::EntityType::LineStroke;
        line.seg = edb::Edge{edb::Point{static_cast<edb::Coord>(i % 1000000), 0},
                                     edb::Point{static_cast<edb::Coord>(i % 1000000) + 1000, 1000}};
        line.width_mm = 0.1;
        const auto id = store.allocate(edb::EntityType::LineStroke);
        line.header.id = id;
        if (!store.insert_at(id, edb::EntityPayload{line}))
            return 1;
        ids.push_back(id);
    }
    const double insert_ms = millis(begin);

    begin = std::chrono::steady_clock::now();
    int64_t checksum = 0;
    size_t scanned = 0;
    store.for_each([&](edb::EntityPayloadRef ref) {
        std::visit([&](const auto& wrapped) {
            const auto& value = wrapped.get();
            using U = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<U, edb::LineStroke>) {
                checksum += value.seg.p1().x() + value.seg.p2().y();
                ++scanned;
            }
        },
                   ref);
    });
    const double scan_ms = millis(begin);

    std::mt19937_64 rng(20241208);
    begin = std::chrono::steady_clock::now();
    int64_t read_checksum = 0;
    const size_t reads = std::min<size_t>(count, 1000000);
    for (size_t i = 0; i < reads; ++i) {
        const auto& id = ids[rng() % ids.size()];
        const auto* line = store.find<edb::LineStroke>(id);
        if (!line)
            return 1;
        read_checksum += line->seg.p1().x();
    }
    const double read_ms = millis(begin);

    const size_t deletes = ids.size() * 3 / 10;
    begin = std::chrono::steady_clock::now();
    for (size_t i = 0; i < deletes; ++i) {
        const auto index = rng() % ids.size();
        if (ids[index].valid() && store.find<edb::LineStroke>(ids[index])) {
            if (!store.erase(ids[index], edb::EntityType::LineStroke))
                return 1;
        }
    }
    for (size_t i = 0; i < deletes; ++i) {
        edb::LineStroke line;
        line.header.type = edb::EntityType::LineStroke;
        line.seg = edb::Edge{edb::Point{static_cast<edb::Coord>(i), 0},
                                     edb::Point{static_cast<edb::Coord>(i) + 1000, 1000}};
        const auto id = store.add(edb::EntityPayload{line});
        if (!id.valid())
            return 1;
    }
    const double churn_ms = millis(begin);

    const auto per_row = count ? double(store.typed<edb::LineStroke>().memory_bytes()) / double(count) : 0.0;
    std::cout << "rows=" << count << "\n"
              << "insert_ms=" << insert_ms << " (" << double(count) / insert_ms * 1000.0 << " rows/s)\n"
              << "scan_ms=" << scan_ms << " (" << double(scanned) / scan_ms * 1000.0 << " rows/s)\n"
              << "random_reads=" << reads << " read_ms=" << read_ms << " ("
              << double(reads) / read_ms * 1000.0 << " reads/s)\n"
              << "churn(delete30%+refill)_ms=" << churn_ms << "\n"
              << "chunks=" << store.chunk_count(edb::EntityType::LineStroke)
              << " chunk_rows=" << store.typed<edb::LineStroke>().chunk_capacity()
              << " bytes_per_row=" << per_row << "\n"
              << "checksum=" << checksum << " read_checksum=" << read_checksum
              << " alive=" << store.size(edb::EntityType::LineStroke) << "\n";
    if (checksum == 0 || scanned != count)
        return 2;
    if (argc > 2 && std::string_view(argv[2]) == "--transactions" && !bench_transactions(std::move(owner)))
        return 3;
    return 0;
}
