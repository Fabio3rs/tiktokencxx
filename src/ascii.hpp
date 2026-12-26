#pragma once

#include <algorithm>
#include <string_view>

namespace tiktokencxx::detail {
enum class Family { gpt, cl, o };

class Ascii {
public:
    explicit Ascii(Family family) : family_(family) {}

    // Return zero whenever PCRE2 needs to decide the boundary. For example,
    // a non-ASCII character can extend a word, number or case-insensitive suffix.
    std::size_t prefix(std::string_view text) const {
        const auto start = text.front() == ' ' ? 1U : 0U;
        if (text.size() <= start) {
            return 0;
        }
        const auto word = text.substr(start);
        const auto first = word.front();
        if (first >= '0' && first <= '9') {
            if (start && family_ != Family::gpt) {
                return 0;
            }
            const auto limit = family_ == Family::gpt ? word.size() : std::min(word.size(), std::size_t{3});
            std::size_t n = 1;
            while (n < limit && word[n] >= '0' && word[n] <= '9') {
                ++n;
            }
            return n < word.size() && high(word[n]) ? 0 : start + n;
        }
        if (!upper(first) && !lower(first)) {
            return 0;
        }
        std::size_t n = 0;
        if (family_ == Family::o) {
            while (n < word.size() && upper(word[n])) {
                ++n;
            }
            while (n < word.size() && lower(word[n])) {
                ++n;
            }
        } else {
            while (n < word.size() && (upper(word[n]) || lower(word[n]))) {
                ++n;
            }
        }
        if (n < word.size() && (high(word[n]) || (family_ == Family::o && word[n] == '\''))) {
            return 0;
        }
        return start + n;
    }

private:
    Family family_;
    static bool upper(char c) { return c >= 'A' && c <= 'Z'; }
    static bool lower(char c) { return c >= 'a' && c <= 'z'; }
    static bool high(char c) { return static_cast<unsigned char>(c) >= 128; }
};
}
