// Offline builder for the two perfect-hash experiments. Input: TKCXEXP1 tag 2.
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Id = std::uint32_t;
using Key = std::uint64_t;
constexpr Id bits = 18;
constexpr Id mask = (1U << bits) - 1;
constexpr Id step = 0x9e3779b9U;

struct Row {
    Id multiplier;
    Id offset_shift;
};
static_assert(sizeof(Row) == 8 && std::endian::native == std::endian::little);

template <class T>
void save(const std::string &source, const std::string &path, unsigned char tag,
          const std::vector<T> &data) {
    std::ifstream input(source, std::ios::binary);
    input.exceptions(std::ios::badbit | std::ios::failbit);
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << input.rdbuf();
    out.put(static_cast<char>(tag));
    out.write(reinterpret_cast<const char *>(data.data()),
              data.size() * sizeof(T));
    out.close();
}

std::vector<Key> read_keys(const std::string &path) {
    std::ifstream input(path, std::ios::binary);
    input.exceptions(std::ios::badbit | std::ios::failbit);
    std::array<char, 8> magic{};
    input.read(magic.data(), magic.size());
    Id n{};
    input.read(reinterpret_cast<char *>(&n), 4);
    if (std::string_view(magic.data(), magic.size()) != "TKCXEXP1" || n == 0 ||
        n > mask) {
        throw std::runtime_error("Expected experimental vocabulary");
    }
    // The final offset gives the length of the byte pool following the direct
    // tables.
    constexpr std::streamoff header_size = 44;
    constexpr std::streamoff direct_bytes = 4L * (256 + 65536);
    input.seekg(header_size + static_cast<std::streamoff>(sizeof(Id)) * n);
    Id pool_size = 0;
    input.read(reinterpret_cast<char *>(&pool_size), 4);
    input.seekg(direct_bytes + pool_size, std::ios::cur);
    if (input.get() != 2) {
        throw std::runtime_error("Expected fixed-width pairs");
    }
    std::vector<Key> keys;
    keys.reserve(n);
    for (Id i = 0; i < n; ++i) {
        Key key = 0;
        input.read(reinterpret_cast<char *>(&key), 5);
        if ((key >> bits) >= n || (key & mask) >= n) {
            throw std::runtime_error("Bad parent");
        }
        keys.push_back(key);
    }
    if (input.peek() != std::char_traits<char>::eof()) {
        throw std::runtime_error("Unexpected metadata after fixed-width pairs");
    }
    return keys;
}

void by_row(const std::vector<Key> &keys, const std::string &source,
            const std::string &path, Id budget) {
    std::vector<std::vector<Id>> rows(keys.size());
    for (Key k : keys) {
        if (k != 0) {
            rows[k >> bits].push_back(k & mask);
        }
    }
    std::vector<Row> descriptors(keys.size());
    // Slot zero serves all empty rows. Trial numbers avoid clearing the scratch
    // array.
    std::vector<Id> seen(1U << bits);
    Id slots = 1, trials = 0, expanded = 0, max_capacity = 0;
    for (Id left = 0; left < rows.size(); ++left) {
        const auto &row = rows[left];
        if (row.empty()) {
            continue;
        }
        const auto initial = std::bit_ceil(static_cast<Id>(row.size()));
        for (Id capacity = initial;; capacity *= 2) {
            if (capacity > seen.size()) {
                throw std::runtime_error("Duplicate transition");
            }
            const Id shift = capacity == 1 ? 0 : std::countl_zero(capacity - 1);
            bool found = false;
            for (Id attempt = 0; attempt < budget; ++attempt) {
                const Id mul = capacity == 1 ? 0
                               : capacity == seen.size()
                                   ? 1U << (32 - bits)
                                   : step * (2 * attempt + 1);
                ++trials;
                bool ok = true;
                for (auto r : row) {
                    auto &tag = seen[(r * mul) >> shift];
                    if (tag == trials) {
                        ok = false;
                        break;
                    }
                    tag = trials;
                }
                if (!ok) {
                    continue;
                }
                if (slots >= (1U << 27)) {
                    throw std::runtime_error("Offset overflow");
                }
                descriptors[left] = {mul, (slots << 5) | shift};
                slots += capacity;
                max_capacity = std::max(max_capacity, capacity);
                expanded += capacity > initial;
                found = true;
                break;
            }
            if (found) {
                break;
            }
        }
    }
    save(source, path, 5, descriptors);
    std::cout << "row " << budget << " trials " << trials << " expanded "
              << expanded << " largest " << max_capacity << " slots " << slots
              << " bytes " << 8 * (slots + keys.size()) << '\n';
}

Key mix(Key k) { return (k ^ (k >> 17)) * 0x9e3779b97f4a7c15ULL; }

void by_bucket(const std::vector<Key> &keys, const std::string &source,
               const std::string &path, bool compact) {
    constexpr Id factor = 4;
    if (keys.size() < factor) {
        throw std::runtime_error("Vocabulary too small");
    }
    const auto capacity = std::bit_ceil(static_cast<Id>(keys.size()));
    const Id shift = std::countl_zero(capacity - 1);
    const Id count = capacity / factor;
    std::vector<std::vector<Id>> buckets(count);
    for (Key k : keys) {
        if (k != 0) {
            const Key h = mix(k);
            buckets[(h >> 32) & (count - 1)].push_back(static_cast<Id>(h));
        }
    }
    std::vector<unsigned char> codes(count);
    std::vector<Id> order(count), seeds(count), used(capacity),
        scratch(capacity);
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        return buckets[a].size() > buckets[b].size();
    });
    Id trials = 0, worst = 0;
    for (Id bucket : order) {
        const auto &group = buckets[bucket];
        if (group.empty()) {
            break;
        }
        for (Id i = 1;; ++i) {
            if (i > 65535) {
                throw std::runtime_error("No seed within search budget");
            }
            ++trials;
            const Id mul = step * (2 * i - 1);
            bool ok = true;
            for (Id h : group) {
                const auto pos = (h * mul) >> shift;
                if (used[pos] || scratch[pos] == trials) {
                    ok = false;
                    break;
                }
                scratch[pos] = trials;
            }
            if (!ok) {
                continue;
            }
            for (Id h : group) {
                used[(h * mul) >> shift] = 1;
            }
            seeds[bucket] = mul;
            if (compact && i > 128) {
                throw std::runtime_error("Seed needs more than one byte");
            }
            codes[bucket] = static_cast<unsigned char>(2 * i - 1);
            worst = std::max(worst, i);
            break;
        }
    }
    if (compact) {
        save(source, path, 7, codes);
    } else {
        save(source, path, 6, seeds);
    }
    std::cout << "bucket " << factor << " trials " << trials << " worst "
              << worst << " slots " << capacity << " bytes "
              << 8 * capacity + (compact ? 1 : 4) * count << '\n';
}
} // namespace

int main(int argc, char **argv) try {
    if (argc != 4) {
        std::cerr << "Usage: perfect_hash INPUT {row|bucket|byte} OUTPUT\n";
        return 2;
    }
    if (std::filesystem::exists(argv[3]) &&
        std::filesystem::equivalent(argv[1], argv[3])) {
        throw std::runtime_error("Use a separate output file");
    }
    const auto keys = read_keys(argv[1]);
    const std::string mode = argv[2];
    auto start = std::chrono::steady_clock::now();
    if (mode == "row") {
        by_row(keys, argv[1], argv[3], 4096);
    } else if (mode == "bucket" || mode == "byte") {
        by_bucket(keys, argv[1], argv[3], mode == "byte");
    } else {
        throw std::runtime_error("Unknown layout");
    }
    std::cout << "ms "
              << std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - start)
                     .count()
              << '\n';
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
