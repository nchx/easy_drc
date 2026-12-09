#ifndef EASYDRC_IO_ODB_SOURCE_HPP
#define EASYDRC_IO_ODB_SOURCE_HPP

#include "../db/source.hpp"

#include <filesystem>

namespace easydrc::io {

// 包指纹：所有相对路径 + 原始字节（路径长度前缀，顺序稳定）。
std::string package_fingerprint(const db::SourceRecordStore::Files& files);

// 读取目录中的 ODB++ 源文件；对 .Z/.gz 成员用 libarchive 解码文本证据。
db::SourceRecordStore::Files capture_odb_source(const std::filesystem::path& root);

} // namespace easydrc::io

#endif // EASYDRC_IO_ODB_SOURCE_HPP
