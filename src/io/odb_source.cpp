#include "odb_source.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <array>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace easydrc::io {
namespace {

uint32_t rotr(uint32_t value, int bits) {
    return (value >> bits) | (value << (32 - bits));
}

std::filesystem::path absolute_path(const std::filesystem::path& path) {
    std::error_code error;
    auto result = std::filesystem::absolute(path, error);
    return error ? path : result;
}

std::filesystem::path extended_path(const std::filesystem::path& path) {
#ifdef _WIN32
    auto text = absolute_path(path).wstring();
    if (text.rfind(L"\\\\?\\", 0) == 0)
        return std::filesystem::path(text);
    if (text.rfind(L"\\\\", 0) == 0)
        return std::filesystem::path(L"\\\\?\\UNC\\" + text.substr(2));
    return std::filesystem::path(L"\\\\?\\" + text);
#else
    return path;
#endif
}

std::string read(const std::filesystem::path& path) {
    std::ifstream file(extended_path(path), std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot read source: " + path.string());
    std::ostringstream stream;
    stream << file.rdbuf();
    if (file.bad())
        throw std::runtime_error("source read failed: " + path.string());
    return stream.str();
}

std::string sha256(const std::string& bytes) {
    static constexpr uint32_t k[] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::string padded = bytes;
    const uint64_t bits = uint64_t(padded.size()) * 8;
    padded.push_back(char(0x80));
    while (padded.size() % 64 != 56)
        padded.push_back(0);
    for (int i = 7; i >= 0; --i)
        padded.push_back(char(bits >> (i * 8)));

    std::array<uint32_t, 8> hash = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (size_t pos = 0; pos < padded.size(); pos += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = 0;
            for (int j = 0; j < 4; ++j)
                w[i] = (w[i] << 8) | uint8_t(padded[pos + i * 4 + j]);
        }
        for (int i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3)) +
                   w[i - 7] + (rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10));
        auto a = hash[0], b = hash[1], c = hash[2], d = hash[3];
        auto e = hash[4], f = hash[5], g = hash[6], h = hash[7];
        for (int i = 0; i < 64; ++i) {
            auto t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) +
                      ((e & f) ^ (~e & g)) + k[i] + w[i];
            auto t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) +
                      ((a & b) ^ (a & c) ^ (b & c));
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        hash[0] += a;
        hash[1] += b;
        hash[2] += c;
        hash[3] += d;
        hash[4] += e;
        hash[5] += f;
        hash[6] += g;
        hash[7] += h;
    }

    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (auto value : hash)
        output << std::setw(8) << value;
    return output.str();
}

} // namespace

std::string package_fingerprint(const db::SourceRecordStore::Files& files) {
    std::string text;
    for (const auto& [path, file] : files) {
        if (!file.bytes || !file.text)
            throw std::runtime_error("incomplete source file evidence: " + path);
        text += std::to_string(path.size()) + ":" + path + ":" + sha256(*file.bytes) + "\n";
    }
    return sha256(text);
}

db::SourceRecordStore::Files capture_odb_source(const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    db::SourceRecordStore::Files files;
    const auto scan_root = extended_path(root);
    for (const auto& entry : fs::recursive_directory_iterator(scan_root)) {
        if (fs::is_symlink(entry.symlink_status()))
            throw std::runtime_error("source symlink forbidden");
        if (entry.is_directory())
            continue;
        if (!entry.is_regular_file())
            throw std::runtime_error("source special file forbidden");

        auto bytes = std::make_shared<const std::string>(read(entry.path()));
        auto text = bytes;
        const auto extension = entry.path().extension().string();
        auto plain = entry.path();
        plain.replace_extension();
        // 有些厂商包在权威明文文件旁保留了空/失效的压缩 sidecar；保留原始字节，
        // 仅在明文不存在时才解压出文本证据。
        if ((extension == ".Z" || extension == ".z" || extension == ".gz") &&
            !fs::is_regular_file(plain)) {
            auto* archive = archive_read_new();
            archive_read_support_filter_all(archive);
            archive_read_support_format_raw(archive);
            std::string decoded;
            archive_entry* archive_entry = nullptr;
            bool ok = archive_read_open_memory(archive, bytes->data(), bytes->size()) == ARCHIVE_OK &&
                      archive_read_next_header(archive, &archive_entry) == ARCHIVE_OK;
            char buffer[65536];
            la_ssize_t count = 0;
            if (ok) {
                while ((count = archive_read_data(archive, buffer, sizeof(buffer))) > 0)
                    decoded.append(buffer, size_t(count));
            }
            if (!ok || count < 0) {
                std::string error = archive_error_string(archive) ? archive_error_string(archive)
                                                                  : "decode failed";
                archive_read_free(archive);
                throw std::runtime_error(entry.path().string() + ": " + error);
            }
            archive_read_free(archive);
            text = std::make_shared<const std::string>(std::move(decoded));
        }
        files.emplace(entry.path().lexically_relative(scan_root).generic_string(),
                      db::SourceRecordStore::File{bytes, text});
    }
    return files;
}

} // namespace easydrc::io
