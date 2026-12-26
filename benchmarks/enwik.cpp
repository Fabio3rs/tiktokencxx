#include <tiktokencxx/tiktokencxx.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc != 5) {
        std::cerr << "Run via benchmarks/enwik.py\n";
        return 2;
    }
    try {
        std::array<char*, 5> args{};
        std::copy_n(argv, args.size(), args.begin());
        using Clock = std::chrono::steady_clock;
        const auto before_load = Clock::now();
        const auto enc = tiktokencxx::get_encoding(args[1], args[2]);
        const auto load_ms = std::chrono::duration<double, std::milli>(Clock::now() - before_load);
        std::cerr << args[1] << " load " << load_ms.count() << " ms\n";
        std::ifstream input(args[3], std::ios::binary);
        std::ifstream reference(args[4], std::ios::binary);
        input.exceptions(std::ios::failbit | std::ios::badbit);
        reference.exceptions(std::ios::failbit | std::ios::badbit);
        static_cast<void>(enc.encode_ordinary("warmup"));
        Clock::duration elapsed{};
        std::size_t bytes = 0, tokens = 0, count = 0;
        while (reference.peek() != EOF) {
            std::array<std::uint64_t, 2> header{};
            reference.read(reinterpret_cast<char*>(header.data()), sizeof(header));
            std::string text(header[0], '\0');
            input.read(text.data(), static_cast<std::streamsize>(text.size()));
            const auto start = Clock::now();
            const auto ids = enc.encode_ordinary(text);
            elapsed += Clock::now() - start;

            std::vector<tiktokencxx::Rank> expected(header[1]);
            reference.read(reinterpret_cast<char*>(expected.data()),
                           static_cast<std::streamsize>(expected.size() * sizeof(tiktokencxx::Rank)));
            if (ids != expected) {
                const auto diff = std::ranges::mismatch(ids, expected);
                std::cerr << "Mismatch at byte block " << bytes << ", token "
                          << tokens + static_cast<std::size_t>(diff.in1 - ids.begin()) << '\n';
                return 1;
            }
            tokens += ids.size();
            bytes += text.size();
            if (++count % 100 == 0) {
                std::cerr << args[1] << " verified " << bytes << " bytes in "
                          << std::chrono::duration<double>(elapsed).count() << " s\n";
            }
        }
        if (!bytes || input.peek() != EOF) {
            throw std::runtime_error("Incomplete comparison");
        }
        const double seconds = std::chrono::duration<double>(elapsed).count();
        std::cout << args[1] << " C++: " << bytes << " bytes, " << count << " documents, "
                  << tokens << " matching tokens, " << seconds << " s, "
                  << static_cast<double>(bytes) / seconds / 1e6 << " MB/s, "
                  << static_cast<double>(tokens) / seconds << " tokens/s\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
