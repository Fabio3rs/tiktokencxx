#include "reference.hpp"
#include <gtest/gtest.h>
#include <limits>
#include <random>
#include <tiktokencxx/tiktokencxx.hpp>

using tiktokencxx::Encoding;
using Tokens = std::vector<tiktokencxx::Rank>;

TEST(EncodingTest, MergesLeftmostThenReconsidersNeighbors) {
    const Encoding encoding({{"a", 0}, {"b", 1}, {"aa", 2}, {"aab", 3}});
    EXPECT_EQ(encoding.encode_single_piece("aaa"), (Tokens{2, 0}));
    EXPECT_EQ(encoding.encode_single_piece("aaba"), (Tokens{3, 0}));
}

TEST(EncodingTest, HandlesBinaryAndEmptyPieces) {
    const std::string bytes("\0\xff", 2);
    const Encoding encoding({{bytes.substr(0, 1), 1}, {bytes.substr(1), 2}});
    EXPECT_EQ(encoding.decode_bytes(encoding.encode_single_piece(bytes)),
              bytes);
    EXPECT_TRUE(encoding.encode_single_piece("").empty());
    EXPECT_TRUE(encoding.decode_bytes({}).empty());
}

TEST(EncodingTest, RejectsInvalidVocabularyAndUnknownTokens) {
    EXPECT_THROW((Encoding{{{"a", 0}, {"b", 0}}}), std::invalid_argument);
    EXPECT_THROW((Encoding{{{"", 0}}}), std::invalid_argument);
    const Encoding encoding({{"a", 0}});
    EXPECT_THROW(static_cast<void>(encoding.encode_single_piece("b")),
                 std::out_of_range);
    EXPECT_THROW(static_cast<void>(encoding.decode_bytes(Tokens{1})),
                 std::out_of_range);
}

TEST(EncodingTest, HandlesUtf8AcrossTokensAndMalformedSequences) {
    const Encoding encoding(
        {{"\xf0\x9f", 1}, {"\x91\x8d", 2}, {"\xed\xa0\x80", 3}, {"x", 4}});
    EXPECT_EQ(encoding.decode(Tokens{1, 2}), "\xf0\x9f\x91\x8d");
    EXPECT_EQ(encoding.decode(Tokens{1, 4}), "\xef\xbf\xbdx");
    EXPECT_EQ(encoding.decode(Tokens{3}),
              "\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd");
    EXPECT_THROW(static_cast<void>(encoding.decode(
                     Tokens{1}, tiktokencxx::DecodeErrors::strict)),
                 std::invalid_argument);
    EXPECT_THROW(static_cast<void>(encoding.encode("x")), std::logic_error);
    EXPECT_THROW(static_cast<void>(tiktokencxx::get_encoding("unknown")),
                 std::invalid_argument);
}

TEST(BatchTest, DecodesInOrderAndReportsTheFirstError) {
    const Encoding encoding({{"a", 0}, {"b", 1}, {"\xff", 2}});
    std::vector<Tokens> batch;
    std::vector<std::string> expected;
    for (std::size_t i = 0; i < 2000; ++i) {
        batch.emplace_back(i % 97, i % 2);
        expected.emplace_back(i % 97, i % 2 ? 'b' : 'a');
    }
    const auto strict = tiktokencxx::DecodeErrors::strict;
    for (const auto threads : {0U, 1U, 2U, 8U, 5000U}) {
        EXPECT_EQ(encoding.decode_batch(batch, strict, threads), expected);
        EXPECT_TRUE(encoding.decode_batch({}, strict, threads).empty());
    }
    // The error types identify which input was reported.
    batch[700].push_back(2);
    batch[701].push_back(9);
    batch[1999].push_back(9);
    for (int round = 0; round < 50; ++round) {
        EXPECT_THROW(static_cast<void>(encoding.decode_batch(batch, strict, 8)),
                     std::invalid_argument);
    }
    batch[699].push_back(9);
    EXPECT_THROW(static_cast<void>(encoding.decode_batch(batch, strict, 8)),
                 std::out_of_range);
    EXPECT_THROW(static_cast<void>(encoding.encode_ordinary_batch(
                     std::vector<std::string_view>{"a"})),
                 std::logic_error);
}

#ifdef TEST_CL100K
TEST(BatchTest, MatchesSerialEncodingForUnevenInputs) {
    const auto encoding = tiktokencxx::get_encoding("cl100k_base", TEST_CL100K);
    std::vector<std::string> storage;
    for (std::size_t i = 0; i < 400; ++i) {
        std::string text;
        // Some inputs are long enough to use the per-call piece cache.
        for (std::size_t j = 0; j < (i % 50 == 0 ? 3000 : i % 7); ++j) {
            text += "tokenização " + std::to_string(i * j) + " xyzzy\n";
        }
        storage.push_back(text + (i % 3 == 0 ? "<|endoftext|>" : ""));
    }
    const std::vector<std::string_view> texts(storage.begin(), storage.end());
    const tiktokencxx::SpecialTokens policy{.allow_all = true};
    std::vector<Tokens> ordinary;
    std::vector<Tokens> special;
    for (const auto text : texts) {
        ordinary.push_back(encoding.encode_ordinary(text));
        special.push_back(encoding.encode(text, policy));
    }
    for (const auto threads : {0U, 1U, 3U, 16U}) {
        EXPECT_EQ(encoding.encode_ordinary_batch(texts, threads), ordinary);
        EXPECT_EQ(encoding.encode_batch(texts, policy, threads), special);
    }
    EXPECT_EQ(encoding.decode_batch(special), storage);
    EXPECT_THROW(static_cast<void>(encoding.encode_batch(texts)),
                 std::invalid_argument);
}

TEST(EncodingTest, Cl100kOriginalVocabulary) {
    const auto encoding = tiktokencxx::get_encoding("cl100k_base", TEST_CL100K);
    // Each pair shares a packed short key. Length must distinguish hits and
    // misses.
    EXPECT_EQ(encoding.encode_single_piece("aaa"), Tokens{33746});
    EXPECT_EQ(encoding.encode_single_piece("aaaa"), Tokens{29558});
    EXPECT_EQ(encoding.encode_single_piece("abc"), Tokens{13997});
    EXPECT_EQ(encoding.encode_single_piece("abbc"), (Tokens{370, 9081}));
    EXPECT_EQ(encoding.encode("hello world"), (Tokens{15339, 1917}));
    EXPECT_EQ(encoding.encode("'rer"), (Tokens{2351, 81}));
    EXPECT_EQ(encoding.encode("today\n  \n"), (Tokens{31213, 14211}));
    EXPECT_EQ(encoding.encode_ordinary("<|endoftext|>"),
              (Tokens{27, 91, 8862, 728, 428, 91, 29}));
    EXPECT_THROW(static_cast<void>(encoding.encode("a<|endoftext|>b")),
                 std::invalid_argument);
    EXPECT_THROW(static_cast<void>(encoding.encode("a b \xff")),
                 std::invalid_argument);
    EXPECT_THROW(static_cast<void>(encoding.decode_bytes(Tokens{100256})),
                 std::out_of_range);
    EXPECT_THROW(
        static_cast<void>(tiktokencxx::get_encoding("o200k_base", TEST_CL100K)),
        std::invalid_argument);

    tiktokencxx::SpecialTokens policy{.allowed = {"<|endoftext|>"}};
    EXPECT_EQ(encoding.encode("hello <|endoftext|>", policy),
              (Tokens{15339, 220, 100257}));
    EXPECT_THROW(static_cast<void>(encoding.encode("<|fim_prefix|>", policy)),
                 std::invalid_argument);
    policy.disallowed.emplace();
    EXPECT_EQ(encoding.encode("<|fim_prefix|>", policy),
              encoding.encode_ordinary("<|fim_prefix|>"));
    policy.disallowed->insert("<|endoftext|>");
    EXPECT_THROW(static_cast<void>(encoding.encode("<|endoftext|>", policy)),
                 std::invalid_argument);
}
#endif

TEST(EncodingTest, MatchesExhaustiveMergesAcrossThreshold) {
    const tiktokencxx::Ranks ranks{
        {"a", 50},
        {"b", 51},
        {"c", 52},
        {"aa", 3},
        {"ab", 2},
        {"bc", 4},
        {"ac", 1},
        {"aaa", 13},
        {"aaaa", 9},
        {"abc", 0},
        {"abb", 8},
        {"aba", 7},
        {"abab", 6},
        {"ababab", 10},
        {"ca", std::numeric_limits<tiktokencxx::Rank>::max()}};
    const Encoding encoding(ranks);
    std::minstd_rand rng(29);
    for (const auto length :
         {1U, 2U, 3U, 15U, 63U, 64U, 65U, 66U, 127U, 256U}) {
        std::string input(length, 'a');
        for (int round = 0; round < 25; ++round) {
            EXPECT_EQ(encoding.encode_single_piece(input),
                      reference::encode(ranks, input));
            for (auto &c : input) {
                c = static_cast<char>('a' + rng() % 3);
            }
        }
    }
}

TEST(EncodingTest, LongRepetitionsAndMissingSingleBytes) {
    const Encoding encoding({{"aa", 0}, {"aaaa", 1}, {"aaaaaaaa", 2}});
    EXPECT_EQ(encoding.encode_single_piece(std::string(51648, 'a')),
              Tokens(6456, 2));
    EXPECT_THROW(
        static_cast<void>(encoding.encode_single_piece(std::string(129, 'a'))),
        std::out_of_range);
}

TEST(EncodingTest, PackedKeysKeepLengthEmbeddedZerosAndFullRanks) {
    const auto max = std::numeric_limits<tiktokencxx::Rank>::max();
    tiktokencxx::Ranks ranks{
        {std::string(1, 0), 55}, {"x", 0}, {"xy", max}, {"y", 1}};
    for (unsigned length = 3; length <= 12; ++length) {
        ranks.emplace(std::string(length, '\0'), length);
        ranks.emplace(std::string(length, '\xff'), length + 20);
    }
    ranks.emplace("abcd1efgh", 99);
    ranks.emplace("abcd2efgh", 100);
    const Encoding encoding(ranks);
    for (const auto &[text, rank] : ranks) {
        EXPECT_EQ(encoding.encode_single_piece(text), Tokens{rank});
    }
    EXPECT_EQ(encoding.encode_single_piece("xyx"), (Tokens{max, 0}));
    EXPECT_EQ(encoding.encode_single_piece(std::string(33, '\0')),
              reference::encode(ranks, std::string(33, '\0')));
}
