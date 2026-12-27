#pragma once
#include <stdexcept>
#include <tiktokencxx/tiktokencxx.hpp>

// Original exhaustive merge algorithm, kept independent for differential tests.
namespace reference {
using tiktokencxx::Rank;
inline std::vector<Rank> encode(const tiktokencxx::Ranks &ranks,
                                std::string_view piece) {
    if (const auto found = ranks.find(piece); found != ranks.end()) {
        return {found->second};
    }

    // Each view spans consecutive bytes of the original piece.
    std::vector<std::string_view> parts;
    parts.reserve(piece.size());
    for (std::size_t i = 0; i < piece.size(); ++i) {
        parts.push_back(piece.substr(i, 1));
    }

    while (parts.size() > 1) {
        auto best = parts.end();
        auto lowest = ranks.end();
        for (auto it = parts.begin(); it + 1 != parts.end(); ++it) {
            const auto pair =
                std::string_view(it->data(), it->size() + (it + 1)->size());
            const auto match = ranks.find(pair);
            // Strict comparison keeps the leftmost pair on ties.
            if (match != ranks.end() &&
                (lowest == ranks.end() || match->second < lowest->second)) {
                best = it;
                lowest = match;
            }
        }
        if (best == parts.end()) {
            break;
        }
        *best = std::string_view(best->data(), lowest->first.size());
        parts.erase(best + 1);
    }

    std::vector<Rank> tokens;
    tokens.reserve(parts.size());
    for (const auto part : parts) {
        const auto match = ranks.find(part);
        if (match == ranks.end()) {
            throw std::out_of_range("Missing byte in vocabulary");
        }
        tokens.push_back(match->second);
    }
    return tokens;
}

} // namespace reference
