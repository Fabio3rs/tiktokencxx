#include "ascii.hpp"
#include "patterns.hpp"
#include "piece_cache.hpp"
#include "vocabulary.hpp"
#include <tiktokencxx/tiktokencxx.hpp>

#include <pcre2.h>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace tiktokencxx {
namespace {
using Pattern = std::unique_ptr<pcre2_code, decltype(&pcre2_code_free)>;
using Match =
    std::unique_ptr<pcre2_match_data, decltype(&pcre2_match_data_free)>;

Pattern compile(std::string_view pattern) {
    int error{};
    PCRE2_SIZE offset{};
    Pattern code(pcre2_compile(reinterpret_cast<PCRE2_SPTR8>(pattern.data()),
                               pattern.size(),
                               PCRE2_UTF | PCRE2_UCP | PCRE2_ANCHORED, &error,
                               &offset, nullptr),
                 pcre2_code_free);
    if (!code) {
        throw std::runtime_error("PCRE2 compile error " +
                                 std::to_string(error) + " at byte " +
                                 std::to_string(offset));
    }
#if TIKTOKENCXX_PCRE2_JIT
    // pcre2_match automatically uses the interpreter if JIT compilation fails.
    static_cast<void>(pcre2_jit_compile(code.get(), PCRE2_JIT_COMPLETE));
#endif
    return code;
}

Ranks harmony_tokens() {
    Ranks tokens{{"<|startoftext|>", 199998}, {"<|endoftext|>", 199999},
                 {"<|return|>", 200002},      {"<|constrain|>", 200003},
                 {"<|channel|>", 200005},     {"<|start|>", 200006},
                 {"<|end|>", 200007},         {"<|message|>", 200008},
                 {"<|call|>", 200012},        {"<|endofprompt|>", 200018}};
    for (Rank i = 200000; i <= 201087; ++i) {
        if (i <= 200001 || i == 200004 || (i >= 200009 && i <= 200011) ||
            i >= 200013) {
            tokens.emplace("<|reserved_" + std::to_string(i) + "|>", i);
        }
    }
    return tokens;
}
} // namespace

struct Encoding::Rules {
    detail::Family family;
    Pattern pattern;
    Ranks specials;
};

Encoding get_encoding(std::string_view name,
                      const std::filesystem::path &source) {
    return get_encoding(name, source, {});
}

Encoding get_encoding(std::string_view name,
                      const std::filesystem::path &source,
                      const std::filesystem::path &specials_file) {
    auto vocab = name;
    std::string_view pattern;
    Ranks specials;
    if (name == "gpt2" || name == "r50k_base" || name == "p50k_base" ||
        name == "p50k_edit") {
        vocab = name.starts_with("p50k") ? "p50k_base" : "r50k_base";
        pattern = detail::r50k;
        specials = {{"<|endoftext|>", 50256}};
        if (name == "p50k_edit") {
            specials.emplace("<|fim_prefix|>", 50281);
            specials.emplace("<|fim_middle|>", 50282);
            specials.emplace("<|fim_suffix|>", 50283);
        }
    } else if (name == "cl100k_base") {
        pattern = detail::cl100k;
        specials = {{"<|endoftext|>", 100257},
                    {"<|fim_prefix|>", 100258},
                    {"<|fim_middle|>", 100259},
                    {"<|fim_suffix|>", 100260},
                    {"<|endofprompt|>", 100276}};
    } else if (name == "o200k_base" || name == "o200k_harmony") {
        vocab = "o200k_base";
        pattern = detail::o200k;
        specials = name == "o200k_harmony" ? harmony_tokens()
                                           : Ranks{{"<|endoftext|>", 199999},
                                                   {"<|endofprompt|>", 200018}};
    } else {
        throw std::invalid_argument("Unknown encoding " + std::string(name));
    }

    if (!specials_file.empty()) {
        detail::load_specials(name, specials_file, specials);
    }
    Encoding encoding(vocab, source);
    for (const auto &[token, id] : specials) {
        // Harmony defines two names for 200018. Use the spelling decoded by
        // 0.14.0.
        if (name == "o200k_harmony" && token == "<|reserved_200018|>") {
            continue;
        }
        if (encoding.has_ordinary(id) ||
            !encoding.decoder_.emplace(id, token).second) {
            throw std::invalid_argument("Special token ID collision");
        }
    }
    const auto family = pattern == detail::r50k     ? detail::Family::gpt
                        : pattern == detail::cl100k ? detail::Family::cl
                                                    : detail::Family::o;
    encoding.rules_ = std::make_shared<Encoding::Rules>(
        family, compile(pattern), std::move(specials));
    return encoding;
}

void Encoding::append_ordinary(
    std::string_view text,
    std::back_insert_iterator<std::vector<Rank>> output) const {
    if (text.empty()) {
        return;
    }
    std::unique_ptr<PieceCache> cache;
#if TIKTOKENCXX_PIECE_CACHE
    if (text.size() >= PieceCache::min_text && text.size() <= UINT32_MAX) {
        cache = std::make_unique<PieceCache>();
        cache->input = text;
    }
#endif
    auto *code = rules_->pattern.get();
    Match match(pcre2_match_data_create_from_pattern(code, nullptr),
                pcre2_match_data_free);
    if (!match) {
        throw std::bad_alloc();
    }
#if TIKTOKENCXX_ASCII
    detail::Ascii ascii(rules_->family);
#endif
    std::size_t offset = 0;
    while (offset < text.size()) {
#if TIKTOKENCXX_ASCII
        if (offset != 0) {
            if (const auto length = ascii.prefix(text.substr(offset))) {
                append_piece(text.substr(offset, length), output, cache.get());
                offset += length;
                continue;
            }
        }
#endif
        // The first call checks the entire subject. All subsequent offsets are
        // match boundaries.
        const auto options = offset == 0 ? 0U : PCRE2_NO_UTF_CHECK;
        int rc =
            pcre2_match(code, reinterpret_cast<PCRE2_SPTR8>(text.data()),
                        text.size(), offset, options, match.get(), nullptr);
        if (rc == PCRE2_ERROR_JIT_STACKLIMIT) {
            rc = pcre2_match(code, reinterpret_cast<PCRE2_SPTR8>(text.data()),
                             text.size(), offset, options | PCRE2_NO_JIT,
                             match.get(), nullptr);
        }
        if (rc <= PCRE2_ERROR_UTF8_ERR1 && rc >= PCRE2_ERROR_UTF8_ERR21) {
            throw std::invalid_argument("Invalid UTF-8 input");
        }
        if (rc < 0) {
            throw std::runtime_error("PCRE2 match error " + std::to_string(rc) +
                                     " at byte " + std::to_string(offset));
        }
        // PCRE2 always stores group zero as the first pair of byte offsets.
        std::array<PCRE2_SIZE, 2> bounds{};
        std::copy_n(pcre2_get_ovector_pointer(match.get()), bounds.size(),
                    bounds.begin());
        if (bounds[0] != offset || bounds[1] <= offset) {
            throw std::runtime_error("Invalid PCRE2 match boundaries");
        }
        append_piece(text.substr(offset, bounds[1] - offset), output,
                     cache.get());
        offset = bounds[1];
    }
}

std::vector<Rank> Encoding::encode_ordinary(std::string_view text) const {
    if (!rules_) {
        throw std::logic_error("Text encoding requires get_encoding");
    }
    std::vector<Rank> tokens;
    tokens.reserve(text.size() / 3);
    append_ordinary(text, std::back_inserter(tokens));
    return tokens;
}

std::vector<Rank> Encoding::encode(std::string_view text,
                                   const SpecialTokens &policy) const {
    if (!rules_) {
        throw std::logic_error("Text encoding requires get_encoding");
    }
    if (policy.disallowed) {
        for (const auto &literal : *policy.disallowed) {
            if (text.find(literal) != std::string_view::npos) {
                throw std::invalid_argument("Disallowed special token " +
                                            literal);
            }
        }
    }
    std::vector<Rank> tokens;
    std::size_t start = 0;
    // All registered specials have the form <|name|>. Unknown and ordinary
    // markers must stay in the same subject so they introduce no BPE boundary.
    for (auto pos = text.find("<|"); pos != std::string_view::npos;
         pos = text.find("<|", pos + 2)) {
        const auto end = text.find_first_of("<|", pos + 2);
        if (end == std::string_view::npos || text.substr(end, 2) != "|>") {
            continue;
        }
        const auto found =
            rules_->specials.find(text.substr(pos, end + 2 - pos));
        if (found == rules_->specials.end()) {
            continue;
        }
        if (!policy.allow_all && !policy.allowed.contains(found->first)) {
            if (!policy.disallowed) {
                throw std::invalid_argument("Disallowed special token " +
                                            found->first);
            }
            continue;
        }
        append_ordinary(text.substr(start, pos - start),
                        std::back_inserter(tokens));
        tokens.push_back(found->second);
        start = end + 2;
    }
    append_ordinary(text.substr(start), std::back_inserter(tokens));
    return tokens;
}
} // namespace tiktokencxx
