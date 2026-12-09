#include "identity.hpp"

#include <random>

namespace easydrc::db {
namespace {
std::mt19937_64& engine() {
    static thread_local std::mt19937_64 e{[] {
        std::random_device rd;
        return (static_cast<uint64_t>(rd()) << 32) ^ rd();
    }()};
    return e;
}
} // namespace

DocSessionId DocSessionId::generate() {
    DocSessionId id{engine()(), engine()()};
    if (!id.valid())
        id.low = 1;
    return id;
}

std::string DocSessionId::to_string() const {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s(32, '0');
    for (int i = 0; i < 16; ++i) {
        const uint64_t value = (i < 8) ? (high >> ((7 - i) * 8)) & 0xFF : (low >> ((15 - i) * 8)) & 0xFF;
        s[i * 2] = kHex[(value >> 4) & 0xF];
        s[i * 2 + 1] = kHex[value & 0xF];
    }
    return s;
}

std::string EntityId::to_string() const {
    return std::to_string(slot) + "." + std::to_string(generation);
}

} // namespace easydrc::db
