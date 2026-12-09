// ============================================================================
// easydrc/db/builder.hpp — 批量构建器（技术方案 §4/§6）
//
// 导入或内存构建在独立 Store 中分配身份并写入实体；全部完成、引用解析和
// 校验通过后由 PcbDocument::adopt 一次发布。失败/取消时丢弃整个 Store，
// 现有文档不变。格式适配器（ODB++/IPC-2581）与内存构建器共用该入口。
// ============================================================================
#ifndef EASYDRC_DB_BUILDER_HPP
#define EASYDRC_DB_BUILDER_HPP

#include "entities.hpp"
#include "source.hpp"
#include "state.hpp"
#include "store.hpp"

#include <memory>
#include <stdexcept>

namespace easydrc::db {

class DocumentBuilder final {
  public:
    explicit DocumentBuilder(PoolConfig config = {})
        : store_(std::make_shared<Store>(config)) {
    }

    EntityId allocate(EntityType type) {
        return store_->allocate(type);
    }

    // 插入已由 allocate() 预留 ID 的实体。
    bool insert(EntityPayload payload) {
        auto& header = mutable_header(payload);
        if (!header.id.valid())
            header.id = allocate(payload_type(payload));
        if (header.type == EntityType::Unknown)
            header.type = payload_type(payload);
        return store_->insert_at(header.id, payload);
    }

    // 分配并插入，返回新身份。
    EntityId add(EntityPayload payload) {
        if (!mutable_header(payload).id.valid())
            mutable_header(payload).id = allocate(payload_type(payload));
        const auto id = mutable_header(payload).id;
        return insert(std::move(payload)) ? id : EntityId{};
    }

    // 完成构建：交出 Store（只能一次）。
    std::shared_ptr<Store> finish() {
        if (!store_)
            throw std::logic_error("DocumentBuilder already finished");
        auto store = std::move(store_);
        store_.reset();
        return store;
    }

    const Store& store() const {
        if (!store_)
            throw std::logic_error("DocumentBuilder already finished");
        return *store_;
    }
    Store& store() {
        if (!store_)
            throw std::logic_error("DocumentBuilder already finished");
        return *store_;
    }

    // 来源账本与清单由适配器填充，随 adopt 一起发布。
    SourceRecordStore sources;
    ProjectManifest manifest;

  private:
    std::shared_ptr<Store> store_;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_BUILDER_HPP
