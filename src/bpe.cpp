#include "vocabulary.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <queue>
#include <stdexcept>
#include <utility>

namespace tiktokencxx {
namespace {
using Output = std::back_insert_iterator<std::vector<Rank>>;
// Reserve a value outside uint32_t, including for sparse custom vocabularies.
using Score = std::uint64_t;
constexpr Score missing = Score{1} << 32;
constexpr std::size_t short_limit = 64;

std::size_t pair_key(std::string_view s) {
    return std::size_t{static_cast<unsigned char>(s[0])} * 256 + static_cast<unsigned char>(s[1]);
}

Rank checked(Score rank) {
    if (rank == missing) {
        throw std::out_of_range("Missing byte in vocabulary");
    }
    return static_cast<Rank>(rank);
}
}

struct Encoding::Index {
    struct Slot {
        union {
            std::uint64_t value = 0;
            const char* data;
        };
        Rank rank{};
        std::uint32_t size{};
    };

    // The owned keys outlive every view in the table, including on Encoding copies.
    Ranks storage;
    detail::Vocabulary vocab;
    std::array<Score, 256> single;
    std::vector<Score> pairs;
    std::vector<Slot> slots;
    std::size_t max_length = 0;

    explicit Index(Ranks ranks) : storage(std::move(ranks)), pairs(65536, missing),
                                  slots(std::bit_ceil(storage.size() * 2 + 1)) {
        single.fill(missing);
        for (const auto& [bytes, rank] : storage) {
            insert(bytes, rank);
        }
    }

    explicit Index(detail::Vocabulary data) : vocab(std::move(data)), pairs(65536, missing),
                                             slots(std::bit_ceil(vocab.offsets.size() * 2)) {
        single.fill(missing);
        if (!vocab.direct.empty()) {
            for (std::size_t i = 0; i < single.size(); ++i) {
                single[i] = vocab.direct[i];
            }
            for (std::size_t i = 0; i < pairs.size(); ++i) {
                const auto id = vocab.direct[single.size() + i];
                if (id != std::numeric_limits<Rank>::max()) {
                    pairs[i] = id;
                }
            }
        }
        for (Rank rank = 0; rank + 1 < vocab.offsets.size(); ++rank) {
            const auto bytes = vocab.bytes(rank);
            if (!bytes.empty() && (bytes.size() > 2 || vocab.direct.empty())) {
                insert(bytes, rank);
            }
        }
        if (std::ranges::find(single, missing) != single.end()) {
            throw std::invalid_argument("Missing byte in vocabulary");
        }
        std::vector<Rank>().swap(vocab.direct);
    }

    void insert(std::string_view bytes, Rank rank) {
        max_length = std::max(max_length, bytes.size());
        if (bytes.size() == 1) {
            single[static_cast<unsigned char>(bytes.front())] = rank;
        } else if (bytes.size() == 2) {
            pairs[pair_key(bytes)] = rank;
        } else if (bytes.size() <= std::numeric_limits<std::uint32_t>::max()) {
            auto& slot = slots[position(bytes)];
            slot.size = static_cast<std::uint32_t>(bytes.size());
            slot.rank = rank;
            if (bytes.size() <= 8) {
                slot.value = pack(bytes);
            } else {
                slot.data = bytes.data();
            }
        }
    }

    // The first and last four bytes cover a 4..8-byte key completely.
    // The length is checked separately, including for keys containing NUL.
    static std::uint64_t pack(std::string_view key) {
        if (key.size() == 3) {
            return pair_key(key) | (std::uint64_t{static_cast<unsigned char>(key[2])} << 16);
        }
        std::array<char, 4> first{}, last{};
        std::copy_n(key.begin(), 4, first.begin());
        std::copy_n(key.substr(key.size() - 4).begin(), 4, last.begin());
        return std::bit_cast<std::uint32_t>(first) |
               (std::uint64_t{std::bit_cast<std::uint32_t>(last)} << 32);
    }

    static std::uint32_t bucket(std::uint64_t value, std::size_t length) {
        // High half of a wrapping 64-bit multiplicative hash.
        const auto mixed = value ^ (std::uint64_t{length} << 15);
        constexpr std::uint64_t multiplier = 0x9e3779b97f4a7c15ULL;
        std::uint64_t product{};
#if defined(__GNUC__) || defined(__clang__)
        static_cast<void>(__builtin_mul_overflow(mixed, multiplier, &product));
#else
        product = mixed * multiplier;
#endif
        return static_cast<std::uint32_t>(product >> 32);
    }

    std::size_t position(std::string_view key) const {
        const auto mask = slots.size() - 1;
        if (key.size() <= 8) {
            const auto value = pack(key);
            auto i = bucket(value, key.size()) & mask;
            while (slots[i].size != 0 && (slots[i].size != key.size() || slots[i].value != value)) {
                i = (i + 1) & mask;
            }
            return i;
        }
        auto i = std::hash<std::string_view>{}(key) & mask;
        while (slots[i].size != 0 && (slots[i].size != key.size() ||
               std::string_view(slots[i].data, slots[i].size) != key)) {
            i = (i + 1) & mask;
        }
        return i;
    }

    Score lookup(std::string_view key) const {
        if (key.size() == 1) {
            return single[static_cast<unsigned char>(key.front())];
        }
        if (key.size() == 2) {
            return pairs[pair_key(key)];
        }
        if (key.size() > max_length) {
            return missing;
        }
        // Custom vocabularies may have keys too large for the compact length field.
        if (key.size() > std::numeric_limits<std::uint32_t>::max()) {
            const auto found = storage.find(key);
            return found == storage.end() ? missing : found->second;
        }
        const auto& slot = slots[position(key)];
        return slot.size == 0 ? missing : slot.rank;
    }

    void small(std::string_view text, Output out) const {
        struct Part {
            std::uint32_t start;
            Rank merged;
            Score next_pair;
        };
        std::array<Part, short_limit + 1> parts;
        auto n = static_cast<std::uint32_t>(text.size());
        for (std::uint32_t i = 0; i + 1 < n; ++i) {
            parts[i] = {i, 0, pairs[pair_key(text.substr(i, 2))]};
        }
        parts[n - 1] = {n - 1, 0, missing};
        parts[n] = {n, 0, missing};
        // The whole piece already missed the initial lookup. With two
        // remaining parts their union cannot be a candidate.
        while (n > 2) {
            std::size_t best = 0;
            for (std::size_t i = 1; i + 1 < n; ++i) {
                if (parts[i].next_pair < parts[best].next_pair) {
                    best = i;
                }
            }
            if (parts[best].next_pair == missing) {
                break;
            }
            parts[best].merged = static_cast<Rank>(parts[best].next_pair);
            for (auto i = best + 1; i < n; ++i) {
                parts[i] = parts[i + 1];
            }
            if (--n == 2) {
                break;
            }
            // Only the two edges adjacent to the merged part changed.
            for (auto i = best ? best - 1 : 0; i <= best && i + 1 < n; ++i) {
                parts[i].next_pair = lookup(text.substr(parts[i].start, parts[i + 2].start - parts[i].start));
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            const auto start = parts[i].start;
            *out++ = parts[i + 1].start == start + 1
                ? checked(single[static_cast<unsigned char>(text[start])]) : parts[i].merged;
        }
    }

    void large(std::string_view text, Output out) const {
        struct Node {
            std::size_t prev, next;
        };
        struct Merge {
            Rank rank;
            std::size_t left, right, end;
            bool operator>(const Merge& other) const {
                return rank != other.rank ? rank > other.rank : left > other.left;
            }
        };
        const auto n = text.size();
        std::vector<Node> nodes(n);
        std::priority_queue<Merge, std::vector<Merge>, std::greater<>> pending;
        const auto offer = [&](auto& queue, std::size_t left) {
            if (left == n || nodes[left].next == n) {
                return;
            }
            const auto right = nodes[left].next;
            const auto end = nodes[right].next;
            const auto rank = lookup(text.substr(left, end - left));
            if (rank != missing) {
                queue.push({static_cast<Rank>(rank), left, right, end});
            }
        };
        for (std::size_t i = n; i > 0; --i) {
            const auto pos = i - 1;
            nodes[pos] = {pos ? pos - 1 : n, i};
            offer(pending, pos);
        }
        while (!pending.empty()) {
            const auto [rank, left, right, end] = pending.top();
            pending.pop();
            // Endpoints only move right. A removed node points to itself.
            if (nodes[left].next != right || nodes[right].next != end) {
                continue;
            }
            nodes[right].next = right;
            nodes[left].next = end;
            if (end != n) {
                nodes[end].prev = left;
            }
            offer(pending, nodes[left].prev);
            offer(pending, left);
        }
        for (std::size_t i = 0; i < n; i = nodes[i].next) {
            *out++ = checked(lookup(text.substr(i, nodes[i].next - i)));
        }
    }
};

Encoding::Encoding(Ranks ranks) {
    for (const auto& [bytes, rank] : ranks) {
        if (bytes.empty() || !decoder_.emplace(rank, bytes).second) {
            throw std::invalid_argument("Tokens must be nonempty and ranks unique");
        }
    }
    index_ = std::make_shared<Index>(std::move(ranks));
}

Encoding::Encoding(std::string_view vocabulary, const std::filesystem::path& source)
    : index_(std::make_shared<Index>(detail::load_vocabulary(vocabulary, source))) {}

bool Encoding::has_ordinary(Rank id) const {
    return !index_->vocab.bytes(id).empty();
}

std::string Encoding::decode_bytes(std::span<const Rank> tokens) const {
    std::string bytes;
    for (const auto id : tokens) {
        const auto piece = index_->vocab.bytes(id);
        if (piece.empty()) {
            bytes += decoder_.at(id);
        } else {
            bytes += piece;
        }
    }
    return bytes;
}

void Encoding::append_piece(std::string_view piece, Output out) const {
    if (piece.empty()) {
        return;
    }
    if (const auto rank = index_->lookup(piece); rank != missing) {
        *out++ = static_cast<Rank>(rank);
    } else if (piece.size() <= short_limit) {
        index_->small(piece, out);
    } else {
        index_->large(piece, out);
    }
}

std::vector<Rank> Encoding::encode_single_piece(std::string_view piece) const {
    std::vector<Rank> result;
    append_piece(piece, std::back_inserter(result));
    return result;
}
}
