#include <tiktokencxx/tiktokencxx.hpp>

#include <stdexcept>
#include <utility>

namespace tiktokencxx {
Encoding::Encoding(Ranks ranks) : encoder_(std::move(ranks)) {
    for (const auto& [bytes, rank] : encoder_) {
        if (bytes.empty() || !decoder_.emplace(rank, bytes).second) {
            throw std::invalid_argument("Tokens must be nonempty and ranks unique");
        }
    }
}

std::vector<Rank> Encoding::encode_single_piece(std::string_view piece) const {
    if (const auto found = encoder_.find(piece); found != encoder_.end()) {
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
        auto lowest = encoder_.end();
        for (auto it = parts.begin(); it + 1 != parts.end(); ++it) {
            const auto pair = std::string_view(it->data(), it->size() + (it + 1)->size());
            const auto match = encoder_.find(pair);
            // Strict comparison keeps the leftmost pair on ties.
            if (match != encoder_.end() && (lowest == encoder_.end() || match->second < lowest->second)) {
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
        const auto match = encoder_.find(part);
        if (match == encoder_.end()) {
            throw std::out_of_range("Missing byte in vocabulary");
        }
        tokens.push_back(match->second);
    }
    return tokens;
}

std::string Encoding::decode_bytes(std::span<const Rank> tokens) const {
    std::string bytes;
    for (const auto token : tokens) {
        bytes += decoder_.at(token);
    }
    return bytes;
}

std::string Encoding::decode(std::span<const Rank> tokens, DecodeErrors errors) const {
    const auto bytes = decode_bytes(tokens);
    std::string result;
    result.reserve(bytes.size());
    // Consume the maximal valid prefix of each malformed sequence, as Python
    // does with bytes.decode("utf-8", errors="replace").
    for (std::size_t i = 0; i < bytes.size();) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        if (lead < 0x80) {
            result += bytes[i++];
            continue;
        }
        const auto start = i++;
        const std::size_t width = lead < 0xc2 || lead > 0xf4 ? 0 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        while (i < bytes.size() && i - start < width) {
            const auto next = static_cast<unsigned char>(bytes[i]);
            if (next < 0x80 || next > 0xbf) {
                break;
            }
            // Exclude overlong forms, surrogate code points and values above U+10FFFF.
            if (i == start + 1 && ((lead == 0xe0 && next < 0xa0) || (lead == 0xed && next > 0x9f) ||
                                   (lead == 0xf0 && next < 0x90) || (lead == 0xf4 && next > 0x8f))) {
                break;
            }
            ++i;
        }
        if (i - start == width) {
            result.append(bytes, start, width);
        } else if (errors == DecodeErrors::replace) {
            result += "\xef\xbf\xbd";
        } else {
            throw std::invalid_argument("Invalid UTF-8 at byte " + std::to_string(start));
        }
    }
    return result;
}
}
