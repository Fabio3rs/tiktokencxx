#include <tiktokencxx/tiktokencxx.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
std::string read_bytes(std::istream& input) {
    std::size_t size{};
    input >> size;
    if (input.get() != ' ') {
        throw std::runtime_error("Invalid fixture");
    }
    std::string text(size, '\0');
    input.read(text.data(), static_cast<std::streamsize>(size));
    return text;
}
}

// Read length-prefixed binary cases from compare.py, including NUL and CRLF.
int main(int argc, char** argv) {
    if (argc != 4) {
        return 2;
    }
    try {
        std::array<char*, 4> args{};
        std::copy_n(argv, args.size(), args.begin());
        const auto encoding = tiktokencxx::get_encoding(args[1], args[2]);
        std::ifstream input(args[3], std::ios::binary);
        input.exceptions(std::ios::badbit | std::ios::failbit);
        std::size_t count{};
        input >> count;
        for (std::size_t i = 0; i < count; ++i) {
            tiktokencxx::Rank rank{};
            input >> rank;
            const auto piece = read_bytes(input);
            const auto decoded = read_bytes(input);
            const std::vector ids{rank};
            if (encoding.encode_single_piece(piece) != ids || encoding.decode_bytes(ids) != piece ||
                encoding.decode(ids) != decoded) {
                std::cerr << args[1] << " mismatch at rank " << rank << '\n';
                return 1;
            }
        }
        input >> count;
        for (std::size_t i = 0; i < count; ++i) {
            char mode{};
            input >> mode;
            const auto text = read_bytes(input);
            std::size_t n{};
            input >> n;
            std::vector<tiktokencxx::Rank> expected(n);
            for (auto& id : expected) {
                input >> id;
            }
            const auto bytes = read_bytes(input);
            const auto decoded = read_bytes(input);
            const auto actual = mode == 'o' ? encoding.encode_ordinary(text)
                                            : encoding.encode(text, {.allow_all = true});
            if (actual != expected || encoding.decode_bytes(expected) != bytes ||
                encoding.decode(expected) != decoded) {
                std::cerr << args[1] << " mismatch in case " << i << "\nExpected ";
                for (auto id : expected) {
                    std::cerr << id << ' ';
                }
                std::cerr << "\nActual ";
                for (auto id : actual) {
                    std::cerr << id << ' ';
                }
                std::cerr << '\n';
                return 1;
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
