// ============================================================================
// easydrc/db/store.hpp — 多类型对象池集合（技术方案 §3）
//
// Store 是“分类型池”的聚合：每种载荷类型一个 Pool<T>。
// 快照语义：clone() 只复制池对象与槽表，块数据通过 shared_ptr 共享；
// 写者第一次触及某个池/块时才复制（copy-on-write）。
// ============================================================================
#ifndef EASYDRC_DB_STORE_HPP
#define EASYDRC_DB_STORE_HPP

#include "pool.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace easydrc::db {

class Store {
  public:
    explicit Store(PoolConfig config = {}) : config_(config) {
        make_pools<0>();
    }

    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // 创建可写副本：复制槽表/空闲链，共享数据块。
    std::shared_ptr<Store> clone() const {
        auto copy = std::shared_ptr<Store>(new Store(PrivateTag{}, config_));
        copy->pools_ = pools_;
        return copy;
    }

    const PoolConfig& config() const {
        return config_;
    }

    // ── 查询（只读）────────────────────────────────────────────────────
    template <class T>
    const T* find(EntityId id) const {
        return typed<T>().find(id);
    }

    const void* payload(EntityId id, EntityType type) const {
        const auto index = type_index(type);
        if (!index)
            return nullptr;
        return pools_[*index]->payload(id);
    }

    bool contains(EntityId id, EntityType type) const {
        return payload(id, type) != nullptr;
    }

    // 扫描各池定位 ID（类型未知时使用；只在命令校验/诊断的热路径外使用）。
    std::optional<std::pair<EntityType, const void*>> find_any(EntityId id) const {
        for (size_t i = 0; i < pools_.size(); ++i) {
            if (const void* value = pools_[i]->payload(id))
                return std::make_pair(kPayloadTypes[i], value);
        }
        return std::nullopt;
    }

    // 复制指定实体为类型化载荷（历史/变更集使用）。
    std::optional<EntityPayload> copy_payload(EntityId id) const {
        const auto found = find_any(id);
        if (!found)
            return std::nullopt;
        return copy_payload(id, found->first);
    }
    std::optional<EntityPayload> copy_payload(EntityId id, EntityType type) const {
        if (!type_index(type))
            return std::nullopt;
#define EASYDRC_COPY_CASE(NAME)                                      \
    if (type == EntityType::NAME) {                                  \
        if (const auto* value = find<NAME>(id))                      \
            return EntityPayload{*value};                            \
        return std::nullopt;                                         \
    }
        EASYDRC_COPY_CASE(LineStroke)
        EASYDRC_COPY_CASE(ArcStroke)
        EASYDRC_COPY_CASE(Flash)
        EASYDRC_COPY_CASE(Surface)
        EASYDRC_COPY_CASE(TextGraphic)
        EASYDRC_COPY_CASE(Drill)
        EASYDRC_COPY_CASE(Component)
        EASYDRC_COPY_CASE(Pin)
        EASYDRC_COPY_CASE(SpatialConstraint)
        EASYDRC_COPY_CASE(StepDefinition)
        EASYDRC_COPY_CASE(LayerDefinition)
        EASYDRC_COPY_CASE(SymbolDefinition)
        EASYDRC_COPY_CASE(FootprintDefinition)
        EASYDRC_COPY_CASE(ModelAsset)
        EASYDRC_COPY_CASE(ModelBinding)
        EASYDRC_COPY_CASE(NetIntent)
        EASYDRC_COPY_CASE(StepInstance)
#undef EASYDRC_COPY_CASE
        return std::nullopt;
    }

    template <class T>
    const Pool<T>& typed() const {
        const auto index = type_index(entity_type_of<T>::value);
        return *static_cast<const Pool<T>*>(pools_[*index].get());
    }

    template <class T>
    Pool<T>& typed_mutable() {
        auto index = *type_index(entity_type_of<T>::value);
        ensure_writable(index);
        return *static_cast<Pool<T>*>(pools_[index].get());
    }

    // 池接口（构建器/诊断用）
    PoolBase& pool(EntityType type) {
        const auto index = type_index(type);
        if (!index)
            throw std::invalid_argument("not a payload type");
        ensure_writable(*index);
        return *pools_[*index];
    }
    const PoolBase& pool(EntityType type) const {
        const auto index = type_index(type);
        if (!index)
            throw std::invalid_argument("not a payload type");
        return *pools_[*index];
    }
    std::shared_ptr<PoolBase> pool_ptr(EntityType type) const {
        const auto index = type_index(type);
        return index ? pools_[*index] : nullptr;
    }

    size_t size() const {
        size_t n = 0;
        for (const auto& pool : pools_)
            n += pool->size();
        return n;
    }
    size_t size(EntityType type) const {
        return type_index(type) ? pools_[*type_index(type)]->size() : 0;
    }
    size_t slot_count(EntityType type) const {
        return type_index(type) ? pools_[*type_index(type)]->slot_count() : 0;
    }
    size_t chunk_count(EntityType type) const {
        return type_index(type) ? pools_[*type_index(type)]->chunk_count() : 0;
    }
    size_t memory_bytes() const {
        size_t n = 0;
        for (const auto& pool : pools_)
            n += pool->memory_bytes();
        return n;
    }

    // ── 变更（写时复制）────────────────────────────────────────────────
    EntityId allocate(EntityType type) {
        const auto index = type_index(type);
        if (!index)
            return {};
        ensure_writable(*index);
        return pools_[*index]->allocate();
    }

    // 插入新载荷：自动分配 ID 并写回 payload.header.id。
    EntityId add(EntityPayload payload) {
        const auto type = payload_type(payload);
        const auto index = type_index(type);
        if (!index)
            return {};
        ensure_writable(*index);
        const EntityId id = pools_[*index]->allocate();
        mutable_header(payload).id = id;
        if (mutable_header(payload).type == EntityType::Unknown)
            mutable_header(payload).type = type;
        if (!pools_[*index]->insert(id, payload))
            return {};
        return id;
    }

    // 插入到已由 allocate() 预留的 ID。
    bool insert_at(EntityId id, const EntityPayload& payload) {
        const auto type = payload_type(payload);
        const auto index = type_index(type);
        if (!index)
            return false;
        ensure_writable(*index);
        return pools_[*index]->insert(id, payload);
    }

    bool replace(EntityId id, const EntityPayload& payload) {
        const auto type = payload_type(payload);
        const auto index = type_index(type);
        if (!index)
            return false;
        ensure_writable(*index);
        return pools_[*index]->replace(id, payload);
    }

    bool erase(EntityId id, EntityType type) {
        const auto index = type_index(type);
        if (!index)
            return false;
        ensure_writable(*index);
        return pools_[*index]->erase(id);
    }

    // 撤销删除：以原 ID 原位恢复（要求槽未被复用且世代一致）。
    bool restore(EntityId id, const EntityPayload& payload) {
        const auto type = payload_type(payload);
        const auto index = type_index(type);
        if (!index)
            return false;
        ensure_writable(*index);
        return pools_[*index]->restore(id, payload);
    }

    void reserve(EntityId id, EntityType type) {
        const auto index = type_index(type);
        if (!index)
            return;
        ensure_writable(*index);
        pools_[*index]->reserve(id);
    }
    void release(EntityId id, EntityType type) {
        const auto index = type_index(type);
        if (!index)
            return;
        ensure_writable(*index);
        pools_[*index]->release(id);
    }

    // 遍历全部实体（按类型顺序、池内行顺序）；不复制载荷。
    template <class Fn>
    void for_each(Fn&& fn) const {
        for (const auto& pool : pools_)
            pool->for_each_ref([&](EntityPayloadRef ref) { fn(ref); });
    }

  private:
    struct PrivateTag {};
    Store(PrivateTag, PoolConfig config) : config_(config) {
        make_pools<0>();
    }

    template <size_t I>
    void make_pools() {
        if constexpr (I < kPayloadTypeCount) {
            using T = std::variant_alternative_t<I, EntityPayload>;
            pools_[I] = std::make_shared<Pool<T>>(config_);
            make_pools<I + 1>();
        }
    }

    void ensure_writable(size_t index) {
        if (pools_[index].use_count() > 1)
            pools_[index] = pools_[index]->clone();
    }

    PoolConfig config_;
    std::array<std::shared_ptr<PoolBase>, kPayloadTypeCount> pools_;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_STORE_HPP
