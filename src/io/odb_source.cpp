#include "odb_source.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <array>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace easydrc::io {
namespace {

namespace fs = std::filesystem;
using ArchiveReader = std::unique_ptr<archive, decltype(&archive_read_free)>;

std::string archive_error(archive* reader) {
    const char* error = archive_error_string(reader);
    return error ? error : "libarchive read failed";
}

void enable_odb_filters(archive* reader) {
    archive_read_support_filter_compress(reader);
    archive_read_support_filter_gzip(reader);
}

std::string decode_member(const std::string& bytes, const fs::path& path) {
    ArchiveReader reader(archive_read_new(), archive_read_free);
    enable_odb_filters(reader.get());
    archive_read_support_format_raw(reader.get());
    archive_entry* entry = nullptr;
    if (archive_read_open_memory(reader.get(), bytes.data(), bytes.size()) != ARCHIVE_OK ||
        archive_read_next_header(reader.get(), &entry) != ARCHIVE_OK || archive_filter_count(reader.get()) < 2)
        throw std::runtime_error(path.string() + ": " + archive_error(reader.get()));

    std::string decoded;
    char buffer[65536];
    la_ssize_t count;
    while ((count = archive_read_data(reader.get(), buffer, sizeof(buffer))) > 0)
        decoded.append(buffer, size_t(count));
    if (count < 0)
        throw std::runtime_error(path.string() + ": " + archive_error(reader.get()));
    return decoded;
}

bool compressed_member(const fs::path& path) {
    const auto extension = path.extension();
    return extension == ".Z" || extension == ".z" || extension == ".gz";
}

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

void extract_archive(const fs::path& source, const fs::path& destination) {
    ArchiveReader reader(archive_read_new(), archive_read_free);
    enable_odb_filters(reader.get());
    archive_read_support_format_tar(reader.get());
    archive_read_support_format_zip(reader.get());
    const auto input = extended_path(source);
#ifdef _WIN32
    const auto opened = archive_read_open_filename_w(reader.get(), input.c_str(), 65536);
#else
    const auto opened = archive_read_open_filename(reader.get(), input.c_str(), 65536);
#endif
    if (opened != ARCHIVE_OK)
        throw std::runtime_error(source.string() + ": " + archive_error(reader.get()));

    archive_entry* entry = nullptr;
    int status;
    while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
        const char* name = archive_entry_pathname_utf8(entry);
        if (!name)
            throw std::runtime_error("Invalid archive entry name");
        const auto relative = fs::u8path(name);
        if (relative.empty() || relative.has_root_path())
            throw std::runtime_error("Invalid archive entry path: " + std::string(name));
        for (const auto& part : relative)
            if (part == ".." || part.native().find(fs::path(":").native()) != fs::path::string_type::npos)
                throw std::runtime_error("Invalid archive entry path: " + std::string(name));

        const auto output = extended_path(destination / relative.lexically_normal());
        const auto type = archive_entry_filetype(entry);
        if (archive_entry_symlink(entry) || archive_entry_hardlink(entry) ||
            (type != AE_IFDIR && type != AE_IFREG))
            throw std::runtime_error("Unsupported archive entry: " + std::string(name));
        if (type == AE_IFDIR) {
            fs::create_directories(output);
            continue;
        }
        fs::create_directories(output.parent_path());
        std::ofstream file(output, std::ios::binary | std::ios::trunc);
        if (!file)
            throw std::runtime_error("Cannot extract archive entry: " + std::string(name));
        char buffer[65536];
        la_ssize_t count;
        while ((count = archive_read_data(reader.get(), buffer, sizeof(buffer))) > 0)
            file.write(buffer, count);
        if (count < 0)
            throw std::runtime_error(std::string(name) + ": " + archive_error(reader.get()));
        file.close();
        if (!file)
            throw std::runtime_error("Cannot write archive entry: " + std::string(name));
    }
    if (status != ARCHIVE_EOF)
        throw std::runtime_error(source.string() + ": " + archive_error(reader.get()));
}

fs::path create_temporary_root_in(const fs::path& parent) {
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto path = parent / ("easydrc-odb-" + std::to_string(random()) + "-" + std::to_string(random()));
        if (fs::create_directory(path))
            return path;
    }
    throw fs::filesystem_error("Cannot allocate a unique directory", parent,
                               std::make_error_code(std::errc::file_exists));
}

fs::path create_temporary_root(const fs::path& fallback) {
    try {
        return create_temporary_root_in(fs::temp_directory_path());
    } catch (const fs::filesystem_error& temp_error) {
        std::string message = std::string("Cannot create temporary ODB++ directory: ") + temp_error.what();
        if (!fallback.empty()) {
            try {
                fs::create_directories(fallback);
                return create_temporary_root_in(fallback);
            } catch (const fs::filesystem_error& cache_error) {
                message += std::string("; fallback: ") + cache_error.what();
            }
        }
        throw std::runtime_error(message);
    }
}

fs::path design_root(const fs::path& directory) {
    const auto is_design = [](const fs::path& path) {
        return fs::is_regular_file(path / "matrix" / "matrix") && fs::is_directory(path / "steps");
    };
    if (is_design(directory))
        return directory;

    auto wrapper = directory;
    for (;;) {
        fs::path root, child;
        size_t children = 0;
        for (const auto& entry : fs::directory_iterator(wrapper)) {
            if (entry.is_symlink() || !entry.is_directory() || entry.path().filename() == "__MACOSX")
                continue;
            child = entry.path();
            ++children;
            if (is_design(child)) {
                if (!root.empty())
                    throw std::runtime_error("Multiple ODB++ designs found, select a single job folder");
                root = child;
            }
        }
        if (!root.empty()) return root;
        if (children != 1) break;
        wrapper = child;
    }
    throw std::runtime_error("ODB++ design not found (expected matrix/matrix and steps/)");
}

// OdbDesign expects an attribute token even when an exporter omits the
// optional tail. NET and PKG consume the first ';' when reading the name/yMax.
// Only change the parser copy; original bytes and source line numbers survive.
std::string parser_copy(const fs::path& path, const std::string& text) {
    const auto file = path.filename();
    const bool features = file == "features" || file == "profile";
    const bool components = file == "components";
    const bool eda = file == "data" && path.parent_path().filename() == "eda";
    const bool tools = file == "tools";
    if (!features && !components && !eda && !tools) return {};
    std::string output;
    size_t copied = 0;
    for (size_t start = 0; start < text.size();) {
        const auto newline = text.find('\n', start);
        auto line = std::string_view(text).substr(start, newline - start);
        start = newline == std::string::npos ? text.size() : newline + 1;
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string_view::npos) continue;
        line.remove_prefix(first);
        if (tools) {
            // These EasyEDA tool extensions are absent from the SDK's ToolsRecord.
            // Keep them verbatim in the source ledger; holes/slots use feature geometry.
            const auto key = line.substr(0, line.find_first_of("= \t"));
            if (key == "SHAPE" || key == "ORIG_SIZE" || key == "SLOT_LENGTH" || key == "FREEZE") {
                const auto pos = size_t(line.data() - text.data());
                output.append(text, copied, pos - copied);
                output += '#';
                copied = pos;
            }
            continue;
        }
        const auto space = line.find_first_of(" \t");
        if (space == std::string_view::npos) continue;
        const auto token = line.substr(0, space);
        if (!(features && space == 1 && std::string_view("LAPST").find(token) != std::string_view::npos) &&
            !(components && token == "CMP") && !(eda && (token == "NET" || token == "PKG")))
            continue;
        const auto delimiter = line.find(';');
        if (delimiter != std::string_view::npos &&
            (!eda || line.find_first_not_of(" \t\r", delimiter + 1) != std::string_view::npos))
            continue;
        const auto end = size_t(line.data() - text.data()) + line.find_last_not_of(" \t\r") + 1;
        output.append(text, copied, end - copied);
        output += eda ? (delimiter == std::string_view::npos ? ";;" : ";") : " ;";
        copied = end;
    }
    if (!output.empty()) output.append(text, copied);
    return output;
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

db::SourceRecordStore::Files capture_odb_source(
    const std::filesystem::path& root, std::vector<std::string>* directories) {
    namespace fs = std::filesystem;
    db::SourceRecordStore::Files files;
    const auto scan_root = extended_path(root);
    for (const auto& entry : fs::recursive_directory_iterator(scan_root)) {
        if (fs::is_symlink(entry.symlink_status()))
            throw std::runtime_error("source symlink forbidden");
        if (entry.is_directory()) {
            if (directories)
                directories->push_back(entry.path().lexically_relative(scan_root).generic_string());
            continue;
        }
        if (!entry.is_regular_file())
            throw std::runtime_error("source special file forbidden");

        auto bytes = std::make_shared<const std::string>(read(entry.path()));
        auto text = bytes;
        auto plain = entry.path();
        plain.replace_extension();
        // 有些厂商包在权威明文文件旁保留了空/失效的压缩 sidecar；保留原始字节，
        // 仅在明文不存在时才解压出文本证据。
        if (compressed_member(entry.path()) && !fs::is_regular_file(plain))
            text = std::make_shared<const std::string>(decode_member(*bytes, entry.path()));
        files.emplace(entry.path().lexically_relative(scan_root).generic_string(),
                      db::SourceRecordStore::File{bytes, text});
    }
    return files;
}

void write_odb_tgz(const db::SourceRecordStore& source, OdbSink sink) {
    if (!source.files().count("matrix/matrix"))
        throw std::runtime_error("Missing ODB++ matrix/matrix");

    std::unique_ptr<archive, decltype(&archive_write_free)> writer(
        archive_write_new(), archive_write_free);
    if (!writer)
        throw std::bad_alloc();
    auto* out = writer.get();
    const auto check = [out](int status) {
        if (status != ARCHIVE_OK) {
            const auto* error = archive_error_string(out);
            throw std::runtime_error(error ? error : "ODB++ archive write failed");
        }
    };
    check(archive_write_set_format_pax_restricted(out));
    check(archive_write_add_filter_gzip(out));
    check(archive_write_set_bytes_in_last_block(out, 1));
    const auto write = [](archive*, void* context, const void* data, size_t size) -> la_ssize_t {
        try {
            if ((*static_cast<const OdbSink*>(context))(data, size))
                return static_cast<la_ssize_t>(size);
        } catch (...) {
            // Never propagate a C++ exception through libarchive.
        }
        return -1;
    };
    check(archive_write_open(out, &sink, nullptr, write, nullptr));

    const auto add = [&](const std::string& path, const std::string* bytes) {
        const auto relative = fs::path(path);
        if (path.empty() || path.find_first_of("\\:") != std::string::npos ||
            path.find('\0') != std::string::npos || relative.has_root_path())
            throw std::runtime_error("Invalid ODB++ member path");
        for (const auto& part : relative)
            if (part == ".." || part == "." || part.empty())
                throw std::runtime_error("Invalid ODB++ member path");

        std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(
            archive_entry_new(), archive_entry_free);
        if (!entry)
            throw std::bad_alloc();
        const auto name = (fs::path("odb") / relative).generic_u8string();
        archive_entry_set_pathname_utf8(entry.get(), name.c_str());
        archive_entry_set_filetype(entry.get(), bytes ? AE_IFREG : AE_IFDIR);
        archive_entry_set_perm(entry.get(), bytes ? 0644 : 0755);
        archive_entry_set_size(entry.get(), bytes ? bytes->size() : 0);
        check(archive_write_header(out, entry.get()));
        if (bytes && !bytes->empty() &&
            archive_write_data(out, bytes->data(), bytes->size()) !=
                static_cast<la_ssize_t>(bytes->size()))
            throw std::runtime_error("Cannot write ODB++ file: " + path);
        check(archive_write_finish_entry(out));
    };
    for (const auto& path : source.directories())
        add(path, nullptr);
    for (const auto& [path, file] : source.files()) {
        if (!file.bytes)
            throw std::runtime_error("Missing ODB++ file: " + path);
        add(path, file.bytes.get());
    }
    check(archive_write_close(out));
}

OdbInput::~OdbInput() {
    if (!temporary_root_.empty()) {
        std::error_code error;
        fs::remove_all(temporary_root_, error);
    }
}

fs::path OdbInput::prepare(const fs::path& source, const fs::path& temporary_fallback) {
    const bool directory = fs::is_directory(source);
    auto root = source;
    if (!directory) {
        temporary_root_ = create_temporary_root(temporary_fallback);
        const auto extracted = temporary_root_ / "archive";
        fs::create_directory(extracted);
        extract_archive(source, extracted);
        root = extracted;
    }
    root = design_root(root);
    files = capture_odb_source(root, &directories);

    auto parser_root = root;
    for (const auto& [path, file] : files) {
        const bool compressed = file.bytes != file.text;
        auto relative = fs::path(path);
        if (compressed) relative.replace_extension();
        const auto normalized = parser_copy(relative, *file.text);
        if (!compressed && normalized.empty()) continue;
        if (directory && temporary_root_.empty()) {
            temporary_root_ = create_temporary_root(temporary_fallback);
            parser_root = temporary_root_ / "parser";
            fs::copy(extended_path(root), extended_path(parser_root), fs::copy_options::recursive);
        }
        const auto plain = extended_path(parser_root / relative);
        if (compressed && fs::is_regular_file(plain))
            continue;
        // Older 7-Zip imports left per-member extraction directories beside the .Z files.
        if (fs::is_directory(plain)) {
            const auto previous = extended_path(temporary_root_ / "previous" / relative);
            fs::create_directories(previous.parent_path());
            fs::rename(plain, previous);
        }
        std::ofstream output(plain, std::ios::binary);
        const auto& contents = normalized.empty() ? *file.text : normalized;
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.close();
        if (!output)
            throw std::runtime_error("Cannot prepare ODB++ parser input: " + path);
    }
    return parser_root;
}

} // namespace easydrc::io
