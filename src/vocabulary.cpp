#include "vocabulary.hpp"

#include <openssl/evp.h>
#include <openssl/sha.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace tiktokencxx::detail {
namespace {
namespace fs = std::filesystem;
struct Vocab {
    std::string_view name;
    std::string_view key;
    std::string_view sha256;
    std::string_view packed_sha256;
};

constexpr Vocab vocabularies[] = {
#include "vocab.inc"
};

fs::path locate(const Vocab &vocab, const fs::path &source) {
    const auto filename = std::string(vocab.name) + ".tiktoken";
    if (!source.empty()) {
        if (!fs::is_directory(source)) {
            return source;
        }
        auto path = source / (filename + "bin");
        if (!fs::exists(path)) {
            path = source / filename;
            if (!fs::exists(path)) {
                path = source / vocab.key;
            }
        }
        return path;
    }
    const auto *cache = std::getenv("TIKTOKEN_CACHE_DIR");
    if (!cache) {
        cache = std::getenv("DATA_GYM_CACHE_DIR");
    }
    if (!cache || *cache) {
        const auto dir = cache ? fs::path(cache)
                               : fs::temp_directory_path() / "data-gym-cache";
        if (fs::exists(dir / vocab.key)) {
            return dir / vocab.key;
        }
    }
    const fs::path dir(TIKTOKENCXX_INSTALL_VOCABS);
    const auto packed = dir / (filename + "bin");
    return fs::exists(packed) ? packed : dir / filename;
}

std::string sha256(std::string_view bytes) {
    std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
    if (!SHA256(reinterpret_cast<const unsigned char *>(bytes.data()),
                bytes.size(), digest.data())) {
        throw std::runtime_error("SHA-256 failed");
    }
    constexpr std::string_view hex = "0123456789abcdef";
    std::string result;
    for (auto byte : digest) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

// Only called after verifying the entire original file against its pinned hash.
std::string decode_base64(std::string_view field) {
    if (field.empty() || field.size() % 4 != 0 || field.size() > 1024) {
        throw std::invalid_argument("Invalid base64 field length");
    }
    std::string bytes(field.size(), '\0');
    const int count =
        EVP_DecodeBlock(reinterpret_cast<unsigned char *>(bytes.data()),
                        reinterpret_cast<const unsigned char *>(field.data()),
                        static_cast<int>(field.size()));
    if (count <= 0) {
        throw std::invalid_argument("Invalid base64 token");
    }
    bytes.resize(static_cast<std::size_t>(count) - field.ends_with('=') -
                 field.ends_with("=="));
    return bytes;
}

// Read little-endian words without alignment assumptions.
std::uint32_t read_word(std::string_view &data) {
    if (data.size() < 4) {
        throw std::invalid_argument("Truncated packed vocabulary");
    }
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[i]))
                 << (i * 8);
    }
    data.remove_prefix(4);
    return value;
}

std::string_view read_field(std::string_view &data) {
    const auto length = read_word(data);
    if (length > data.size()) {
        throw std::invalid_argument("Truncated special token field");
    }
    const auto value = data.substr(0, length);
    data.remove_prefix(length);
    return value;
}

Vocabulary unpack(std::string_view data) {
    constexpr std::string_view magic = "TKCXBIN1";
    constexpr auto header_size =
        magic.size() + sizeof(std::uint32_t) + SHA256_DIGEST_LENGTH;
    if (data.size() < header_size || !data.starts_with(magic)) {
        throw std::invalid_argument("Invalid packed vocabulary header");
    }
    data.remove_prefix(magic.size());
    const auto count = read_word(data);
    data.remove_prefix(
        SHA256_DIGEST_LENGTH); // SHA-256 of the original .tiktoken
    Vocabulary result;
    result.offsets.resize(static_cast<std::size_t>(count) + 1);
    for (auto &offset : result.offsets) {
        offset = read_word(data);
    }
    result.direct.resize(Vocabulary::byte_count + Vocabulary::pair_count);
    for (auto &id : result.direct) {
        id = read_word(data);
    }
    if (result.offsets.back() != data.size() ||
        !std::is_sorted(result.offsets.begin(), result.offsets.end())) {
        throw std::invalid_argument("Invalid packed vocabulary offsets");
    }
    result.pool = data;
    return result;
}
} // namespace

void load_specials(std::string_view name, const fs::path &path,
                   Ranks &specials) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Cannot open special tokens " + path.string());
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    auto data = buffer.view();
    constexpr std::string_view magic = "TKCXSPL1";
    constexpr std::size_t checksum = std::size_t{2} * SHA256_DIGEST_LENGTH;
    if (!data.starts_with(magic) || data.size() < magic.size() + checksum ||
        sha256(data.substr(0, data.size() - checksum)) !=
            data.substr(data.size() - checksum)) {
        throw std::invalid_argument("Invalid special token header or SHA-256");
    }
    data.remove_prefix(magic.size());
    data.remove_suffix(checksum);
    if (read_field(data) != name) {
        throw std::invalid_argument("Special token encoding mismatch");
    }
    const auto count = read_word(data);
    for (Rank i = 0; i < count; ++i) {
        const auto id = read_word(data);
        const auto token = read_field(data);
        if (token.size() < 5 || !token.starts_with("<|") ||
            !token.ends_with("|>") ||
            token.substr(2, token.size() - 4).find_first_of("<>|") !=
                std::string_view::npos) {
            throw std::invalid_argument("Invalid special token marker");
        }
        if (!specials.emplace(decode_utf8(token, DecodeErrors::strict), id)
                 .second) {
            throw std::invalid_argument("Duplicate special token marker");
        }
    }
    if (count == 0 || !data.empty()) {
        throw std::invalid_argument("Invalid special token count");
    }
}

Vocabulary load_vocabulary(std::string_view name, const fs::path &source) {
    for (const auto &vocab : vocabularies) {
        if (vocab.name != name) {
            continue;
        }
        const auto path = locate(vocab, source);
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            throw std::runtime_error("Cannot open vocabulary " + path.string());
        }
        std::ostringstream buffer;
        buffer << file.rdbuf();
        const bool packed = path.extension() == ".tiktokenbin";
        if (sha256(buffer.view()) !=
            (packed ? vocab.packed_sha256 : vocab.sha256)) {
            throw std::invalid_argument("Unexpected SHA-256 for " +
                                        path.string());
        }
        if (packed) {
            return unpack(buffer.view());
        }
        std::istringstream lines(std::move(buffer).str());
        Vocabulary result;
        std::string line;
        while (std::getline(lines, line)) {
            if (line.empty()) {
                continue;
            }
            const auto sep = line.find(' ');
            if (sep == std::string::npos) {
                throw std::invalid_argument("Missing rank");
            }
            const auto number = std::string_view(line).substr(sep + 1);
            Rank rank{};
            const auto [end, error] =
                std::from_chars(number.begin(), number.end(), rank);
            // All four verified originals are ordered by rank, with gaps in
            // p50k.
            if (error != std::errc{} || end != number.end() ||
                rank < result.offsets.size()) {
                throw std::invalid_argument("Invalid token rank");
            }
            result.offsets.resize(static_cast<std::size_t>(rank) + 1,
                                  static_cast<Rank>(result.pool.size()));
            result.pool += decode_base64(std::string_view(line).substr(0, sep));
        }
        result.offsets.push_back(static_cast<Rank>(result.pool.size()));
        return result;
    }
    throw std::invalid_argument("Unknown vocabulary " + std::string(name));
}
} // namespace tiktokencxx::detail
