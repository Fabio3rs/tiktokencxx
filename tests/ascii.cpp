#include "ascii.hpp"
#include "patterns.hpp"

#include <gtest/gtest.h>
#include <pcre2.h>

#include <algorithm>
#include <array>
#include <memory>
#include <string>

namespace {
using tiktokencxx::detail::Ascii;
using tiktokencxx::detail::Family;

void check_prefixes(Family family, std::string_view pattern) {
    const Ascii scanner(family);
    int error{};
    PCRE2_SIZE offset{};
    std::unique_ptr<pcre2_code, decltype(&pcre2_code_free)> code(
        pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(pattern.data()),
                      pattern.size(), PCRE2_UTF | PCRE2_UCP | PCRE2_ANCHORED,
                      &error, &offset, nullptr),
        pcre2_code_free);
    ASSERT_NE(code, nullptr);
    std::unique_ptr<pcre2_match_data, decltype(&pcre2_match_data_free)> match(
        pcre2_match_data_create_from_pattern(code.get(), nullptr),
        pcre2_match_data_free);
    ASSERT_NE(match, nullptr);

    // Compare each claimed boundary directly, even when a bad split would give
    // the same IDs.
    constexpr std::array<std::string_view, 18> atoms{
        "",   " ", "\n",     "\r",     "\t",     "\v",
        "!",  "/", "'",      "A",      "e",      "1",
        "23", "é", "\u0301", "\u00a0", "\u0662", std::string_view("\0", 1)};
    for (auto a : atoms) {
        for (auto b : atoms) {
            for (auto c : atoms) {
                for (auto d : atoms) {
                    const auto input =
                        std::string(a).append(b).append(c).append(d);
                    if (input.empty()) {
                        continue;
                    }
                    const auto size = scanner.prefix(input);
                    if (!size) {
                        continue; // Production delegates this case to PCRE2.
                    }
                    const int rc = pcre2_match(
                        code.get(), reinterpret_cast<PCRE2_SPTR8>(input.data()),
                        input.size(), 0, 0, match.get(), nullptr);
                    ASSERT_GT(rc, 0);
                    std::array<PCRE2_SIZE, 2> range{};
                    std::copy_n(pcre2_get_ovector_pointer(match.get()), 2,
                                range.begin());
                    ASSERT_EQ(size, range[1]) << testing::PrintToString(input);
                }
            }
        }
    }
}

TEST(AsciiTest, MatchesPcre2Boundaries) {
    check_prefixes(Family::gpt, tiktokencxx::detail::r50k);
    check_prefixes(Family::cl, tiktokencxx::detail::cl100k);
    check_prefixes(Family::o, tiktokencxx::detail::o200k);
}
} // namespace
