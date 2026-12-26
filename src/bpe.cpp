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
        std::string_view bytes;
        Rank rank{};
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
        } else {
            slots[position(bytes)] = {bytes, rank};
        }
    }

    std::size_t position(std::string_view key) const {
        const auto mask = slots.size() - 1;
        auto i = std::hash<std::string_view>{}(key) & mask;
        while (!slots[i].bytes.empty() && slots[i].bytes != key) {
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
        const auto& slot = slots[position(key)];
        return slot.bytes.empty() ? missing : slot.rank;
    }

    void small(std::string_view text, Output out) const {
        struct Part {
            std::size_t start;
            Score next_pair;
        };
        std::array<Part, short_limit + 1> parts;
        auto n = text.size();
        for (std::size_t i = 0; i + 1 < n; ++i) {
            parts[i] = {i, pairs[pair_key(text.substr(i, 2))]};
        }
        parts[n - 1] = {n - 1, missing};
        parts[n] = {n, missing};
        while (n > 1) {
            std::size_t best = 0;
            for (std::size_t i = 1; i + 1 < n; ++i) {
                if (parts[i].next_pair < parts[best].next_pair) {
                    best = i;
                }
            }
            if (parts[best].next_pair == missing) {
                break;
            }
            for (auto i = best + 1; i < n; ++i) {
                parts[i] = parts[i + 1];
            }
            --n;
            // Only the two edges adjacent to the merged part changed.
            for (auto i = best ? best - 1 : 0; i <= best && i + 1 < n; ++i) {
                parts[i].next_pair = lookup(text.substr(parts[i].start, parts[i + 2].start - parts[i].start));
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            *out++ = checked(lookup(text.substr(parts[i].start, parts[i + 1].start - parts[i].start)));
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
