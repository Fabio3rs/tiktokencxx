#include <tiktokencxx/tiktokencxx.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <iterator>

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr
            << "Usage: tiktokencxx ENCODING VOCAB_FILE_OR_DIR < input.txt\n";
        return 2;
    }
    try {
        std::array<char *, 3> args{};
        std::copy_n(argv, args.size(), args.begin());
        const auto encoding = tiktokencxx::get_encoding(args[1], args[2]);
        const std::string text(std::istreambuf_iterator<char>(std::cin), {});
        const auto tokens = encoding.encode(text);
        for (auto token : tokens) {
            std::cout << token << ' ';
        }
        std::cout << '\n';
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
