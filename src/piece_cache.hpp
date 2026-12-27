#pragma once

#include <tiktokencxx/tiktokencxx.hpp>

#include <array>
#include <iterator>

namespace tiktokencxx {
// One append_ordinary call owns the cache. Keys borrow its immutable input.
struct Encoding::PieceCache {
    struct Entry {
        static constexpr Rank rank_mask = (1U << 20) - 1;
        std::uint32_t offset;
        // Bits 0..19 hold the first rank, 24..26 the count and 27..31 the byte length.
        std::uint32_t first;
        std::uint64_t rest; // Three more 20-bit ranks, least significant first.

        bool read(std::string_view key, std::string_view source,
                  std::back_insert_iterator<std::vector<Rank>> out) const {
            if ((first >> 27) != key.size() || key != source.substr(offset, key.size())) {
                return false;
            }
            *out++ = first & rank_mask;
            *out++ = static_cast<Rank>(rest & rank_mask);
            const auto count = (first >> 24) & 7U;
            if (count >= 3) {
                *out++ = static_cast<Rank>((rest >> 20) & rank_mask);
            }
            if (count == 4) {
                *out++ = static_cast<Rank>(rest >> 40);
            }
            return true;
        }
    };
    static_assert(sizeof(Entry) == 16);
    static constexpr std::size_t min_text = 16 * 1024;
    static constexpr std::size_t capacity = 4096;
    std::string_view input;
    std::array<unsigned char, capacity> tags{};
    std::array<Entry, capacity> entries;

    void store(std::size_t pos, unsigned char tag, std::string_view key, std::uint32_t count,
               Rank a, Rank b, Rank c, Rank d) {
        if ((a | b | c | d) > Entry::rank_mask) {
            return;
        }
        tags[pos] = tag;
        entries[pos] = {static_cast<std::uint32_t>(key.data() - input.data()),
                        a | (count << 24) | (static_cast<Rank>(key.size()) << 27),
                        b | (std::uint64_t{c} << 20) | (std::uint64_t{d} << 40)};
    }
};
}
