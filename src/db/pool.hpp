// ============================================================================
// easydrc/db/pool.hpp — 分类型分块对象池（技术方案 §3）
//
// 每种载荷类型一个 Pool<T>：
//   - 槽表 SlotMeta{generation, state, chunk, row}，槽 0 永久保留为空；
//   - 密集行按块追加，行内记录反向 slot；删除用末行填洞并修正槽映射；
//   - 空闲链弹出逻辑槽，复用槽时 generation 递增，耗尽则退役；
//   - 块由当前对象池独占。事务只暂存被修改的行。
//
// 删除可撤销：TransactionStore 会 reserve 被撤销历史引用的槽，避免其被
// 复用；撤销时 restore 以原 ID 原位恢复。
// ============================================================================
#ifndef EASYDRC_DB_POOL_HPP
#define EASYDRC_DB_POOL_HPP

#include "entities.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace easydrc::db {

// 载荷变体顺序 → EntityType 的固定表
inline constexpr std::array<EntityType, 17> kPayloadTypes = {
    EntityType::LineStroke,
    EntityType::ArcStroke,
    EntityType::Flash,
    EntityType::Surface,
    EntityType::TextGraphic,
    EntityType::Drill,
    EntityType::Component,
    EntityType::Pin,
    EntityType::SpatialConstraint,
    EntityType::StepDefinition,
    EntityType::LayerDefinition,
    EntityType::SymbolDefinition,
    EntityType::FootprintDefinition,
    EntityType::ModelAsset,
    EntityType::ModelBinding,
    EntityType::NetIntent,
    EntityType::StepInstance,
};

inline constexpr size_t kPayloadTypeCount = kPayloadTypes.size();

inline std::optional<size_t> type_index(EntityType type) {
    for (size_t i = 0; i < kPayloadTypes.size(); ++i)
        if (kPayloadTypes[i] == type)
            return i;
    return std::nullopt;
}

template <class T>
struct entity_type_of;
#define EASYDRC_ENTITY_TYPE(T, E) \
    template <>                   \
    struct entity_type_of<T> {    \
        static constexpr EntityType value = EntityType::E; \
    }
EASYDRC_ENTITY_TYPE(LineStroke, LineStroke);
EASYDRC_ENTITY_TYPE(ArcStroke, ArcStroke);
EASYDRC_ENTITY_TYPE(Flash, Flash);
EASYDRC_ENTITY_TYPE(Surface, Surface);
EASYDRC_ENTITY_TYPE(TextGraphic, TextGraphic);
EASYDRC_ENTITY_TYPE(Drill, Drill);
EASYDRC_ENTITY_TYPE(Component, Component);
EASYDRC_ENTITY_TYPE(Pin, Pin);
EASYDRC_ENTITY_TYPE(SpatialConstraint, SpatialConstraint);
EASYDRC_ENTITY_TYPE(StepDefinition, StepDefinition);
EASYDRC_ENTITY_TYPE(LayerDefinition, LayerDefinition);
EASYDRC_ENTITY_TYPE(SymbolDefinition, SymbolDefinition);
EASYDRC_ENTITY_TYPE(FootprintDefinition, FootprintDefinition);
EASYDRC_ENTITY_TYPE(ModelAsset, ModelAsset);
EASYDRC_ENTITY_TYPE(ModelBinding, ModelBinding);
EASYDRC_ENTITY_TYPE(NetIntent, NetIntent);
EASYDRC_ENTITY_TYPE(StepInstance, StepInstance);
#undef EASYDRC_ENTITY_TYPE

// 池配置：默认每块约 32 KiB 有效载荷；测试可指定每块行数。
struct PoolConfig {
    size_t chunk_bytes = 32 * 1024;
    size_t rows_per_chunk = 0; // >0 时优先，用于边界测试
};

// 类型擦除的池接口。
class PoolBase {
  public:
    virtual ~PoolBase() = default;
    virtual EntityType type() const = 0;
    virtual size_t size() const = 0;      // 活行数
    virtual size_t slot_count() const = 0; // 含槽 0
    virtual size_t chunk_count() const = 0;
    virtual size_t chunk_capacity() const = 0;
    virtual size_t memory_bytes() const = 0;

    virtual bool contains(EntityId id) const = 0;
    virtual const void* payload(EntityId id) const = 0;
    virtual EntityId allocate() = 0; // 预留槽并返回新 ID（state=Pending）
    virtual bool insert(EntityId id, const EntityPayload& payload) = 0;
    virtual bool replace(EntityId id, const EntityPayload& payload) = 0;
    virtual bool erase(EntityId id) = 0;
    virtual bool restore(EntityId id, const EntityPayload& payload) = 0;
    virtual void reserve(EntityId id) = 0;
    virtual void release(EntityId id) = 0;
    enum class Edit { Insert, Modify, Erase };
    class Mutation {
      public:
        virtual ~Mutation() = default;
        virtual bool apply() noexcept = 0;
        virtual void rollback() noexcept = 0;
    };
    virtual EntityId next_id() const = 0;
    virtual void prepare(size_t insertions) = 0;
    virtual std::unique_ptr<Mutation> stage(Edit op, EntityId id, const EntityPayload* value) = 0;
    virtual void trim() noexcept = 0;
    virtual void for_each_ref(const std::function<void(EntityPayloadRef)>& fn) const = 0;
};

template <class T>
class Pool final : public PoolBase {
  public:
    explicit Pool(PoolConfig config = {}) : config_(config) {
        // 槽 0 永久保留为空值。
        slots_.push_back(SlotMeta{});
        const size_t row_size = sizeof(Row);
        auto rows = config_.rows_per_chunk;
        if (rows == 0)
            rows = std::max<size_t>(1, config_.chunk_bytes / std::max<size_t>(1, row_size));
        capacity_ = static_cast<uint32_t>(std::min<size_t>(rows, std::numeric_limits<uint32_t>::max()));
    }

    EntityType type() const override {
        return entity_type_of<T>::value;
    }
    size_t size() const override {
        return alive_;
    }
    size_t slot_count() const override {
        return slots_.size();
    }
    size_t chunk_count() const override {
        return chunks_.size();
    }
    size_t chunk_capacity() const override {
        return capacity_;
    }
    size_t memory_bytes() const override {
        return slots_.capacity() * sizeof(SlotMeta) +
               chunks_.capacity() * sizeof(std::unique_ptr<Row[]>) +
               chunks_.size() * size_t(capacity_) * sizeof(Row);
    }

    bool contains(EntityId id) const override { return find(id) != nullptr; }
    const void* payload(EntityId id) const override { return find(id); }

    EntityId next_id() const override {
        for (auto slot = free_; slot; slot = slots_[slot].next) {
            if (slots_[slot].generation != std::numeric_limits<uint32_t>::max())
                return EntityId{slot, slots_[slot].generation + 1};
        }
        if (slots_.size() <= std::numeric_limits<uint32_t>::max())
            return EntityId{static_cast<uint32_t>(slots_.size()), 1};
        return {};
    }

    EntityId allocate() override {
        const auto id = next_id();
        if (!id.valid())
            return {};
        if (id.slot == slots_.size())
            slots_.push_back(SlotMeta{});
        else
            unlink_free(id.slot);
        slots_[id.slot].generation = id.generation;
        slots_[id.slot].state = SlotState::Pending;
        return id;
    }

    bool insert(EntityId id, const EntityPayload& payload) override {
        prepare(1);
        const auto* value = std::get_if<T>(&payload);
        return value && value->header.id == id && RowEdit(*this, Edit::Insert, id, value).apply();
    }

    bool restore(EntityId id, const EntityPayload& payload) override {
        if (!id.valid() || id.slot >= slots_.size() || slots_[id.slot].generation != id.generation)
            return false;
        return insert(id, payload);
    }

    bool replace(EntityId id, const EntityPayload& payload) override {
        const auto* value = std::get_if<T>(&payload);
        return value && value->header.id == id && RowEdit(*this, Edit::Modify, id, value).apply();
    }

    bool erase(EntityId id) override {
        if (!RowEdit(*this, Edit::Erase, id, nullptr).apply())
            return false;
        trim();
        return true;
    }

    void reserve(EntityId id) override {
        if (!id.valid() || id.slot >= slots_.size())
            return;
        auto& meta = slots_[id.slot];
        if (meta.generation != id.generation || meta.reserved)
            return;
        if (meta.state == SlotState::Free)
            unlink_free(id.slot);
        meta.reserved = true;
    }

    void release(EntityId id) override {
        if (!id.valid() || id.slot >= slots_.size())
            return;
        auto& meta = slots_[id.slot];
        if (meta.generation != id.generation || !meta.reserved)
            return;
        meta.reserved = false;
        if (meta.state == SlotState::Free)
            link_free(id.slot, 0, free_);
    }

    void prepare(size_t insertions) override {
        if (slots_.capacity() < slots_.size() + insertions)
            slots_.reserve(std::max(slots_.size() + insertions, slots_.capacity() * 2));
        const auto count = (alive_ + insertions + capacity_ - 1) / capacity_;
        while (chunks_.size() < count)
            chunks_.push_back(std::make_unique<Row[]>(capacity_));
    }

    std::unique_ptr<Mutation> stage(Edit op, EntityId id, const EntityPayload* payload) override {
        const T* value = payload ? std::get_if<T>(payload) : nullptr;
        if (op != Edit::Erase && (!value || value->header.id != id))
            return {};
        return std::make_unique<RowEdit>(*this, op, id, value);
    }

    void trim() noexcept override {
        const auto needed = (alive_ + capacity_ - 1) / capacity_;
        while (chunks_.size() > std::max<size_t>(needed, 1))
            chunks_.pop_back();
    }

    void for_each_ref(const std::function<void(EntityPayloadRef)>& fn) const override {
        for (size_t i = 0; i < alive_; ++i)
            fn(EntityPayloadRef{std::cref(get(row(i).value))});
    }

    const T* find(EntityId id) const {
        return id.valid() && id.slot < slots_.size() &&
                   slots_[id.slot].state == SlotState::Alive && slots_[id.slot].generation == id.generation
               ? &get(row(slots_[id.slot].row).value) : nullptr;
    }

    uint32_t generation_of(uint32_t slot) const {
        return slot < slots_.size() ? slots_[slot].generation : 0;
    }
    bool alive_at(uint32_t slot) const {
        return slot < slots_.size() && slots_[slot].state == SlotState::Alive;
    }
    bool slot_reserved(uint32_t slot) const {
        return slot < slots_.size() && slots_[slot].reserved;
    }
    // 仅用于生命周期边界测试：注入接近世代上限的槽。
    void set_generation_for_test(uint32_t slot, uint32_t generation) {
        if (slot < slots_.size())
            slots_[slot].generation = generation;
    }
    size_t free_slot_count() const {
        return free_count_;
    }

  private:
    enum class SlotState : uint8_t { Free, Pending, Alive };
    struct SlotMeta {
        uint32_t generation = 0;
        SlotState state = SlotState::Free;
        bool reserved = false;
        uint32_t prev = 0, next = 0;
        size_t row = 0;
    };

    // KLayout values with potentially allocating move operations use indirection.
    static constexpr bool inline_value = std::is_nothrow_move_constructible_v<T> &&
                                         std::is_nothrow_move_assignable_v<T>;
    using Value = std::conditional_t<inline_value, std::optional<T>, std::unique_ptr<T>>;
    struct Row {
        Value value;
        uint32_t slot = 0;
    };

    static Value copy(const T& value) {
        if constexpr (inline_value)
            return Value{value};
        else
            return std::make_unique<T>(value);
    }
    static const T& get(const Value& value) { return *value; }
    Row& row(size_t index) { return chunks_[index / capacity_][index % capacity_]; }
    const Row& row(size_t index) const { return chunks_[index / capacity_][index % capacity_]; }

    void link_free(uint32_t slot, uint32_t prev, uint32_t next) noexcept {
        slots_[slot].prev = prev;
        slots_[slot].next = next;
        if (prev)
            slots_[prev].next = slot;
        else
            free_ = slot;
        if (next)
            slots_[next].prev = slot;
        ++free_count_;
    }

    void unlink_free(uint32_t slot) noexcept {
        auto& meta = slots_[slot];
        if (meta.prev)
            slots_[meta.prev].next = meta.next;
        else
            free_ = meta.next;
        if (meta.next)
            slots_[meta.next].prev = meta.prev;
        meta.prev = meta.next = 0;
        --free_count_;
    }

    class RowEdit final : public Mutation {
      public:
        RowEdit(Pool& pool, Edit edit, EntityId id, const T* value)
            : pool_(pool), edit_(edit), id_(id), value_(value ? copy(*value) : Value{}) {}

        bool apply() noexcept override {
            if (!id_.valid() || id_.slot > pool_.slots_.size())
                return false;
            if (edit_ == Edit::Insert)
                return insert();
            if (!pool_.contains(id_))
                return false;

            auto& meta = pool_.slots_[id_.slot];
            old_ = meta;
            auto& current = pool_.row(meta.row);
            if (edit_ == Edit::Modify) {
                swap_value(current.value);
                return true;
            }
            value_ = std::move(current.value);
            const auto last = --pool_.alive_;
            if (meta.row != last) {
                current = std::move(pool_.row(last));
                pool_.slots_[current.slot].row = meta.row;
            }
            pool_.row(last) = {};
            meta.state = SlotState::Free;
            if (!meta.reserved)
                pool_.link_free(id_.slot, 0, pool_.free_);
            return true;
        }

        void rollback() noexcept override {
            auto& meta = pool_.slots_[id_.slot];
            if (edit_ == Edit::Modify) {
                swap_value(pool_.row(meta.row).value);
                return;
            }
            if (edit_ == Edit::Insert) {
                pool_.row(--pool_.alive_) = {};
                if (appended_) {
                    pool_.slots_.pop_back();
                } else {
                    meta = old_;
                    if (old_.state == SlotState::Free && !old_.reserved)
                        pool_.link_free(id_.slot, old_.prev, old_.next);
                }
                return;
            }
            if (!meta.reserved)
                pool_.unlink_free(id_.slot);
            auto& last = pool_.row(pool_.alive_++);
            auto& current = pool_.row(old_.row);
            if (&last != &current) {
                last = std::move(current);
                pool_.slots_[last.slot].row = pool_.alive_ - 1;
            }
            current = Row{std::move(value_), id_.slot};
            meta = old_;
        }

      private:
        void swap_value(Value& current) noexcept {
            auto old = std::move(current);
            current = std::move(value_);
            value_ = std::move(old);
        }

        bool insert() noexcept {
            appended_ = id_.slot == pool_.slots_.size();
            if (appended_) {
                if (id_.generation != 1)
                    return false;
                pool_.slots_.push_back(SlotMeta{});
            }
            auto& meta = pool_.slots_[id_.slot];
            old_ = meta;
            if (!appended_) {
                const bool reuse = meta.state == SlotState::Free && !meta.reserved &&
                    meta.generation != std::numeric_limits<uint32_t>::max() &&
                    meta.generation + 1 == id_.generation;
                if (meta.state == SlotState::Alive || (!reuse && meta.generation != id_.generation))
                    return false;
                if (meta.state == SlotState::Free && !meta.reserved)
                    pool_.unlink_free(id_.slot);
            }
            meta.generation = id_.generation;
            meta.state = SlotState::Alive;
            meta.row = pool_.alive_++;
            pool_.row(meta.row) = Row{std::move(value_), id_.slot};
            return true;
        }

        Pool& pool_;
        Edit edit_;
        EntityId id_;
        Value value_;
        SlotMeta old_;
        bool appended_ = false;
    };

    PoolConfig config_;
    uint32_t capacity_ = 1;
    std::vector<SlotMeta> slots_;
    std::vector<std::unique_ptr<Row[]>> chunks_;
    uint32_t free_ = 0;
    size_t free_count_ = 0;
    size_t alive_ = 0;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_POOL_HPP
