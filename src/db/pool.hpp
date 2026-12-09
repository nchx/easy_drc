// ============================================================================
// easydrc/db/pool.hpp — 分类型分块对象池（技术方案 §3）
//
// 每种载荷类型一个 Pool<T>：
//   - 槽表 SlotMeta{generation, state, chunk, row}，槽 0 永久保留为空；
//   - 密集行按块追加，行内记录反向 slot；删除用末行填洞并修正槽映射；
//   - 空闲链弹出逻辑槽，复用槽时 generation 递增，耗尽则退役；
//   - 块通过 shared_ptr 在多修订快照之间共享，写者只复制触及的块（COW）。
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
#include <unordered_set>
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
    virtual std::shared_ptr<PoolBase> clone() const = 0; // 复制表、共享块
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
        size_t bytes = slots_.capacity() * sizeof(SlotMeta) + free_.capacity() * sizeof(uint32_t) +
                       chunks_.capacity() * sizeof(std::shared_ptr<Chunk>) + reserved_.size() * sizeof(uint32_t);
        for (const auto& chunk : chunks_)
            bytes += sizeof(Chunk) + size_t(chunk->capacity) * sizeof(Row);
        return bytes;
    }

    bool contains(EntityId id) const override {
        return find(id) != nullptr;
    }
    const void* payload(EntityId id) const override {
        return find(id);
    }

    EntityId allocate() override {
        uint32_t slot = 0;
        while (!free_.empty()) {
            const uint32_t candidate = free_.back();
            auto& meta = slots_[candidate];
            if (meta.state != SlotState::Free || reserved_.count(candidate)) {
                // 保守清理：保留槽或已分配槽不应留在空闲链。
                free_.pop_back();
                continue;
            }
            if (meta.generation == std::numeric_limits<uint32_t>::max()) {
                // 世代耗尽：退役该槽，永不复用。
                free_.pop_back();
                meta.state = SlotState::Retired;
                continue;
            }
            meta.generation += 1;
            meta.state = SlotState::Pending;
            meta.chunk = 0;
            meta.row = 0;
            slot = candidate;
            break;
        }
        if (slot == 0) {
            slot = static_cast<uint32_t>(slots_.size());
            SlotMeta meta;
            meta.generation = 1;
            meta.state = SlotState::Pending;
            slots_.push_back(meta);
        }
        return EntityId{slot, slots_[slot].generation};
    }

    bool insert(EntityId id, const EntityPayload& payload) override {
        if (!id.valid() || id.slot > slots_.size())
            return false;
        const T* value = std::get_if<T>(&payload);
        if (!value || value->header.id != id)
            return false;
        if (id.slot == slots_.size()) {
            // 追加式分配：外部用 next id（slot_count, 1）直接插入。
            if (id.generation != 1)
                return false;
            SlotMeta meta;
            meta.generation = 1;
            meta.state = SlotState::Pending;
            slots_.push_back(meta);
        }
        auto& meta = slots_[id.slot];
        if (meta.generation != id.generation || meta.state != SlotState::Pending)
            return false;
        append_row(id.slot, *value);
        meta.state = SlotState::Alive;
        ++alive_;
        return true;
    }

    bool replace(EntityId id, const EntityPayload& payload) override {
        if (!id.valid() || id.slot >= slots_.size())
            return false;
        const T* value = std::get_if<T>(&payload);
        if (!value || value->header.id != id)
            return false;
        auto& meta = slots_[id.slot];
        if (meta.generation != id.generation || meta.state != SlotState::Alive)
            return false;
        if (meta.chunk >= chunks_.size())
            return false;
        Chunk& chunk = writable_chunk(meta.chunk);
        if (meta.row >= chunk.used)
            return false;
        chunk.rows[meta.row].value = *value;
        return true;
    }

    bool erase(EntityId id) override {
        if (!id.valid() || id.slot >= slots_.size())
            return false;
        auto& meta = slots_[id.slot];
        if (meta.generation != id.generation || meta.state != SlotState::Alive)
            return false;
        remove_row(meta);
        meta.state = SlotState::Free;
        meta.chunk = 0;
        meta.row = 0;
        --alive_;
        if (!reserved_.count(id.slot))
            free_.push_back(id.slot);
        return true;
    }

    bool restore(EntityId id, const EntityPayload& payload) override {
        if (!id.valid() || id.slot >= slots_.size())
            return false;
        const T* value = std::get_if<T>(&payload);
        if (!value || value->header.id != id)
            return false;
        auto& meta = slots_[id.slot];
        if (meta.generation != id.generation || meta.state == SlotState::Alive)
            return false;
        if (meta.state == SlotState::Retired)
            return false;
        // 从空闲链移除（若仍在）。
        auto it = std::find(free_.begin(), free_.end(), id.slot);
        if (it != free_.end())
            free_.erase(it);
        meta.state = SlotState::Pending;
        append_row(id.slot, *value);
        meta.state = SlotState::Alive;
        ++alive_;
        return true;
    }

    void reserve(EntityId id) override {
        if (!id.valid() || id.slot >= slots_.size())
            return;
        reserved_.insert(id.slot);
        auto it = std::find(free_.begin(), free_.end(), id.slot);
        if (it != free_.end())
            free_.erase(it);
    }

    void release(EntityId id) override {
        if (!id.valid() || id.slot >= slots_.size())
            return;
        reserved_.erase(id.slot);
        const auto& meta = slots_[id.slot];
        if (meta.state == SlotState::Free && !reserved_.count(id.slot))
            free_.push_back(id.slot);
    }

    void for_each_ref(const std::function<void(EntityPayloadRef)>& fn) const override {
        for (uint32_t c = 0; c < chunks_.size(); ++c) {
            const auto& chunk = chunks_[c];
            for (uint32_t row = 0; row < chunk->used; ++row) {
                const auto& value = chunk->rows[row].value;
                fn(EntityPayloadRef{std::cref(value)});
            }
        }
    }

    std::shared_ptr<PoolBase> clone() const override {
        auto copy = std::make_shared<Pool<T>>(*this);
        copy->slots_ = slots_;   // 槽表值拷贝（写者独占）
        copy->free_ = free_;
        copy->reserved_ = reserved_;
        // chunks_ 共享：写者首次触及某块时才复制。
        return copy;
    }

    const T* find(EntityId id) const {
        if (!id.valid() || id.slot >= slots_.size())
            return nullptr;
        const auto& meta = slots_[id.slot];
        if (meta.state != SlotState::Alive || meta.generation != id.generation)
            return nullptr;
        if (meta.chunk >= chunks_.size())
            return nullptr;
        const auto& chunk = chunks_[meta.chunk];
        if (meta.row >= chunk->used)
            return nullptr;
        return &chunk->rows[meta.row].value;
    }

    // 测试/度量辅助
    uint32_t generation_of(uint32_t slot) const {
        return slot < slots_.size() ? slots_[slot].generation : 0;
    }
    bool alive_at(uint32_t slot) const {
        return slot < slots_.size() && slots_[slot].state == SlotState::Alive;
    }
    bool slot_reserved(uint32_t slot) const {
        return reserved_.count(slot) != 0;
    }
    // 仅用于生命周期边界测试：注入接近世代上限的槽。
    void set_generation_for_test(uint32_t slot, uint32_t generation) {
        if (slot < slots_.size())
            slots_[slot].generation = generation;
    }
    size_t free_slot_count() const {
        return free_.size();
    }

  private:
    enum class SlotState : uint8_t {
        Free,
        Pending,
        Alive,
        Retired
    };
    struct SlotMeta {
        uint32_t generation = 0;
        SlotState state = SlotState::Free;
        uint32_t chunk = 0;
        uint32_t row = 0;
    };
    struct Row {
        T value;
        uint32_t slot = 0;
    };
    struct Chunk {
        std::unique_ptr<Row[]> rows;
        uint32_t capacity = 0;
        uint32_t used = 0;
    };

    Chunk& writable_chunk(uint32_t index) {
        auto& ptr = chunks_[index];
        if (ptr.use_count() > 1) {
            auto copy = std::make_shared<Chunk>();
            copy->capacity = ptr->capacity;
            copy->used = ptr->used;
            copy->rows = std::make_unique<Row[]>(copy->capacity);
            for (uint32_t i = 0; i < ptr->used; ++i)
                copy->rows[i] = ptr->rows[i];
            ptr = std::move(copy);
        }
        return *ptr;
    }

    void append_row(uint32_t slot, const T& value) {
        if (chunks_.empty() || chunks_.back()->used == chunks_.back()->capacity) {
            auto chunk = std::make_shared<Chunk>();
            chunk->capacity = capacity_;
            chunk->used = 0;
            chunk->rows = std::make_unique<Row[]>(chunk->capacity);
            chunks_.push_back(std::move(chunk));
        }
        const uint32_t c = static_cast<uint32_t>(chunks_.size() - 1);
        Chunk& chunk = writable_chunk(c);
        const uint32_t row = chunk.used++;
        chunk.rows[row].value = value;
        chunk.rows[row].slot = slot;
        slots_[slot].chunk = c;
        slots_[slot].row = row;
    }

    void remove_row(const SlotMeta& meta) {
        if (meta.chunk >= chunks_.size())
            return;
        const uint32_t last_chunk_index = static_cast<uint32_t>(chunks_.size() - 1);
        Chunk& target = writable_chunk(meta.chunk);
        const uint32_t last_row = chunks_[last_chunk_index]->used - 1;
        if (meta.chunk == last_chunk_index) {
            // 同块内用末行填洞；被删行正好是末行时直接缩短。
            if (meta.row != last_row) {
                target.rows[meta.row] = target.rows[last_row];
                slots_[target.rows[meta.row].slot].row = meta.row;
            }
            target.used = last_row;
        } else {
            // 末行搬入空洞；目标块行数不变，末块行数减一。
            Chunk& last_chunk = writable_chunk(last_chunk_index);
            const Row moved = last_chunk.rows[last_row];
            target.rows[meta.row] = moved;
            slots_[moved.slot].chunk = meta.chunk;
            slots_[moved.slot].row = meta.row;
            last_chunk.used = last_row;
        }
        if (!chunks_.empty() && chunks_.back()->used == 0 && chunks_.size() > 1) {
            // 末尾空块回收；若快照仍持有该块，其自身引用继续存活。
            chunks_.pop_back();
        }
    }

    PoolConfig config_;
    uint32_t capacity_ = 1;
    std::vector<SlotMeta> slots_;
    std::vector<std::shared_ptr<Chunk>> chunks_;
    std::vector<uint32_t> free_;
    std::unordered_set<uint32_t> reserved_;
    size_t alive_ = 0;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_POOL_HPP
