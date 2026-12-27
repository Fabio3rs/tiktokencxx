#include "vocabulary.hpp"

#include <stdexcept>

namespace tiktokencxx {
std::string Encoding::decode(std::span<const Rank> tokens,
                             DecodeErrors errors) const {
    return detail::decode_utf8(decode_bytes(tokens), errors);
}

std::string detail::decode_utf8(std::string_view bytes, DecodeErrors errors) {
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
        const std::size_t width = lead < 0xc2 || lead > 0xf4 ? 0
                                  : lead < 0xe0              ? 2
                                  : lead < 0xf0              ? 3
                                                             : 4;
        while (i < bytes.size() && i - start < width) {
            const auto next = static_cast<unsigned char>(bytes[i]);
            if (next < 0x80 || next > 0xbf) {
                break;
            }
            // Exclude overlong forms, surrogate code points and values above
            // U+10FFFF.
            if (i == start + 1 && ((lead == 0xe0 && next < 0xa0) ||
                                   (lead == 0xed && next > 0x9f) ||
                                   (lead == 0xf0 && next < 0x90) ||
                                   (lead == 0xf4 && next > 0x8f))) {
                break;
            }
            ++i;
        }
        if (i - start == width) {
            result.append(bytes, start, width);
        } else if (errors == DecodeErrors::replace) {
            result += "\xef\xbf\xbd";
        } else {
            throw std::invalid_argument("Invalid UTF-8 at byte " +
                                        std::to_string(start));
        }
    }
    return result;
}
} // namespace tiktokencxx
