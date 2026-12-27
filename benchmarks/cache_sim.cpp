// C++20 replay of short BPE calls. Zero starts a document, otherwise read
// [byte length][piece bytes][number of output IDs]. Both counts fit in a byte.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
using Id = std::size_t;
constexpr Id baseline_capacity = 4096;
constexpr Id min_piece = 4;
constexpr Id max_piece = 16;
constexpr Id max_ids = 4;
constexpr int short_limit = 64;

struct Key {
    std::string bytes;
    std::size_t hash, count, score = 0;
    std::size_t merges() const { return bytes.size() - count; }
    bool eligible() const {
        return bytes.size() >= min_piece && bytes.size() <= max_piece &&
               count <= max_ids;
    }
};
struct Trace {
    std::vector<Key> keys{{}};
    std::vector<std::vector<Id>> docs;

    explicit Trace(std::istream &input) {
        std::unordered_map<std::string, Id> ids;
        for (int length = input.get(); length != EOF; length = input.get()) {
            if (length == 0) {
                docs.emplace_back();
                continue;
            }
            if (docs.empty() || length > short_limit) {
                throw std::runtime_error("Invalid trace");
            }
            std::string bytes(static_cast<Id>(length), '\0');
            input.read(bytes.data(), length);
            const int count = input.get();
            if (count <= 0 || count > length) {
                throw std::runtime_error("Invalid token count");
            }
            const auto [it, fresh] = ids.emplace(bytes, keys.size());
            if (fresh) {
                keys.push_back({bytes, std::hash<std::string_view>{}(bytes),
                                static_cast<Id>(count)});
            }
            const auto id = it->second;
            if (keys[id].count != static_cast<Id>(count)) {
                throw std::runtime_error("Inconsistent trace");
            }
            docs.back().push_back(id);
        }
        if (docs.size() < 2 || input.bad()) {
            throw std::runtime_error("Need two or more documents");
        }
    }
};

struct Stats {
    Id calls{}, merges{}, hits{}, saved{};
    void add(const Key &key, bool hit) {
        ++calls;
        merges += key.merges();
        hits += static_cast<Id>(hit);
        if (hit) {
            saved += key.merges();
        }
    }
    static double percentage(Id value, Id total) {
        return total == 0 ? 0.0
                          : 100.0 * static_cast<double>(value) /
                                static_cast<double>(total);
    }
    void print() const {
        std::cout << ' ' << calls << ' ' << hits << ' '
                  << percentage(hits, calls) << ' ' << percentage(saved, merges)
                  << '\n';
    }
};

// Each set is ordered from most to least recently used. Key IDs represent
// exact byte equality, including collisions in std::hash.
bool access(std::vector<Id> &table, Id ways, const Key &key, Id id) {
    if (!key.eligible()) {
        return false;
    }
    const auto group = key.hash % (table.size() / ways);
    auto set = std::span(table).subspan(group * ways, ways);
    const auto found = std::ranges::find(set, id);
    const bool hit = found != set.end();
    // Promote the hit or evict the least recently used entry.
    const auto selected = hit ? found : std::prev(set.end());
    std::move_backward(set.begin(), selected, std::next(selected));
    set.front() = id;
    return hit;
}

void dynamic(const Trace &trace, Id capacity, Id ways) {
    Stats all, test;
    std::array<Stats, max_piece + 1> lengths{};
    std::array<Stats, max_ids + 1> outputs{};
    std::vector<Id> table(capacity);
    for (Id d = 0; d < trace.docs.size(); ++d) {
        std::fill(table.begin(), table.end(), 0);
        for (auto id : trace.docs[d]) {
            const auto &key = trace.keys[id];
            const bool hit = access(table, ways, key, id);
            all.add(key, hit);
            if (d >= trace.docs.size() / 2) {
                test.add(key, hit);
            }
            if (capacity == baseline_capacity && ways == 1 && key.eligible()) {
                lengths[key.bytes.size()].add(key, hit);
                outputs[key.count].add(key, hit);
            }
        }
    }
    std::cout << "dynamic " << capacity << ' ' << ways;
    all.print();
    if (capacity == baseline_capacity && ways == 1) {
        std::cout << "held-out dynamic";
        test.print();
        for (Id i = min_piece; i <= max_piece; ++i) {
            std::cout << "bytes " << i;
            lengths[i].print();
        }
        for (Id i = 2; i <= max_ids; ++i) {
            std::cout << "ids " << i;
            outputs[i].print();
        }
    }
}

// Reproduce Index::short_key/bucket for four bytes and pack/bucket for
// five to eight. Longer keys already use std::hash<string_view>.
Id vocabulary_hash(const Key &key) {
    const auto &bytes = key.bytes;
    if (bytes.size() < 4 || bytes.size() > 8) {
        return key.hash;
    }
    std::uint64_t value = 0;
    auto length = bytes.size();
    if (length == 4) {
        auto pair = [&](Id i) {
            return std::uint64_t{static_cast<unsigned char>(bytes[i])} * 256 +
                   static_cast<unsigned char>(bytes[i + 1]);
        };
        value = pair(0) | (pair(2) << 16);
        length = 0;
    } else {
        std::array<char, 4> first{}, last{};
        std::copy_n(bytes.begin(), first.size(), first.begin());
        std::copy_n(bytes.end() - 4, last.size(), last.begin());
        value = std::bit_cast<std::uint32_t>(first) |
                (std::uint64_t{std::bit_cast<std::uint32_t>(last)} << 32U);
    }
    const auto mixed = value ^ (value >> 29) ^ (std::uint64_t{length} << 15);
    // Match the intentional wrapping multiplication in Index::bucket.
    constexpr std::uint64_t multiplier = 0x9e3779b97f4a7c15ULL;
    std::uint64_t product{};
#if defined(__GNUC__) || defined(__clang__)
    static_cast<void>(__builtin_mul_overflow(mixed, multiplier, &product));
#else
    product = mixed * multiplier;
#endif
    return product >> 32U;
}

// A single table, direct-mapped or 16 ways with FIFO replacement.
// Model the SSE2 mask in software to count full-key comparisons on any CPU.
void signature_table(const Trace &trace, Id capacity, Id ways) {
    std::vector<Id> hashes;
    hashes.reserve(trace.keys.size());
    for (const auto &key : trace.keys) {
        hashes.push_back(vocabulary_hash(key));
    }
    std::vector<Id> slots(capacity), next(capacity / ways);
    std::vector<unsigned char> tags(capacity);
    Stats total;
    Id probes = 0, comparisons = 0;
    for (Id d = trace.docs.size() / 2; d < trace.docs.size(); ++d) {
        std::fill(tags.begin(), tags.end(), 0);
        std::fill(next.begin(), next.end(), 0);
        for (Id id : trace.docs[d]) {
            const auto &key = trace.keys[id];
            bool hit = false;
            if (key.bytes.size() >= min_piece &&
                key.bytes.size() <= max_piece) {
                ++probes;
                const Id group = hashes[id] % capacity / ways;
                const auto tag =
                    static_cast<unsigned char>((hashes[id] >> 24) | 1U);
                for (Id i = group * ways; i < (group + 1) * ways; ++i) {
                    if (tags[i] != tag) {
                        continue;
                    }
                    ++comparisons;
                    if (slots[i] == id) {
                        hit = true;
                        break;
                    }
                }
                if (!hit && key.eligible()) {
                    const Id i = group * ways + next[group];
                    next[group] = (next[group] + 1) % ways;
                    slots[i] = id;
                    tags[i] = tag;
                }
            }
            total.add(key, hit);
        }
    }
    std::cout << "held-out tags " << capacity << " ways=" << ways
              << " probes=" << probes << " candidates=" << comparisons;
    total.print();
}

// Promote two-ID pieces on either an L2 hit or a fresh BPE result.
// The two levels use disjoint bits, so L1 may survive an L2 eviction.
void two_level(const Trace &trace, Id slots, bool reuse) {
    std::vector<Id> hashes;
    hashes.reserve(trace.keys.size());
    for (const auto &key : trace.keys) {
        hashes.push_back(reuse ? vocabulary_hash(key) : key.hash);
    }
    std::vector<Id> front(slots), back(baseline_capacity);
    Stats total, first;
    for (Id d = trace.docs.size() / 2; d < trace.docs.size(); ++d) {
        std::fill(front.begin(), front.end(), 0);
        std::fill(back.begin(), back.end(), 0);
        for (Id id : trace.docs[d]) {
            const auto &key = trace.keys[id];
            const auto hash = hashes[id];
            bool hit = false;
            if (slots != 0 && key.bytes.size() >= 4 && key.bytes.size() <= 8) {
                auto &slot = front[(hash >> 12) % slots];
                hit = slot == id;
                first.add(key, hit);
                if (key.count == 2) {
                    slot = id;
                }
            }
            if (!hit && key.eligible()) {
                auto &slot = back[hash % back.size()];
                hit = slot == id;
                slot = id;
            }
            total.add(key, hit);
        }
    }
    std::cout << "held-out " << (reuse ? "vocab" : "std") << " L1=" << slots;
    total.print();
    if (slots != 0) {
        std::cout << "  L1 probes";
        first.print();
    }
}

void profile(Trace &trace) {
    std::vector<Id> last(trace.keys.size()), freq(trace.keys.size());
    constexpr std::array<Id, 4> gap_limits{16, 128, 1024, 4096};
    std::array<Id, gap_limits.size() + 1> gaps{};
    Stats ceiling;
    Id unique = 0, once = 0;
    for (Id d = 0; d < trace.docs.size(); ++d) {
        const auto &doc = trace.docs[d];
        Id pos = 0;
        for (Id id : doc) {
            ++pos;
            auto &key = trace.keys[id];
            ceiling.add(key, last[id] != 0);
            if (!key.eligible()) {
                continue;
            }
            if (d < trace.docs.size() / 2) {
                key.score += key.merges();
            }
            ++freq[id];
            if (last[id] != 0) {
                const auto gap = pos - last[id];
                const auto bin = std::ranges::lower_bound(gap_limits, gap) -
                                 gap_limits.begin();
                ++gaps[static_cast<Id>(bin)];
            }
            last[id] = pos;
        }
        for (Id id : doc) {
            if (last[id] == 0) {
                continue;
            }
            ++unique;
            once += static_cast<Id>(freq[id] == 1);
            last[id] = freq[id] = 0;
        }
    }
    std::cout << "unbounded";
    ceiling.print();
    std::cout << "distinct-per-doc " << unique << " singletons " << once
              << "\ngaps";
    for (auto n : gaps) {
        std::cout << ' ' << n;
    }
    std::cout << '\n';
}

void pretrained(const Trace &trace, Id capacity, const char *export_path) {
    std::vector<Id> seeds(capacity), table(baseline_capacity);
    for (Id id = 1; id < trace.keys.size(); ++id) {
        const auto &key = trace.keys[id];
        auto &slot = seeds[key.hash % capacity];
        if (key.score > trace.keys[slot].score) {
            slot = id;
        }
    }
    if (export_path != nullptr) {
        // Only keys are exported. Recompute IDs with the matching encoding.
        std::ofstream out(export_path, std::ios::binary);
        for (Id id : seeds) {
            const auto &bytes = trace.keys[id].bytes;
            out.put(static_cast<char>(bytes.size()));
            out << bytes;
        }
        out.close();
        if (!out) {
            throw std::runtime_error("Cannot write keys to " +
                                     std::string(export_path));
        }
    }
    Stats fixed, hybrid, warm;
    std::vector<Id> initial;
    for (Id d = trace.docs.size() / 2; d < trace.docs.size(); ++d) {
        std::fill(table.begin(), table.end(), 0);
        if (capacity == baseline_capacity) {
            initial = seeds;
        }
        for (Id id : trace.docs[d]) {
            const auto &key = trace.keys[id];
            const bool hit = seeds[key.hash % capacity] == id;
            fixed.add(key, hit);
            if (capacity == baseline_capacity) {
                warm.add(key, access(initial, 1, key, id));
            }
            hybrid.add(key, hit || access(table, 1, key, id));
        }
    }
    std::cout << "held-out static " << capacity;
    fixed.print();
    std::cout << "held-out static+dynamic " << capacity;
    hybrid.print();
    if (capacity == baseline_capacity) {
        std::cout << "held-out prefilled " << capacity;
        warm.print();
    }
}
} // namespace

int main(int argc, char **argv) try {
    if (argc < 2 || argc > 3) {
        std::cerr << "cache_sim INPUT.trace [OUTPUT.keys]\n";
        return 2;
    }
    std::array<char *, 3> args{};
    std::copy_n(argv, argc, args.begin());
    const std::filesystem::path source(args.at(1));
    const auto *output = args.at(2);
    std::ifstream input(source, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Cannot open trace " + source.string());
    }
    if (output != nullptr && std::filesystem::exists(output) &&
        std::filesystem::equivalent(source, output)) {
        throw std::runtime_error("Use a separate output file for " +
                                 source.string());
    }
    Trace trace(input);
    std::cout << std::fixed << std::setprecision(2) << "documents "
              << trace.docs.size() << " (calls hits hit% saved-merges%)\n";
    profile(trace);
    signature_table(trace, baseline_capacity, 1);
    for (Id capacity : std::initializer_list<Id>{1024, 2048, 4096, 8192}) {
        signature_table(trace, capacity, 16);
    }
    for (Id slots : std::initializer_list<Id>{0, 32, 128, 256}) {
        two_level(trace, slots, false);
        two_level(trace, slots, true);
    }
    for (Id n :
         std::initializer_list<Id>{256, 512, 1024, 2048, 4096, 8192, 16384}) {
        for (Id ways : std::initializer_list<Id>{1, 2, 4, 8}) {
            dynamic(trace, n, ways);
        }
        pretrained(trace, n, n == baseline_capacity ? output : nullptr);
    }
    return 0;
} catch (const std::exception &error) {
    std::cerr << "cache_sim: " << error.what() << '\n';
    return 1;
}
