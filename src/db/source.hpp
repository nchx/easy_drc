// ============================================================================
// easydrc/db/source.hpp — SourceLocator 与来源账本（技术方案 §2/§6）
//
// 三类身份之一：SourceLocator = 输入指纹 + 相对文件 + 记录类别/序号 + 字节范围。
// 保留源字节、记录位置、解析状态与未知内容（不覆盖原字节）。
// ============================================================================
#ifndef EASYDRC_DB_SOURCE_HPP
#define EASYDRC_DB_SOURCE_HPP

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace easydrc::db {

// 内容指纹（规范化/原始字节的 SHA-256 十六进制小写字符串）
using Fingerprint = std::string;

// 记录类别（源文件记录族）
enum class RecordCategory {
    Matrix,     // matrix/matrix
    StepHeader, // stephdr
    EdaData,    // eda/data（网络/引脚/封装）
    Features,   // layers/<layer>/features
    Components, // layers/<layer>/components
    Netlist,    // netlists/<netlist>
    AttrList,   // attrlist
    Tools,      // tools
    Profile,    // profile
    MiscInfo,   // misc/info
    Symbol,     // symbols/<sym>/features
    Unknown,
};

inline const char* to_string(RecordCategory c) {
    switch (c) {
    case RecordCategory::Matrix:
        return "matrix";
    case RecordCategory::StepHeader:
        return "stephdr";
    case RecordCategory::EdaData:
        return "eda";
    case RecordCategory::Features:
        return "features";
    case RecordCategory::Components:
        return "components";
    case RecordCategory::Netlist:
        return "netlist";
    case RecordCategory::AttrList:
        return "attrlist";
    case RecordCategory::Tools:
        return "tools";
    case RecordCategory::Profile:
        return "profile";
    case RecordCategory::MiscInfo:
        return "misc";
    case RecordCategory::Symbol:
        return "symbol";
    case RecordCategory::Unknown:
        return "unknown";
    }
    return "unknown";
}

// 解析状态（账本：解析成功 ≠ 完整可检查）
enum class ParseStatus {
    NotParsed,     // 尚未尝试
    Ok,            // 已解析且无诊断
    OkWithUnknown, // 已解析但存在未知/未识别记录（L3 边界）
    Failed,        // 解析失败
};

// 来源位置：指向原证据的字节范围
struct SourceLocator {
    Fingerprint fingerprint; // 输入内容指纹（SHA-256）
    std::string file;        // 相对文件路径（如 steps/pcb/layers/top/features）
    RecordCategory category = RecordCategory::Unknown;
    int64_t ordinal = -1;    // 记录类别内序号（自 0 起，-1 = 未指定）
    int64_t byte_begin = -1; // 可用字节范围起始（含）
    int64_t byte_end = -1;   // 可用字节范围结束（不含；-1 = 到文件尾）

    bool operator==(const SourceLocator& o) const {
        return fingerprint == o.fingerprint && file == o.file &&
               category == o.category && ordinal == o.ordinal &&
               byte_begin == o.byte_begin && byte_end == o.byte_end;
    }
    bool operator<(const SourceLocator& o) const {
        return std::tie(fingerprint, file, ordinal, byte_begin, byte_end) <
               std::tie(o.fingerprint, o.file, o.ordinal, o.byte_begin, o.byte_end);
    }
};

// 来源账本中的单条记录（原始证据）
struct SourceRecord {
    SourceLocator locator;
    ParseStatus status = ParseStatus::NotParsed;
    std::string diagnostic; // 失败/未知诊断（可为空）
};

// 来源账本（SourceRecordStore）。快照共享不可变记录向量以避免整份复制。
class SourceRecordStore {
  public:
    struct File {
        std::shared_ptr<const std::string> bytes; // exact compressed/original bytes
        std::shared_ptr<const std::string> text;  // decoded record stream
    };
    using Files = std::map<std::string, File>;

    SourceRecordStore() = default;

    void set_files(Files files) {
        files_ = std::move(files);
    }
    const Files& files() const {
        return files_;
    }
    void set_directories(std::vector<std::string> paths) { directories_ = std::move(paths); }
    const std::vector<std::string>& directories() const { return directories_; }
    void set_origin(std::string origin) {
        origin_ = std::move(origin);
    }
    const std::string& origin() const {
        return origin_;
    }
    void set_fingerprint(Fingerprint fp) {
        fingerprint_ = std::move(fp);
    }
    const Fingerprint& fingerprint() const {
        return fingerprint_;
    }

    // 添加/更新一条来源记录（写时复制）
    void record(SourceRecord rec) {
        if (records_.use_count() != 1)
            records_ = std::make_shared<std::vector<SourceRecord>>(*records_);
        records_->push_back(std::move(rec));
    }

    // 未知内容统计（账本：Unknown 类别或 OkWithUnknown/Failed 状态）
    size_t unknown_count() const {
        size_t n = 0;
        for (const auto& r : *records_)
            if (r.locator.category == RecordCategory::Unknown ||
                r.status == ParseStatus::OkWithUnknown || r.status == ParseStatus::Failed)
                ++n;
        return n;
    }

    size_t failed_count() const {
        size_t n = 0;
        for (const auto& r : *records_)
            if (r.status == ParseStatus::Failed)
                ++n;
        return n;
    }

  private:
    Files files_;
    std::vector<std::string> directories_;
    std::string origin_;
    Fingerprint fingerprint_;
    std::shared_ptr<std::vector<SourceRecord>> records_ = std::make_shared<std::vector<SourceRecord>>();
};

} // namespace easydrc::db

#endif // EASYDRC_DB_SOURCE_HPP
