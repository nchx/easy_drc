#ifndef EASYDRC_IO_ODB_SOURCE_HPP
#define EASYDRC_IO_ODB_SOURCE_HPP

#include "../db/source.hpp"

#include <filesystem>
#include <functional>

namespace easydrc::io {

// 包指纹：所有相对路径 + 原始字节（路径长度前缀，顺序稳定）。
std::string package_fingerprint(const db::SourceRecordStore::Files& files);

// 读取目录中的 ODB++ 源文件；对 .Z/.gz 成员用 libarchive 解码文本证据。
db::SourceRecordStore::Files capture_odb_source(
    const std::filesystem::path& root, std::vector<std::string>* directories = nullptr);

// Stream a gzip-compressed tar. The sink must accept the complete block or return false.
// Throws on invalid source data, compression or output failure.
using OdbSink = std::function<bool(const void*, size_t)>;
void write_odb_tgz(const db::SourceRecordStore& source, OdbSink sink);

// 在独立临时目录中解压输入，必要时为 FileModel 准备 .Z/.gz 的明文副本。
class OdbInput {
public:
    OdbInput() = default;
    OdbInput(const OdbInput&) = delete;
    OdbInput& operator=(const OdbInput&) = delete;
    ~OdbInput();

    std::filesystem::path prepare(const std::filesystem::path& source,
                                  const std::filesystem::path& temporary_fallback);
    db::SourceRecordStore::Files files;
    std::vector<std::string> directories;

private:
    std::filesystem::path temporary_root_;
};

} // namespace easydrc::io

#endif // EASYDRC_IO_ODB_SOURCE_HPP
