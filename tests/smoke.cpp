#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef USE_MODULE
import tiktokencxx;
#else
#include <tiktokencxx/tiktokencxx.hpp>
#endif

int main() {
    const tiktokencxx::Ranks ranks{
        {"a", 0}, {"b", 1}, {"c", 2}, {"bc", 3}, {"ab", 4}};
    const tiktokencxx::Encoding encoding(ranks);
    try {
        static_cast<void>(tiktokencxx::get_encoding("invalid"));
        return 1;
    } catch (const std::invalid_argument &) {
        // Exercise the text API and its static link dependencies.
    }
    const auto tokens = encoding.encode_single_piece("abc");
    return tokens == std::vector<tiktokencxx::Rank>{0, 3} &&
                   encoding.decode_bytes(tokens) == "abc" &&
                   encoding.decode_batch(std::vector{tokens, tokens}) ==
                       std::vector<std::string>{"abc", "abc"}
               ? 0
               : 1;
}
