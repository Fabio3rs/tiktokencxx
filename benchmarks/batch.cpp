// Measure how batch encoding and decoding scale with the thread count.
#include <tiktokencxx/tiktokencxx.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace {
constexpr std::size_t rounds = 5;

// Extend each document to the next line ending, as in enwik.py.
std::vector<std::string_view> split(std::string_view text, std::size_t size) {
    std::vector<std::string_view> documents;
    while (!text.empty()) {
        const auto end = text.find('\n', std::min(size, text.size()) - 1);
        documents.push_back(
            text.substr(0, end == std::string_view::npos ? end : end + 1));
        text.remove_prefix(documents.back().size());
    }
    return documents;
}

// Median MB/s. Checking and freeing the results fall outside the interval.
template <typename Run, typename Expected>
double measure(std::size_t bytes, const Expected &expected, const Run &run) {
    using Clock = std::chrono::steady_clock;
    std::array<double, rounds> speeds{};
    for (auto &speed : speeds) {
        const auto start = Clock::now();
        const auto result = run();
        const std::chrono::duration<double> elapsed = Clock::now() - start;
        if (!std::ranges::equal(result, expected)) {
            throw std::runtime_error("Batch and serial results differ");
        }
        speed = static_cast<double>(bytes) / elapsed.count() / 1e6;
    }
    std::ranges::sort(speeds);
    return speeds[rounds / 2];
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 5) {
        std::cerr << "Usage: tiktokencxx_batch_bench ENCODING VOCABULARY TEXT "
                     "DOCUMENT_BYTES\n";
        return 2;
    }
    try {
        std::array<char *, 5> args{};
        std::copy_n(argv, args.size(), args.begin());
        const auto enc = tiktokencxx::get_encoding(args[1], args[2]);
        std::ifstream input(args[3], std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(input), {}};
        const auto size = std::stoul(args[4]);
        if (text.empty() || size == 0) {
            throw std::runtime_error("Expected text and a document size");
        }
        const auto documents = split(text, size);
        std::vector<std::vector<tiktokencxx::Rank>> ids;
        ids.reserve(documents.size());
        for (const auto document : documents) {
            ids.push_back(enc.encode_ordinary(document));
        }
        std::cout << args[1] << ", " << text.size() << " bytes, "
                  << documents.size() << " documents\n"
                  << "threads encode_MB/s decode_MB/s\n";
        const auto hardware = std::max(1U, std::thread::hardware_concurrency());
        for (unsigned threads = 1;; threads = std::min(threads * 2, hardware)) {
            const auto encode = measure(text.size(), ids, [&] {
                return enc.encode_ordinary_batch(documents, threads);
            });
            const auto decode = measure(text.size(), documents, [&] {
                return enc.decode_batch(ids, tiktokencxx::DecodeErrors::replace,
                                        threads);
            });
            std::cout << threads << ' ' << encode << ' ' << decode << '\n'
                      << std::flush;
            if (threads == hardware) {
                break;
            }
        }
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
