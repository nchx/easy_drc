#include "db/document.hpp"
#include "db/transform.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>

using namespace easydrc;
namespace edb = easydrc::db;

namespace {

edb::LineStroke line(int x, double width = 0.2) {
    edb::LineStroke value;
    value.header.type = edb::EntityType::LineStroke;
    value.seg = edb::Edge(edb::Point(x, 0), edb::Point(x + 100, 100));
    value.width_mm = width;
    return value;
}

edb::EntityId only_line(const edb::ReadView& view) {
    const auto* ids = view.by_type(edb::EntityType::LineStroke);
    return ids && !ids->empty() ? ids->front() : edb::EntityId{};
}

} // namespace

// C01 事务：过期修订、非法条目、准备阶段失败都不改变修订/内容/索引/通知。
TEST(Transaction, C01_AtomicityAndConflict) {
    edb::PcbDocument doc;
    int events = 0;
    edb::DocumentChanged last;
    doc.subscribe([&](const edb::DocumentChanged& event) {
        ++events;
        last = event;
    });

    const auto inserted = doc.insert(line(0));
    ASSERT_TRUE(inserted.ok) << inserted.error;
    EXPECT_EQ(events, 1);
    EXPECT_EQ(last.inserted.size(), 1u);
    EXPECT_TRUE(last.old_bbox.empty());
    EXPECT_FALSE(last.new_bbox.empty());
    EXPECT_TRUE(last.new_bbox.contains(edb::Point{100, 100}));
    const auto id = only_line(doc.read());
    ASSERT_TRUE(id.valid());
    const auto revision = doc.current_revision();
    const auto fingerprint = doc.content_fingerprint();

    // 用过期修订提交：冲突，且不推进修订。
    edb::ChangeEntry modify;
    modify.op = edb::ChangeEntry::Op::Modify;
    modify.id = id;
    modify.type = edb::EntityType::LineStroke;
    auto payload = *doc.read().find<edb::LineStroke>(id);
    payload.width_mm = 1.0;
    modify.after = edb::EntityPayload{payload};
    const auto stale = doc.commit(revision - 1, edb::OperationKey{"p", "p", "c", "stale"}, "tester", {modify});
    EXPECT_FALSE(stale.ok);
    EXPECT_EQ(stale.status, edb::CommitResult::Status::Conflict);
    EXPECT_EQ(doc.current_revision(), revision);
    EXPECT_EQ(doc.content_fingerprint(), fingerprint);
    EXPECT_EQ(events, 1);

    // 重复插入已有 ID：拒绝，不通知。
    edb::ChangeEntry duplicate;
    duplicate.op = edb::ChangeEntry::Op::Insert;
    duplicate.id = id;
    duplicate.type = edb::EntityType::LineStroke;
    duplicate.after = edb::EntityPayload{payload};
    const auto rejected = doc.commit(revision, edb::OperationKey{"p", "p", "c", "dup"}, "tester", {duplicate});
    EXPECT_FALSE(rejected.ok);
    EXPECT_EQ(doc.current_revision(), revision);
    EXPECT_EQ(events, 1);

    // 准备阶段（索引/历史）注入失败：一次交换根之前抛出，状态不变。
    edb::TransactionStore txn;
    edb::LineStroke pending_line = line(10);
    pending_line.header.id = edb::EntityId{1, 1};
    edb::ChangeEntry insert;
    insert.op = edb::ChangeEntry::Op::Insert;
    insert.id = pending_line.header.id;
    insert.type = edb::EntityType::LineStroke;
    insert.after = edb::EntityPayload{pending_line};
    const auto failed = txn.commit(1, edb::OperationKey{"p", "p", "c", "boom"}, "tester", {insert},
                                   [](const edb::DocumentState&, const edb::ChangeSet&) {
                                       throw std::runtime_error("injected");
                                   });
    EXPECT_FALSE(failed.ok);
    EXPECT_EQ(txn.current_revision(), 1u);
    EXPECT_EQ(txn.store().size(edb::EntityType::LineStroke), 0u);
    EXPECT_EQ(txn.history_entries(), 0u);
}

// C02 历史与保存：正逆操作、redo 清除、空操作、脏标记。
TEST(Transaction, C02_UndoRedoAndSavePoint) {
    edb::PcbDocument doc;
    ASSERT_TRUE(doc.insert(line(0)).ok);
    ASSERT_TRUE(doc.insert(line(200)).ok);
    const auto first = only_line(doc.read());
    ASSERT_TRUE(first.valid());
    const auto revision_before = doc.current_revision();

    ASSERT_TRUE(doc.undo().ok);
    ASSERT_TRUE(doc.undo().ok);
    EXPECT_EQ(doc.read().by_type(edb::EntityType::LineStroke), nullptr);
    ASSERT_TRUE(doc.redo().ok);
    ASSERT_TRUE(doc.redo().ok);
    EXPECT_EQ(doc.read().by_type(edb::EntityType::LineStroke)->size(), 2u);
    ASSERT_TRUE(doc.undo().ok);
    EXPECT_EQ(doc.read().by_type(edb::EntityType::LineStroke)->size(), 1u);

    // 新编辑清除 redo。
    ASSERT_TRUE(doc.insert(line(400)).ok);
    EXPECT_FALSE(doc.redo().ok);
    EXPECT_GT(doc.current_revision(), revision_before);

    // 空操作不进入历史。
    const auto history_before = doc.history_entries();
    auto same = *doc.read().find<edb::LineStroke>(first);
    ASSERT_TRUE(doc.modify(same).ok);
    EXPECT_EQ(doc.history_entries(), history_before);

    // 保存点：修改后为脏，按内容指纹标记后干净。
    ASSERT_TRUE(doc.insert(line(600)).ok);
    EXPECT_TRUE(doc.dirty());
    doc.mark_saved(doc.content_fingerprint());
    EXPECT_FALSE(doc.dirty());
    ASSERT_TRUE(doc.insert(line(800)).ok);
    EXPECT_TRUE(doc.dirty());
}

// C03: shared readers block writes; a closing document drains its active readers.
TEST(Transaction, C03_ReadLockAndClose) {
    using namespace std::chrono_literals;
    edb::PcbDocument a;
    edb::PcbDocument b;
    ASSERT_TRUE(a.insert(line(0)).ok);
    ASSERT_TRUE(b.insert(line(0)).ok);
    const auto a_id = only_line(a.read());
    const auto b_id = only_line(b.read());
    ASSERT_EQ(a_id, b_id);

    auto guard = a.read();
    auto edited = *guard.find<edb::LineStroke>(a_id);
    edited.width_mm = 0.8;
    EXPECT_THROW(a.modify(edited), std::logic_error);

    std::promise<void> started;
    auto writer = std::async(std::launch::async, [&] {
        started.set_value();
        return a.modify(edited);
    });
    started.get_future().wait();
    EXPECT_EQ(writer.wait_for(30ms), std::future_status::timeout);
    EXPECT_EQ(guard.find<edb::LineStroke>(a_id)->width_mm, 0.2);
    EXPECT_EQ(b.read().find<edb::LineStroke>(b_id)->width_mm, 0.2);
    guard = {};
    ASSERT_TRUE(writer.get().ok);
    EXPECT_EQ(a.read().find<edb::LineStroke>(a_id)->width_mm, 0.8);

    guard = a.read();
    a.close();
    EXPECT_EQ(a.state(), edb::DocumentAccess::State::Closing);
    EXPECT_THROW(a.read(), std::runtime_error);
    EXPECT_EQ(guard.find<edb::LineStroke>(a_id)->width_mm, 0.8);
    guard = {};
    EXPECT_EQ(a.state(), edb::DocumentAccess::State::Closed);

    // 工作区注册表。
    edb::Workspace workspace;
    auto doc1 = workspace.open("job-a");
    auto doc2 = workspace.open("job-b");
    EXPECT_EQ(workspace.size(), 2u);
    EXPECT_EQ(workspace.find("job-a"), doc1);
    EXPECT_TRUE(workspace.close("job-a"));
    EXPECT_EQ(workspace.find("job-a"), nullptr);
    EXPECT_EQ(workspace.size(), 1u);
    EXPECT_FALSE(workspace.close("missing"));
    (void)doc2;
}

// 定义级 vs 单实例：稀疏覆盖只影响命中的实例。
TEST(Transaction, SpatialCandidatesMatchRebuildAcrossCellBoundaries) {
    edb::PcbDocument doc;
    auto store = std::make_shared<edb::Store>();
    edb::Drill hole;
    hole.kind = edb::DrillKind::Through;
    hole.location = {999000, 20};
    hole.diameter_mm = 1;
    const auto id = store->add(hole);
    const auto root = store->add(edb::StepDefinition{});
    edb::StepInstance instance;
    instance.header.definition_id = root;
    instance.step_definition_id = store->add(edb::StepDefinition{});
    const auto iid = store->add(instance);
    ASSERT_TRUE(doc.adopt(std::move(store), {}, {}).ok);
    const auto check = [&](int x, bool expected) {
        const auto view = doc.read();
        const edb::Box window(x, 10, x + 100, 30);
        const auto hits = view.query_bbox(window);
        EXPECT_EQ(hits, edb::build_indexes(view.store())->spatial.query(window));
        EXPECT_EQ(std::count(hits.begin(), hits.end(), (edb::EntityRef{edb::EntityType::Drill, id})),
                  expected ? 1 : 0);
    };
    check(1000100, true);
    hole = *doc.read().find<edb::Drill>(id);
    hole.location = {-1001000, 20};
    hole.kind = edb::DrillKind::Slot;
    hole.diameter_mm = 0;
    hole.slot_width_mm = 0.1;
    hole.slot_height_mm = 2;
    hole.rotation_deg = 45;
    ASSERT_TRUE(doc.modify(hole).ok);
    check(1000100, false);
    check(-999900, true);
    ASSERT_TRUE(doc.undo().ok);
    check(1000100, true);
    check(-999900, false);
    ASSERT_TRUE(doc.redo().ok);
    check(-999900, true);
    instance = *doc.read().find<edb::StepInstance>(iid);
    instance.origin = {3000000, 10};
    ASSERT_TRUE(doc.modify(instance).ok);
    check(3000000, false);
}

TEST(Transaction, C04_DefinitionAndInstanceEdit) {
    edb::PcbDocument doc;
    edb::StepDefinition panel;
    panel.header.type = edb::EntityType::StepDefinition;
    panel.name = "panel";
    ASSERT_TRUE(doc.insert(panel).ok);
    edb::StepDefinition pcb;
    pcb.header.type = edb::EntityType::StepDefinition;
    pcb.name = "pcb";
    ASSERT_TRUE(doc.insert(pcb).ok);
    const auto panel_id = doc.read().by_type(edb::EntityType::StepDefinition)->front();
    const auto pcb_id = (*doc.read().by_type(edb::EntityType::StepDefinition))[1];

    edb::StepInstance instance;
    instance.header.type = edb::EntityType::StepInstance;
    instance.header.definition_id = panel_id;
    instance.step_definition_id = pcb_id;
    instance.step_name = "pcb";
    instance.origin = edb::Point{0, 0};
    instance.dx_mm = 30;
    instance.nx = 2;
    ASSERT_TRUE(doc.insert(instance).ok);
    const auto instance_id = doc.read().by_type(edb::EntityType::StepInstance)->front();

    edb::Flash pad;
    pad.header.type = edb::EntityType::Flash;
    pad.header.definition_id = pcb_id;
    pad.location = edb::Point{edb::round_mm_to_coord(3), edb::round_mm_to_coord(2)};
    ASSERT_TRUE(doc.insert(pad).ok);
    const auto pad_id = doc.read().by_type(edb::EntityType::Flash)->front();

    const auto world = [&](int unit, const edb::StepInstance& step) {
        (void)step;
        const edb::Point local = doc.read().find<edb::Flash>(pad_id)->location;
        return edb::transform_to_root(doc.read(), {{instance_id, unit, 0}}, local,
                                      {edb::EntityType::Flash, pad_id});
    };
    EXPECT_EQ(world(0, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(3));
    EXPECT_EQ(world(1, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(33));
    EXPECT_EQ(world(0, *doc.read().find<edb::StepInstance>(instance_id)).y(),
              edb::round_mm_to_coord(2));

    // 单实例 +1 mm：仅第 2 个单元改变。
    auto step = *doc.read().find<edb::StepInstance>(instance_id);
    auto ambiguous = step;
    ambiguous.edits.push_back({pad_id, 1, 0, 10000, 0, 0.0});
    EXPECT_FALSE(doc.modify(ambiguous).ok);
    step.edits.push_back(
        edb::InstanceEdit{pad_id, 1, 0, edb::round_mm_to_coord(1), 0, 0.0, edb::EntityType::Flash});
    ASSERT_TRUE(doc.modify(step).ok);
    EXPECT_FALSE(doc.remove(pad_id, edb::EntityType::Flash).ok);
    EXPECT_EQ(world(0, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(3));
    EXPECT_EQ(world(1, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(34));

    // 撤销恢复覆盖，世界坐标回到 33。
    ASSERT_TRUE(doc.undo().ok);
    EXPECT_EQ(world(1, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(33));
    ASSERT_TRUE(doc.redo().ok);
    EXPECT_EQ(world(1, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(34));

    // 定义级：焊盘右移 1 mm，两个单元都改变。
    auto moved = *doc.read().find<edb::Flash>(pad_id);
    moved.location = edb::Point(moved.location.x() + edb::round_mm_to_coord(1), moved.location.y());
    ASSERT_TRUE(doc.modify(moved).ok);
    EXPECT_EQ(world(0, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(4));
    EXPECT_EQ(world(1, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(35));
}


TEST(Transaction, BatchedEditsUseTypedIdsAndUpdateIndexesOnce) {
    edb::PcbDocument doc;
    auto trace = line(0);
    trace.header.layer = "top";
    ASSERT_TRUE(doc.insert(trace).ok);
    edb::Flash flash;
    flash.header.layer = "top";
    ASSERT_TRUE(doc.insert(flash).ok);
    auto view = doc.read();
    trace = *view.find<edb::LineStroke>(only_line(view));
    flash = *view.find<edb::Flash>(view.by_type(edb::EntityType::Flash)->front());
    ASSERT_EQ(trace.header.id, flash.header.id);
    const auto revision = view.revision();
    view = {};

    trace.seg = edb::Edge(3000000, 0, 3000500, 100);
    trace.header.layer = "bottom";
    flash.location = {4000000, 0};
    auto wide = trace;
    wide.width_mm = 0.7;
    const auto modify = [](auto value) {
        edb::ChangeEntry entry;
        entry.op = edb::ChangeEntry::Op::Modify;
        entry.type = value.header.type;
        entry.id = value.header.id;
        entry.after = std::move(value);
        return entry;
    };
    const edb::OperationKey key{"test", "test", "test", "batch"};
    const auto batch = {modify(trace), modify(wide), modify(flash)};
    size_t notifications = 0;
    doc.subscribe([&](const edb::DocumentChanged& event) {
        ++notifications;
        EXPECT_EQ(event.objects.size(), 2u);
        EXPECT_EQ(doc.current_revision(), event.new_revision);
    });
    ASSERT_TRUE(doc.commit(revision, key, "test", batch).ok);
    ASSERT_TRUE(doc.commit(revision, key, "test", batch).ok);
    EXPECT_EQ(doc.undo(key, "test").status, edb::CommitResult::Status::Conflict);
    EXPECT_EQ(notifications, 1u);
    const edb::EntityRef trace_ref{edb::EntityType::LineStroke, trace.header.id};
    const auto contains = [&](const std::vector<edb::EntityRef>& refs) {
        return std::find(refs.begin(), refs.end(), trace_ref) != refs.end();
    };
    {
        const auto current = doc.read();
        EXPECT_DOUBLE_EQ(current.find<edb::LineStroke>(trace.header.id)->width_mm, 0.7);
        EXPECT_FALSE(contains(*current.by_layer({}, "top")));
        EXPECT_TRUE(contains(*current.by_layer({}, "bottom")));
        EXPECT_FALSE(contains(current.query_bbox(edb::Box(-100, -100, 100, 100))));
        EXPECT_TRUE(contains(current.query_bbox(trace.seg.bbox())));
        const auto rebuilt = edb::build_indexes(current.store());
        EXPECT_EQ(rebuilt->spatial.query(trace.seg.bbox()), current.query_bbox(trace.seg.bbox()));
    }
    ASSERT_TRUE(doc.undo().ok);
    EXPECT_TRUE(contains(doc.read().query_bbox(edb::Box(-100, -100, 100, 100))));
    EXPECT_FALSE(contains(doc.read().query_bbox(trace.seg.bbox())));
    ASSERT_TRUE(doc.redo().ok);
    EXPECT_EQ(notifications, 3u);
}

TEST(Transaction, RecursiveStepEditRollsBackAndCannotBeUndone) {
    edb::PcbDocument doc;
    edb::StepDefinition board;
    board.name = "pcb";
    ASSERT_TRUE(doc.insert(board).ok);
    const auto step = doc.current_root_step();
    edb::StepInstance cycle;
    cycle.header.definition_id = step;
    cycle.step_definition_id = step;
    const auto revision = doc.current_revision();
    EXPECT_FALSE(doc.insert(cycle).ok);
    EXPECT_EQ(doc.current_revision(), revision);
    EXPECT_EQ(doc.read().instances_of(step), nullptr);
    EXPECT_EQ(doc.history_size(), 1u);
}
