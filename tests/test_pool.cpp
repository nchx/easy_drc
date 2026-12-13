#include "db/document.hpp"
#include "db/store.hpp"

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>
#include <vector>

using namespace easydrc;
namespace edb = easydrc::db;

namespace {

edb::LineStroke make_line(int x0, int y0, int x1, int y1, double width = 0.2) {
    edb::LineStroke line;
    line.header.type = edb::EntityType::LineStroke;
    line.seg = edb::Edge(edb::Point(x0, y0), edb::Point(x1, y1));
    line.width_mm = width;
    return line;
}

edb::EntityId add_line(edb::Store& store, int x) {
    return store.add(edb::EntityPayload{make_line(x, 0, x + 100, 100)});
}

edb::PoolConfig tiny_pool() {
    edb::PoolConfig config;
    config.rows_per_chunk = 4;
    return config;
}

} // namespace

// S01 池边界：每块 4 行，分别插入 3/4/5/9，再删首/中/末行。
TEST(Pool, S01_ChunkBoundariesAndHoleFilling) {
    edb::Store store(tiny_pool());
    std::vector<edb::EntityId> ids;
    const auto add_n = [&](int n, int base) {
        for (int i = 0; i < n; ++i)
            ids.push_back(add_line(store, base + i));
    };
    add_n(3, 0);
    ASSERT_EQ(store.size(edb::EntityType::LineStroke), 3u);
    ASSERT_EQ(store.chunk_count(edb::EntityType::LineStroke), 1u);
    add_n(1, 3);
    ASSERT_EQ(store.size(edb::EntityType::LineStroke), 4u);
    ASSERT_EQ(store.chunk_count(edb::EntityType::LineStroke), 1u);
    add_n(1, 4);
    ASSERT_EQ(store.chunk_count(edb::EntityType::LineStroke), 2u);
    add_n(4, 5);
    ASSERT_EQ(store.size(edb::EntityType::LineStroke), 9u);
    ASSERT_EQ(store.chunk_count(edb::EntityType::LineStroke), 3u);

    // 每个活 ID 唯一且可读。
    std::set<int> x_values;
    for (const auto& id : ids) {
        const auto* line = store.find<edb::LineStroke>(id);
        ASSERT_NE(line, nullptr);
        ASSERT_EQ(line->header.id, id);
        EXPECT_TRUE(x_values.insert(line->seg.p1().x()).second);
    }
    EXPECT_EQ(x_values.size(), ids.size());

    // 删除首行、中间行、末行。
    ASSERT_TRUE(store.erase(ids[0], edb::EntityType::LineStroke));
    ASSERT_TRUE(store.erase(ids[4], edb::EntityType::LineStroke));
    ASSERT_TRUE(store.erase(ids[8], edb::EntityType::LineStroke));
    EXPECT_EQ(store.size(edb::EntityType::LineStroke), 6u);
    EXPECT_EQ(store.find<edb::LineStroke>(ids[0]), nullptr);
    EXPECT_EQ(store.find<edb::LineStroke>(ids[4]), nullptr);
    EXPECT_EQ(store.find<edb::LineStroke>(ids[8]), nullptr);

    // 被移动行原 ID 仍可读，内容正确。
    size_t visited = 0;
    store.for_each([&](edb::EntityPayloadRef ref) {
        std::visit([&](const auto& wrapped) {
            const auto& value = wrapped.get();
            using U = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<U, edb::LineStroke>) {
                ++visited;
                EXPECT_NE(store.find<edb::LineStroke>(value.header.id), nullptr);
            }
        },
                   ref);
    });
    EXPECT_EQ(visited, 6u);

    // 再插入不同载荷，仍可逐 ID 读取。
    const auto extra = add_line(store, 100);
    EXPECT_NE(store.find<edb::LineStroke>(extra), nullptr);
    EXPECT_EQ(store.size(edb::EntityType::LineStroke), 7u);
}

// S02 世代与生命周期：删除→撤销恢复原身份；复用后旧 ID 永久查空；世代耗尽退役。
TEST(Pool, S02_GenerationAndUndoIdentity) {
    edb::PcbDocument doc([] {
        edb::PoolConfig config;
        config.rows_per_chunk = 2;
        return config;
    }());

    const auto first = doc.insert(make_line(0, 0, 100, 0));
    ASSERT_TRUE(first.ok);
    const auto id = doc.read().by_type(edb::EntityType::LineStroke)->front();
    const auto revision_after_insert = doc.current_revision();

    ASSERT_TRUE(doc.remove(id, edb::EntityType::LineStroke).ok);
    EXPECT_EQ(doc.read().find<edb::LineStroke>(id), nullptr);
    EXPECT_EQ(doc.current_revision(), revision_after_insert + 1);

    ASSERT_TRUE(doc.undo().ok);
    ASSERT_NE(doc.read().find<edb::LineStroke>(id), nullptr);
    EXPECT_EQ(doc.read().find<edb::LineStroke>(id)->header.id, id);

    ASSERT_TRUE(doc.redo().ok);
    EXPECT_EQ(doc.read().find<edb::LineStroke>(id), nullptr);
    ASSERT_TRUE(doc.undo().ok);
    ASSERT_NE(doc.read().find<edb::LineStroke>(id), nullptr);

    // 错文档、错类型、空 ID。
    edb::PcbDocument other;
    EXPECT_EQ(other.read().find<edb::LineStroke>(id), nullptr);
    EXPECT_EQ(doc.read().find<edb::Flash>(id), nullptr);
    EXPECT_EQ(doc.read().find<edb::LineStroke>(edb::EntityId{}), nullptr);

    // 建立基线后再删除：槽最终可复用，旧 ID 永远查空。
    doc.establish_baseline();
    EXPECT_EQ(doc.history_entries(), 0u);
    ASSERT_TRUE(doc.remove(id, edb::EntityType::LineStroke).ok);
    const auto second = doc.insert(make_line(200, 0, 300, 0));
    ASSERT_TRUE(second.ok);
    EXPECT_EQ(doc.read().find<edb::LineStroke>(id), nullptr);
    doc.establish_baseline();

    // 池层直接验证槽复用：新 ID 槽相同、世代 +1；写入后旧 ID 查空。
    edb::PoolConfig config;
    config.rows_per_chunk = 1;
    edb::Store store(config);
    const auto a = add_line(store, 0);
    ASSERT_TRUE(store.erase(a, edb::EntityType::LineStroke));
    const auto b = add_line(store, 10);
    EXPECT_EQ(a.slot, b.slot);
    EXPECT_EQ(b.generation, a.generation + 1);
    EXPECT_EQ(store.find<edb::LineStroke>(a), nullptr);
    ASSERT_NE(store.find<edb::LineStroke>(b), nullptr);

    // 世代耗尽：槽退役，不再复用。
    ASSERT_TRUE(store.erase(b, edb::EntityType::LineStroke));
    store.typed_mutable<edb::LineStroke>().set_generation_for_test(b.slot, 0xFFFFFFFFu);
    const auto retired = add_line(store, 20);
    EXPECT_NE(retired.slot, b.slot);
    EXPECT_EQ(retired.generation, 1u);
}

// S03 数据共享：一份符号定义 + 大量实例；实例编辑不影响同伴；同名不同内容不合并。
TEST(Pool, S03_SharedDefinitionsAndInstanceEdits) {
    edb::Store store;
    edb::SymbolDefinition symbol;
    symbol.header.type = edb::EntityType::SymbolDefinition;
    symbol.name = "r1000";
    std::vector<edb::Point> symbol_hull{edb::Point(0, 0), edb::Point(1000, 0), edb::Point(1000, 1000), edb::Point(0, 1000)};
    edb::Polygon outline;
    outline.assign_hull(symbol_hull.begin(), symbol_hull.end());
    symbol.exposures.push_back({edb::OutlineBlock::from_polygon(outline)});
    const auto symbol_id = store.add(edb::EntityPayload{symbol});
    ASSERT_TRUE(symbol_id.valid());

    constexpr int kInstances = 10000;
    for (int i = 0; i < kInstances; ++i) {
        edb::Flash flash;
        flash.header.type = edb::EntityType::Flash;
        flash.symbol_name = "r1000";
        flash.location = edb::Point{i, 0};
        store.add(edb::EntityPayload{std::move(flash)});
    }
    EXPECT_EQ(store.size(edb::EntityType::Flash), size_t(kInstances));
    EXPECT_EQ(store.size(edb::EntityType::SymbolDefinition), 1u);

    // 两个同名但内容不同的符号不能被内容去重误合并。
    edb::SymbolDefinition other = symbol;
    std::vector<edb::Point> other_hull{edb::Point(0, 0), edb::Point(2000, 0), edb::Point(2000, 2000), edb::Point(0, 2000)};
    outline.assign_hull(other_hull.begin(), other_hull.end());
    other.exposures = {{edb::OutlineBlock::from_polygon(outline)}};
    const auto other_id = store.add(edb::EntityPayload{other});
    ASSERT_TRUE(other_id.valid());
    EXPECT_NE(symbol_id, other_id);
    ASSERT_NE(store.find<edb::SymbolDefinition>(symbol_id), nullptr);
    ASSERT_NE(store.find<edb::SymbolDefinition>(other_id), nullptr);

    // 文档级实例编辑：只改目标实例。
    edb::PcbDocument doc;
    edb::Flash f1;
    f1.header.type = edb::EntityType::Flash;
    f1.symbol_name = "S";
    f1.location = edb::Point{0, 0};
    ASSERT_TRUE(doc.insert(f1).ok);
    edb::Flash f2 = f1;
    f2.location = edb::Point{10000, 0};
    ASSERT_TRUE(doc.insert(f2).ok);
    auto view = doc.read();
    const auto* flash_ids = view.by_type(edb::EntityType::Flash);
    ASSERT_NE(flash_ids, nullptr);
    ASSERT_EQ(flash_ids->size(), 2u);
    const auto first = (*flash_ids)[0], second = (*flash_ids)[1];
    edb::Flash edited = *view.find<edb::Flash>(second);
    view = {};
    edited.location = edb::Point(edited.location.x() + 5000, edited.location.y());
    ASSERT_TRUE(doc.modify(edited).ok);
    EXPECT_EQ(doc.read().find<edb::Flash>(first)->location.x(), 0);
    EXPECT_EQ(doc.read().find<edb::Flash>(second)->location.x(), 15000);
}
// S04 随机序列：固定种子创建/改值/删除/查询，与参考映射同步重放。
TEST(Pool, S04_RandomSequenceAgainstReferenceMap) {
    edb::PoolConfig config;
    config.rows_per_chunk = 8;
    edb::Store store(config);
    std::map<edb::EntityId, edb::LineStroke> reference;
    std::mt19937 rng(1234567);
    int next_x = 0;

    const auto verify = [&] {
        ASSERT_EQ(store.size(edb::EntityType::LineStroke), reference.size());
        for (const auto& [id, line] : reference) {
            const auto* found = store.find<edb::LineStroke>(id);
            ASSERT_NE(found, nullptr) << id.to_string();
            EXPECT_EQ(found->width_mm, line.width_mm);
            EXPECT_EQ(found->seg.p1().x(), line.seg.p1().x());
        }
        size_t scanned = 0;
        store.for_each([&](edb::EntityPayloadRef ref) {
            std::visit([&](const auto& wrapped) {
                const auto& value = wrapped.get();
                using U = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<U, edb::LineStroke>) {
                    ++scanned;
                    ASSERT_TRUE(reference.count(value.header.id) != 0);
                }
            },
                       ref);
        });
        EXPECT_EQ(scanned, reference.size());
    };

    for (int step = 0; step < 4000; ++step) {
        const int operation = static_cast<int>(rng() % 100);
        if (operation < 55 || reference.empty()) {
            edb::LineStroke line = make_line(next_x, step, next_x + 100, step + 100);
            next_x += 3;
            const auto id = store.allocate(edb::EntityType::LineStroke);
            line.header.id = id;
            line.header.type = edb::EntityType::LineStroke;
            ASSERT_TRUE(store.insert_at(id, edb::EntityPayload{line}));
            reference.emplace(id, line);
        } else if (operation < 80) {
            auto it = reference.begin();
            std::advance(it, rng() % reference.size());
            ASSERT_TRUE(store.erase(it->first, edb::EntityType::LineStroke));
            reference.erase(it);
        } else {
            auto it = reference.begin();
            std::advance(it, rng() % reference.size());
            it->second.width_mm += 0.1;
            ASSERT_TRUE(store.replace(it->first, edb::EntityPayload{it->second}));
        }
        if (step % 197 == 0)
            verify();
    }
    verify();
}
