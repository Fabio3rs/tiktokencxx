#pragma once
#include <tiktokencxx/tiktokencxx.hpp>

namespace tiktokencxx::detail {
struct Vocabulary {
    std::string pool;
    std::vector<std::uint32_t> offsets;
    std::vector<Rank> direct;

    std::string_view bytes(Rank id) const {
        if (offsets.empty() || id >= offsets.size() - 1) {
            return {};
        }
        return std::string_view(pool).substr(offsets[id], offsets[id + 1] - offsets[id]);
    }
};
std::string decode_utf8(std::string_view bytes, DecodeErrors errors);
void load_specials(std::string_view name, const std::filesystem::path& path, Ranks& specials);
Vocabulary load_vocabulary(std::string_view name, const std::filesystem::path& source);
}
