#pragma once

#include <algorithm>
#include <string_view>

namespace tiktokencxx::detail {
enum class Family { gpt, cl, o };

class Ascii {
  public:
    explicit Ascii(Family family) : family_(family) {}

    // Return zero whenever PCRE2 needs to decide the boundary. For example,
    // a non-ASCII character can extend a word, number or case-insensitive
    // suffix.
    std::size_t prefix(std::string_view text) const {
        const auto start = text.front() == ' ' ? 1U : 0U;
        if (text.size() == start) {
            return start;
        }
        const auto word = text.substr(start);
        const auto first = word.front();
        if (digit(first)) {
            if (start && family_ != Family::gpt) {
                return start;
            }
            const auto limit = family_ == Family::gpt
                                   ? word.size()
                                   : std::min(word.size(), std::size_t{3});
            std::size_t n = 1;
            while (n < limit && digit(word[n])) {
                ++n;
            }
            return n < word.size() && high(word[n]) ? 0 : start + n;
        }
        if (!letter(first)) {
            if (high(first)) {
                return 0;
            }
            if (space(first)) {
                return whitespace(text);
            }
            // Contractions and optional non-letter prefixes have priority over
            // punctuation.
            if (!start &&
                (first == '\'' || (family_ != Family::gpt && text.size() > 1 &&
                                   letter(text[1])))) {
                return 0;
            }
            std::size_t end = start + 1;
            while (end < text.size() && !letter(text[end]) &&
                   !digit(text[end]) && !space(text[end])) {
                if (high(text[end])) {
                    return 0;
                }
                ++end;
            }
            if (family_ != Family::gpt) {
                while (end < text.size() &&
                       (newline(text[end]) ||
                        (family_ == Family::o && text[end] == '/'))) {
                    ++end;
                }
            }
            return end;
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
        if (n < word.size() &&
            (high(word[n]) || (family_ == Family::o && word[n] == '\''))) {
            return 0;
        }
        return start + n;
    }

  private:
    Family family_;
    static bool upper(char c) { return c >= 'A' && c <= 'Z'; }
    static bool lower(char c) { return c >= 'a' && c <= 'z'; }
    static bool letter(char c) { return upper(c) || lower(c); }
    static bool digit(char c) { return c >= '0' && c <= '9'; }
    static bool newline(char c) { return c == '\r' || c == '\n'; }
    static bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

    std::size_t whitespace(std::string_view text) const {
        std::size_t n = 0, last_break = 0;
        while (n < text.size() && space(text[n])) {
            if (newline(text[n])) {
                last_break = n + 1;
            }
            ++n;
        }
        if (n < text.size() && high(text[n])) {
            return 0;
        }
        if (n == text.size() && family_ != Family::o) {
            return n;
        }
        if (family_ != Family::gpt && last_break) {
            return last_break;
        }
        // A single tab or vertical space can be the prefix of the next word.
        if (n == 1 && family_ != Family::gpt && n < text.size() &&
            letter(text[n])) {
            return 0;
        }
        return n == text.size() || n == 1 ? n : n - 1;
    }

    static bool high(char c) { return static_cast<unsigned char>(c) >= 128; }
};
} // namespace tiktokencxx::detail
