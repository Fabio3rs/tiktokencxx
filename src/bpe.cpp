#include "piece_cache.hpp"
#include "vocabulary.hpp"

#if TIKTOKENCXX_SSE2 && (defined(__SSE2__) || defined(_M_X64) ||               \
                         (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define TIKTOKENCXX_USE_SSE2 1
#else
#define TIKTOKENCXX_USE_SSE2 0
#endif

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
    return std::size_t{static_cast<unsigned char>(s[0])} * 256 +
           static_cast<unsigned char>(s[1]);
}

Rank checked(Score rank) {
    if (rank == missing) {
        throw std::out_of_range("Missing byte in vocabulary");
    }
    return static_cast<Rank>(rank);
}
} // namespace

struct Encoding::Index {
    struct Slot {
        union {
            std::uint64_t value = 0;
            const char *data;
        };
        Rank rank{};
        std::uint32_t size{};
    };

    // The owned keys outlive every view in the table, including on Encoding
    // copies.
    Ranks storage;
    detail::Vocabulary vocab;
    std::array<Score, detail::Vocabulary::byte_count> single;
    std::vector<Score> pairs;
    std::vector<Slot> slots;
#if TIKTOKENCXX_USE_SSE2
    static constexpr std::size_t group_size = 16;
    std::vector<unsigned char> controls;
#endif

    static unsigned char signature(std::size_t hash) {
        // Zero marks an empty slot. The low hash bits select the starting slot.
        return static_cast<unsigned char>((hash >> 24) | 1U);
    }

    void resize_slots(std::size_t count) {
        slots.resize(std::bit_ceil(count));
#if TIKTOKENCXX_USE_SSE2
        controls.resize(slots.size() + group_size);
#endif
    }

    // Loaded vocabularies have ranks below UINT32_MAX. Custom ranks can use
    // the full range and stay in the general table.
    static constexpr Rank empty_rank = std::numeric_limits<Rank>::max();
    struct ShortSlot {
        std::uint32_t value{};
        Rank rank = empty_rank;
    };
    std::array<std::vector<ShortSlot>, 2> short_slots;
    std::size_t max_length = 0;

    explicit Index(Ranks ranks)
        : storage(std::move(ranks)),
          pairs(detail::Vocabulary::pair_count, missing) {
        resize_slots(storage.size() * 2 + 1);
        single.fill(missing);
        for (const auto &[bytes, rank] : storage) {
            insert(bytes, rank);
        }
    }

    explicit Index(detail::Vocabulary data)
        : vocab(std::move(data)),
          pairs(detail::Vocabulary::pair_count, missing) {
        std::array<std::size_t, 2> counts{};
        std::size_t longer = 0;
        for (std::size_t i = 1; i < vocab.offsets.size(); ++i) {
            const auto length = vocab.offsets[i] - vocab.offsets[i - 1];
            if (length == 3 || length == 4) {
                ++counts[length - 3];
            } else if (length > 4) {
                ++longer;
            }
        }
        // Keep the frequently queried short tables at most one third full.
        // The general table can reach two thirds. Always leave an empty slot.
        for (std::size_t i = 0; i < counts.size(); ++i) {
            short_slots[i].resize(std::bit_ceil(counts[i] * 3 + 1));
        }
        resize_slots(longer + longer / 2 + 1);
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
        } else if (bytes.size() <= 4 && !short_slots[0].empty()) {
            auto &table = short_slots[bytes.size() - 3];
            const auto value = short_key(bytes);
            table[short_position(table, value)] = {value, rank};
        } else if (bytes.size() <= std::numeric_limits<std::uint32_t>::max()) {
            const auto value = bytes.size() <= 8 ? pack(bytes) : 0;
            const auto hash = key_hash(bytes, value);
            const auto pos = position(bytes, value, hash);
#if TIKTOKENCXX_USE_SSE2
            controls[pos] = signature(hash);
            // Mirror the prefix so an unaligned group can wrap around the
            // table.
            if (pos < group_size) {
                controls[slots.size() + pos] = controls[pos];
            }
#endif
            auto &slot = slots[pos];
            slot.size = static_cast<std::uint32_t>(bytes.size());
            slot.rank = rank;
            if (bytes.size() <= 8) {
                slot.value = value;
            } else {
                slot.data = bytes.data();
            }
        }
    }

    // Separate tables make the length implicit. The two pairs overlap
    // for three bytes, so no load can cross the end of the input.
    static std::uint32_t short_key(std::string_view key) {
        return static_cast<std::uint32_t>(
            pair_key(key) | (pair_key(key.substr(key.size() - 2)) << 16));
    }

    static std::size_t short_position(const std::vector<ShortSlot> &table,
                                      std::uint32_t value,
                                      std::size_t *piece_hash = nullptr) {
        const auto mask = table.size() - 1;
        const auto hash = bucket(value, 0);
        if (piece_hash != nullptr) {
            *piece_hash = hash;
        }
        auto i = hash & mask;
        while (table[i].rank != empty_rank && table[i].value != value) {
            i = (i + 1) & mask;
        }
        return i;
    }

    // The first and last four bytes cover a 4..8-byte key completely.
    // The length is checked separately, including for keys containing NUL.
    static std::uint64_t pack(std::string_view key) {
        if (key.size() == 3) {
            return pair_key(key) |
                   (std::uint64_t{static_cast<unsigned char>(key[2])} << 16);
        }
        std::array<char, 4> first{}, last{};
        std::copy_n(key.begin(), 4, first.begin());
        std::copy_n(key.substr(key.size() - 4).begin(), 4, last.begin());
        return std::bit_cast<std::uint32_t>(first) |
               (std::uint64_t{std::bit_cast<std::uint32_t>(last)} << 32);
    }

    static std::uint32_t bucket(std::uint64_t value, std::size_t length) {
        // High half of a wrapping 64-bit multiplicative hash.
        const auto mixed =
            value ^ (value >> 29) ^ (std::uint64_t{length} << 15);
        constexpr std::uint64_t multiplier = 0x9e3779b97f4a7c15ULL;
        std::uint64_t product{};
#if defined(__GNUC__) || defined(__clang__)
        static_cast<void>(__builtin_mul_overflow(mixed, multiplier, &product));
#else
        product = mixed * multiplier;
#endif
        return static_cast<std::uint32_t>(product >> 32);
    }

    static std::size_t key_hash(std::string_view key, std::uint64_t value) {
        return key.size() <= 8 ? bucket(value, key.size())
                               : std::hash<std::string_view>{}(key);
    }

    [[gnu::always_inline]] std::size_t position(std::string_view key,
                                                std::uint64_t value,
                                                std::size_t hash) const {
        const auto mask = slots.size() - 1;
        auto i = hash & mask;
        if (key.size() <= 8) {
            while (slots[i].size != 0 &&
                   (slots[i].size != key.size() || slots[i].value != value)) {
                i = (i + 1) & mask;
            }
            return i;
        }
        while (slots[i].size != 0 &&
               (slots[i].size != key.size() ||
                std::string_view(slots[i].data, slots[i].size) != key)) {
            i = (i + 1) & mask;
        }
        return i;
    }

    [[gnu::always_inline]] Score
    lookup(std::string_view key, std::size_t *piece_hash = nullptr) const {
        if (key.size() == 1) {
            return single[static_cast<unsigned char>(key.front())];
        }
        if (key.size() == 2) {
            return pairs[pair_key(key)];
        }
        if (key.size() <= 4 && !short_slots[0].empty()) {
            const auto &table = short_slots[key.size() - 3];
            const auto rank =
                table[short_position(table, short_key(key), piece_hash)].rank;
            return rank == empty_rank ? missing : rank;
        }
        if (key.size() > max_length) {
            return missing;
        }
        // Custom vocabularies may have keys too large for the compact length
        // field.
        if (key.size() > std::numeric_limits<std::uint32_t>::max()) {
            const auto found = storage.find(key);
            return found == storage.end() ? missing : found->second;
        }
        const auto value = key.size() <= 8 ? pack(key) : 0;
        const auto hash = key_hash(key, value);
        if (piece_hash != nullptr) {
            *piece_hash = hash;
        }
#if TIKTOKENCXX_USE_SSE2
        const auto wanted = _mm_set1_epi8(std::bit_cast<char>(signature(hash)));
        const auto mask = slots.size() - 1;
        auto i = hash & mask;
        for (;;) {
            std::array<unsigned char, group_size> bytes;
            std::copy_n(std::span(controls).subspan(i).begin(), group_size,
                        bytes.begin());
            const auto group = std::bit_cast<__m128i>(bytes);
            const auto empty = static_cast<unsigned>(
                _mm_movemask_epi8(_mm_cmpeq_epi8(group, _mm_setzero_si128())));
            auto matches = static_cast<unsigned>(
                _mm_movemask_epi8(_mm_cmpeq_epi8(group, wanted)));
            // Linear probing ends at the first empty slot, even within a group.
            if (empty != 0) {
                matches &= (1U << std::countr_zero(empty)) - 1;
            }
            while (matches != 0) {
                const auto offset =
                    static_cast<std::size_t>(std::countr_zero(matches));
                const auto &slot = slots[(i + offset) & mask];
                if (slot.size == key.size() &&
                    (key.size() <= 8
                         ? slot.value == value
                         : std::string_view(slot.data, slot.size) == key)) {
                    return slot.rank;
                }
                matches &= matches - 1;
            }
            if (empty != 0) {
                return missing;
            }
            i = (i + group_size) & mask;
        }
#else
        const auto &slot = slots[position(key, value, hash)];
        return slot.size == 0 ? missing : slot.rank;
#endif
    }

    void small(std::string_view text, Output out, PieceCache *cache,
               std::size_t piece_hash) const {
        const bool probe = cache != nullptr &&
                           text.size() >= PieceCache::min_piece &&
                           text.size() <= PieceCache::max_piece;
        const auto tag = signature(piece_hash);
        const auto pos = piece_hash % PieceCache::capacity;
        if (probe && cache->tags[pos] == tag &&
            cache->entries[pos].read(text, cache->input, out)) {
            return;
        }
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
                parts[i].next_pair = lookup(text.substr(
                    parts[i].start, parts[i + 2].start - parts[i].start));
            }
        }
        const auto result = [&](std::size_t i) {
            const auto start = parts[i].start;
            return parts[i + 1].start == start + 1
                       ? checked(
                             single[static_cast<unsigned char>(text[start])])
                       : parts[i].merged;
        };
        if (probe && n <= 4) {
            // A whole-piece miss leaves at least two ranks for cacheable
            // pieces.
            const auto a = result(0);
            const auto b = result(1);
            const auto c = n >= 3 ? result(2) : 0U;
            const auto d = n == 4 ? result(3) : 0U;
            *out++ = a;
            *out++ = b;
            if (n >= 3) {
                *out++ = c;
            }
            if (n == 4) {
                *out++ = d;
            }
            cache->store(pos, tag, text, n, a, b, c, d);
            return;
        }
        for (std::size_t i = 0; i < n; ++i) {
            *out++ = result(i);
        }
    }

    void large(std::string_view text, Output out) const {
        struct Node {
            std::size_t prev, next;
        };
        struct Merge {
            Rank rank;
            std::size_t left, right, end;
            bool operator>(const Merge &other) const {
                return rank != other.rank ? rank > other.rank
                                          : left > other.left;
            }
        };
        const auto n = text.size();
        std::vector<Node> nodes(n);
        std::priority_queue<Merge, std::vector<Merge>, std::greater<>> pending;
        const auto offer = [&](auto &queue, std::size_t left) {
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
    for (const auto &[bytes, rank] : ranks) {
        if (bytes.empty() || !decoder_.emplace(rank, bytes).second) {
            throw std::invalid_argument(
                "Tokens must be nonempty and ranks unique");
        }
    }
    index_ = std::make_shared<Index>(std::move(ranks));
}

Encoding::Encoding(std::string_view vocabulary,
                   const std::filesystem::path &source)
    : index_(std::make_shared<Index>(
          detail::load_vocabulary(vocabulary, source))) {}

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

void Encoding::append_piece(std::string_view piece, Output out,
                            PieceCache *cache) const {
    if (piece.empty()) {
        return;
    }
    std::size_t piece_hash = 0;
    if (const auto rank = index_->lookup(piece, &piece_hash); rank != missing) {
        *out++ = static_cast<Rank>(rank);
    } else if (piece.size() <= short_limit) {
        index_->small(piece, out, cache, piece_hash);
    } else {
        index_->large(piece, out);
    }
}

std::vector<Rank> Encoding::encode_single_piece(std::string_view piece) const {
    std::vector<Rank> result;
    append_piece(piece, std::back_inserter(result));
    return result;
}
} // namespace tiktokencxx
