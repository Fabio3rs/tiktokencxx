// C++20 replay of short BPE calls. Zero starts a document, otherwise read
// [byte length][piece bytes][number of output IDs]. Both counts fit in a byte.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
using Id = std::size_t;
struct Key {
    std::string bytes;
    std::size_t hash, count, score = 0;
    std::size_t merges() const { return bytes.size() - count; }
    bool eligible() const { return bytes.size() >= 4 && bytes.size() <= 16 && count <= 4; }
};
struct Trace {
    std::vector<Key> keys{{}};
    std::vector<std::vector<Id>> docs;

    explicit Trace(std::istream& input) {
        std::unordered_map<std::string, Id> ids;
        for (int length; (length = input.get()) != EOF;) {
            if (!length) {
                docs.emplace_back();
                continue;
            }
            if (docs.empty() || length > 64) throw std::runtime_error("Invalid trace");
            std::string bytes(length, '\0');
            input.read(bytes.data(), length);
            const int count = input.get();
            if (count <= 0 || count > length) throw std::runtime_error("Invalid token count");
            const auto [it, fresh] = ids.emplace(bytes, keys.size());
            if (fresh) keys.push_back({bytes, std::hash<std::string_view>{}(bytes), static_cast<Id>(count)});
            const auto id = it->second;
            if (keys[id].count != static_cast<Id>(count)) throw std::runtime_error("Inconsistent trace");
            docs.back().push_back(id);
        }
        if (docs.size() < 2 || input.bad()) throw std::runtime_error("Need two or more documents");
    }
};

struct Stats {
    Id calls{}, merges{}, hits{}, saved{};
    void add(const Key& key, bool hit) {
        ++calls;
        merges += key.merges();
        hits += hit;
        if (hit) saved += key.merges();
    }
    void print() const {
        std::cout << ' ' << calls << ' ' << hits << ' ' << 100.0 * hits / std::max<Id>(calls, 1)
                  << ' ' << 100.0 * saved / std::max<Id>(merges, 1) << '\n';
    }
};

// Each set is ordered from most to least recently used. Key IDs represent
// exact byte equality, including collisions in std::hash.
bool access(std::vector<Id>& table, Id ways, const Key& key, Id id) {
    if (!key.eligible()) return false;
    auto* set = table.data() + (key.hash % (table.size() / ways)) * ways;
    Id i = 0;
    while (i < ways && set[i] != id) ++i;
    bool hit = i != ways;
    for (auto j = std::min(i, ways - 1); j; --j) set[j] = set[j - 1];
    set[0] = id;
    return hit;
}

void dynamic(const Trace& trace, Id capacity, Id ways) {
    Stats all, test;
    std::array<Stats, 17> lengths{};
    std::array<Stats, 5> outputs{};
    std::vector<Id> table(capacity);
    for (Id d = 0; d < trace.docs.size(); ++d) {
        std::fill(table.begin(), table.end(), 0);
        for (auto id : trace.docs[d]) {
            const auto& key = trace.keys[id];
            const bool hit = access(table, ways, key, id);
            all.add(key, hit);
            if (d >= trace.docs.size() / 2) test.add(key, hit);
            if (capacity == 4096 && ways == 1 && key.eligible()) {
                lengths[key.bytes.size()].add(key, hit);
                outputs[key.count].add(key, hit);
            }
        }
    }
    std::cout << "dynamic " << capacity << ' ' << ways;
    all.print();
    if (capacity == 4096 && ways == 1) {
        std::cout << "held-out dynamic";
        test.print();
        for (Id i = 4; i <= 16; ++i) {
            std::cout << "bytes " << i;
            lengths[i].print();
        }
        for (Id i = 2; i <= 4; ++i) {
            std::cout << "ids " << i;
            outputs[i].print();
        }
    }
}

// Reproduce Index::short_key/bucket for four bytes and pack/bucket for
// five to eight. Longer keys already use std::hash<string_view>.
Id vocabulary_hash(const Key& key) {
    const auto& bytes = key.bytes;
    if (bytes.size() < 4 || bytes.size() > 8) return key.hash;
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
        std::uint32_t first{}, last{};
        std::memcpy(&first, bytes.data(), 4);
        std::memcpy(&last, bytes.data() + length - 4, 4);
        value = first | (std::uint64_t{last} << 32);
    }
    const auto mixed = value ^ (value >> 29) ^ (std::uint64_t{length} << 15);
    return (mixed * 0x9e3779b97f4a7c15ULL) >> 32;
}

// A single table, direct-mapped or 16 ways with FIFO replacement.
// Model the SSE2 mask in software to count full-key comparisons on any CPU.
void signature_table(const Trace& trace, Id capacity, Id ways) {
    std::vector<Id> hashes;
    for (const auto& key : trace.keys) hashes.push_back(vocabulary_hash(key));
    std::vector<Id> slots(capacity), next(capacity / ways);
    std::vector<unsigned char> tags(capacity);
    Stats total;
    Id probes = 0, comparisons = 0;
    for (Id d = trace.docs.size() / 2; d < trace.docs.size(); ++d) {
        std::fill(tags.begin(), tags.end(), 0);
        std::fill(next.begin(), next.end(), 0);
        for (Id id : trace.docs[d]) {
            const auto& key = trace.keys[id];
            bool hit = false;
            if (key.bytes.size() >= 4 && key.bytes.size() <= 16) {
                ++probes;
                const Id group = hashes[id] % capacity / ways;
                const auto tag = static_cast<unsigned char>((hashes[id] >> 24) | 1U);
                for (Id i = group * ways; i < (group + 1) * ways; ++i) {
                    if (tags[i] != tag) continue;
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
void two_level(const Trace& trace, Id slots, bool reuse) {
    std::vector<Id> hashes;
    for (const auto& key : trace.keys) hashes.push_back(reuse ? vocabulary_hash(key) : key.hash);
    std::vector<Id> front(slots), back(4096);
    Stats total, first;
    for (Id d = trace.docs.size() / 2; d < trace.docs.size(); ++d) {
        std::fill(front.begin(), front.end(), 0);
        std::fill(back.begin(), back.end(), 0);
        for (Id id : trace.docs[d]) {
            const auto& key = trace.keys[id];
            const auto hash = hashes[id];
            bool hit = false;
            if (slots && key.bytes.size() >= 4 && key.bytes.size() <= 8) {
                auto& slot = front[(hash >> 12) % slots];
                hit = slot == id;
                first.add(key, hit);
                if (key.count == 2) slot = id;
            }
            if (!hit && key.eligible()) {
                auto& slot = back[hash % back.size()];
                hit = slot == id;
                slot = id;
            }
            total.add(key, hit);
        }
    }
    std::cout << "held-out " << (reuse ? "vocab" : "std") << " L1=" << slots;
    total.print();
    if (slots) {
        std::cout << "  L1 probes";
        first.print();
    }
}

void profile(Trace& trace) {
    std::vector<Id> last(trace.keys.size()), freq(trace.keys.size());
    std::array<Id, 5> gaps{};
    Stats ceiling;
    Id unique = 0, once = 0;
    for (Id d = 0; d < trace.docs.size(); ++d) {
        const auto& doc = trace.docs[d];
        Id pos = 0;
        for (Id id : doc) {
            ++pos;
            auto& key = trace.keys[id];
            ceiling.add(key, last[id] != 0);
            if (!key.eligible()) continue;
            if (d < trace.docs.size() / 2) key.score += key.merges();
            ++freq[id];
            if (last[id]) {
                const auto gap = pos - last[id];
                ++gaps[gap <= 16 ? 0 : gap <= 128 ? 1 : gap <= 1024 ? 2 : gap <= 4096 ? 3 : 4];
            }
            last[id] = pos;
        }
        for (Id id : doc) {
            if (!last[id]) continue;
            ++unique;
            once += (freq[id] == 1);
            last[id] = freq[id] = 0;
        }
    }
    std::cout << "unbounded";
    ceiling.print();
    std::cout << "distinct-per-doc " << unique << " singletons " << once << "\ngaps";
    for (auto n : gaps) std::cout << ' ' << n;
    std::cout << '\n';
}

void pretrained(const Trace& trace, Id capacity, const char* export_path) {
    std::vector<Id> seeds(capacity), table(4096);
    for (Id id = 1; id < trace.keys.size(); ++id) {
        const auto& key = trace.keys[id];
        auto& slot = seeds[key.hash % capacity];
        if (key.score > trace.keys[slot].score) slot = id;
    }
    if (export_path) {
        // Only keys are exported. Recompute IDs with the matching encoding.
        std::ofstream out;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(export_path, std::ios::binary);
        for (Id id : seeds) {
            const auto& bytes = trace.keys[id].bytes;
            out.put(static_cast<char>(bytes.size()));
            out << bytes;
        }
        out.close();
    }
    Stats fixed, hybrid, warm;
    std::vector<Id> initial;
    for (Id d = trace.docs.size() / 2; d < trace.docs.size(); ++d) {
        std::fill(table.begin(), table.end(), 0);
        if (capacity == 4096) initial = seeds;
        for (Id id : trace.docs[d]) {
            const auto& key = trace.keys[id];
            const bool hit = seeds[key.hash % capacity] == id;
            fixed.add(key, hit);
            if (capacity == 4096) warm.add(key, access(initial, 1, key, id));
            hybrid.add(key, hit || access(table, 1, key, id));
        }
    }
    std::cout << "held-out static " << capacity;
    fixed.print();
    std::cout << "held-out static+dynamic " << capacity;
    hybrid.print();
    if (capacity == 4096) {
        std::cout << "held-out prefilled " << capacity;
        warm.print();
    }
}
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "cache_sim INPUT.trace [OUTPUT.keys]\n";
        return 2;
    }
    std::ifstream input(argv[1], std::ios::binary);
    Trace trace(input);
    std::cout << std::fixed << std::setprecision(2)
              << "documents " << trace.docs.size() << " (calls hits hit% saved-merges%)\n";
    profile(trace);
    signature_table(trace, 4096, 1);
    for (Id capacity : {1024, 2048, 4096, 8192}) signature_table(trace, capacity, 16);
    for (Id slots : {0, 32, 128, 256}) {
        two_level(trace, slots, false);
        two_level(trace, slots, true);
    }
    for (Id n : {256, 512, 1024, 2048, 4096, 8192, 16384}) {
        for (Id ways : {1, 2, 4, 8}) dynamic(trace, n, ways);
        pretrained(trace, n, n == 4096 && argc == 3 ? argv[2] : nullptr);
    }
}
