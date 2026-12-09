#include "db/document.hpp"
#include "db/transform.hpp"

#include <gtest/gtest.h>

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
    const auto* ids = doc.read().by_type(edb::EntityType::LineStroke);
    ASSERT_NE(ids, nullptr);
    auto same = *doc.read().find<edb::LineStroke>((*ids)[0]);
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

// C03 多文档并发：旧读视图固定旧版；关闭文档后存量读者仍可查询。
TEST(Transaction, C03_SnapshotIsolationAndClose) {
    edb::PcbDocument a;
    edb::PcbDocument b;
    ASSERT_TRUE(a.insert(line(0)).ok);
    ASSERT_TRUE(b.insert(line(0)).ok);
    const auto a_id = only_line(a.read());
    const auto b_id = only_line(b.read());
    ASSERT_EQ(a_id, b_id); // 不同文档可有相同局部 ID

    auto old = a.read();
    const auto old_revision = old.revision();
    ASSERT_EQ(old.find<edb::LineStroke>(a_id)->width_mm, 0.2);

    auto edited = *a.read().find<edb::LineStroke>(a_id);
    edited.width_mm = 0.8;
    ASSERT_TRUE(a.modify(edited).ok);
    EXPECT_EQ(old.find<edb::LineStroke>(a_id)->width_mm, 0.2);
    EXPECT_EQ(a.read().find<edb::LineStroke>(a_id)->width_mm, 0.8);
    EXPECT_EQ(old.revision(), old_revision);
    EXPECT_EQ(b.read().find<edb::LineStroke>(b_id)->width_mm, 0.2);

    a.close();
    EXPECT_EQ(a.state(), edb::DocumentAccess::State::Closing);
    // 存量读视图仍完成查询。
    ASSERT_NE(old.find<edb::LineStroke>(a_id), nullptr);
    EXPECT_EQ(old.find<edb::LineStroke>(a_id)->width_mm, 0.2);
    old = edb::ReadView{};
    EXPECT_EQ(a.state(), edb::DocumentAccess::State::Closed);
    EXPECT_THROW(a.read(), std::runtime_error);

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
        return edb::transform_to_root(doc.read(), {{instance_id, unit, 0}}, local, pad_id);
    };
    EXPECT_EQ(world(0, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(3));
    EXPECT_EQ(world(1, *doc.read().find<edb::StepInstance>(instance_id)).x(),
              edb::round_mm_to_coord(33));
    EXPECT_EQ(world(0, *doc.read().find<edb::StepInstance>(instance_id)).y(),
              edb::round_mm_to_coord(2));

    // 单实例 +1 mm：仅第 2 个单元改变。
    auto step = *doc.read().find<edb::StepInstance>(instance_id);
    step.edits.push_back(
        edb::InstanceEdit{pad_id, 1, 0, edb::round_mm_to_coord(1), 0, 0.0});
    ASSERT_TRUE(doc.modify(step).ok);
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
