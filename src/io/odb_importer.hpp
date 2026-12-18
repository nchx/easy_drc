// ============================================================================
// easydrc/io/odb_importer.hpp — ODB++ 源导入
//
// 职责：
//   - 在进程内解压归档和压缩成员，再交给 OdbDesign FileModel 解析
//   - 把 OdbDesign 的 matrix/stephdr/profile/features/components/netlists/eda
//     映射为 EasyDRC db 实体（KLayout db 几何类型）
//   - 填充来源账本（输入指纹、相对文件、类别、解析状态）
//   - 在临时 Store 中批量构建，完整校验后一次发布到文档
//
// 不负责：写出；几何材料合成（由几何和规则层解析）。
// ============================================================================
#ifndef EASYDRC_IO_ODB_IMPORTER_HPP
#define EASYDRC_IO_ODB_IMPORTER_HPP

#include "../db/document.hpp"

#include <filesystem>
#include <functional>
#include <string>

namespace easydrc::io {

// 取消检查：返回 true 时停止解析并丢弃临时构建器，文档不变。
using CancelCheck = std::function<bool()>;

enum class ParserLifetime { ReleaseConverted, KeepUntilCommit };

// 单文件/单项解析结果（逐项检测是否解析成功）
struct ParseItem {
    std::string file; // 相对文件路径（如 steps/pcb/layers/top/features）
    db::RecordCategory category = db::RecordCategory::Unknown;
    db::ParseStatus status = db::ParseStatus::NotParsed; // Ok / OkWithUnknown / Failed
    std::string diagnostic;                              // 失败/警告诊断
};

// 导入结果
struct ImportResult {
    bool ok = false;
    std::string error;
    size_t features = 0; // 导入的 feature 实体数
    size_t layers = 0;   // 导入的层定义数
    size_t nets = 0;     // 导入的网络意图数
    size_t drills = 0;   // 导入的钻孔数
    size_t components = 0;
    size_t instances = 0;      // STEP-REPEAT 展开的 Step 实例数
    size_t unknown_records = 0; // 未知/未识别记录（账本）

    // 逐项解析账本：每一项对应一个源文件（matrix/misc/stephdr/features/...）
    std::vector<ParseItem> items;

    // 便捷：所有项均未 Failed
    bool all_parsed() const {
        for (const auto& it : items)
            if (it.status == db::ParseStatus::Failed)
                return false;
        return true;
    }
};

// 从 ODB++ 目录导入（目录须含 matrix/matrix 与 steps/<step>/...）。
// 层目录名与 matrix.NAME 按 ASCII 大小写无关匹配；Feature.layer 使用
// matrix 原始层名，SourceLocator.file 保留实际路径。大小写歧义拒绝提交。
// 系统临时目录不可用时，可在 temporary_fallback 下创建临时子目录。
ImportResult import_odb_directory(easydrc::db::PcbDocument& doc,
                                  const std::filesystem::path& root,
                                  const std::string& operator_id = "importer",
                                  CancelCheck cancelled = {},
                                  const std::filesystem::path& temporary_fallback = {},
                                  ParserLifetime lifetime = ParserLifetime::ReleaseConverted);

// 从单文件归档导入（.tgz/.tar.gz/.zip/.Z；受控解包到临时目录后导入）。
ImportResult import_odb_archive(easydrc::db::PcbDocument& doc,
                                const std::filesystem::path& archive,
                                const std::string& operator_id = "importer",
                                CancelCheck cancelled = {},
                                const std::filesystem::path& temporary_fallback = {},
                                ParserLifetime lifetime = ParserLifetime::ReleaseConverted);

} // namespace easydrc::io

#endif // EASYDRC_IO_ODB_IMPORTER_HPP
