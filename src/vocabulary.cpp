#include "vocabulary.hpp"

#include <openssl/evp.h>
#include <openssl/sha.h>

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
};

constexpr Vocab vocabularies[] = {
#include "vocab.inc"
};

fs::path locate(const Vocab& vocab, const fs::path& source) {
    const auto filename = std::string(vocab.name) + ".tiktoken";
    if (!source.empty()) {
        if (!fs::is_directory(source)) {
            return source;
        }
        return fs::exists(source / filename) ? source / filename : source / vocab.key;
    }
    const auto* cache = std::getenv("TIKTOKEN_CACHE_DIR");
    if (!cache) {
        cache = std::getenv("DATA_GYM_CACHE_DIR");
    }
    if (!cache || *cache) {
        const auto dir = cache ? fs::path(cache) : fs::temp_directory_path() / "data-gym-cache";
        if (fs::exists(dir / vocab.key)) {
            return dir / vocab.key;
        }
    }
    return fs::path(TIKTOKENCXX_INSTALL_VOCABS) / filename;
}

std::string sha256(std::string_view bytes) {
    std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
    if (!SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), digest.data())) {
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
    const int count = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(bytes.data()),
                                     reinterpret_cast<const unsigned char*>(field.data()),
                                     static_cast<int>(field.size()));
    if (count <= 0) {
        throw std::invalid_argument("Invalid base64 token");
    }
    bytes.resize(static_cast<std::size_t>(count) - field.ends_with('=') - field.ends_with("=="));
    return bytes;
}
}

Ranks load_vocabulary(std::string_view name, const fs::path& source) {
    for (const auto& vocab : vocabularies) {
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
        if (sha256(buffer.view()) != vocab.sha256) {
            throw std::invalid_argument("Unexpected SHA-256 for " + path.string());
        }
        std::istringstream lines(std::move(buffer).str());
        Ranks ranks;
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
            const auto [end, error] = std::from_chars(number.begin(), number.end(), rank);
            if (error != std::errc{} || end != number.end() ||
                !ranks.emplace(decode_base64(std::string_view(line).substr(0, sep)), rank).second) {
                throw std::invalid_argument("Invalid rank or duplicate token");
            }
        }
        for (int i = 0; i < 256; ++i) {
            if (!ranks.contains(std::string(1, static_cast<char>(i)))) {
                throw std::invalid_argument("Missing byte in vocabulary");
            }
        }
        return ranks;
    }
    throw std::invalid_argument("Unknown vocabulary " + std::string(name));
}
}
