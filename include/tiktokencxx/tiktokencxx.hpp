#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tiktokencxx {
using Rank = std::uint32_t;
using Ranks = std::map<std::string, Rank, std::less<>>;

struct SpecialTokens {
    bool allow_all = false;
    std::set<std::string> allowed{};
    // nullopt rejects every known special outside the allowed set.
    std::optional<std::set<std::string>> disallowed{};
};

enum class DecodeErrors { replace, strict };

class Encoding {
public:
    explicit Encoding(Ranks ranks);

    // Text methods require an encoding from get_encoding and valid UTF-8.
    [[nodiscard]] std::vector<Rank> encode_ordinary(std::string_view text) const;
    [[nodiscard]] std::vector<Rank> encode(std::string_view text, const SpecialTokens& policy = {}) const;
    // Input is one pre-tokenized piece of arbitrary bytes.
    [[nodiscard]] std::vector<Rank> encode_single_piece(std::string_view piece) const;
    [[nodiscard]] std::string decode_bytes(std::span<const Rank> tokens) const;
    [[nodiscard]] std::string decode(std::span<const Rank> tokens,
                                     DecodeErrors errors = DecodeErrors::replace) const;

private:
    struct Rules;
    std::shared_ptr<const Rules> rules_;
    Ranks encoder_;
    std::map<Rank, std::string> decoder_;
    void append_ordinary(std::string_view text, std::back_insert_iterator<std::vector<Rank>> output) const;
    friend Encoding get_encoding(std::string_view, const std::filesystem::path&);
};

// An explicit source may be a single .tiktoken file or a directory.
[[nodiscard]] Encoding get_encoding(std::string_view name, const std::filesystem::path& source = {});
}
