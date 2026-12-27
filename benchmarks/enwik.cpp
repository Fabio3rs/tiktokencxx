#include <tiktokencxx/tiktokencxx.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
// perf stat/record --delay=-1 --control=fifo:<path>,<path>.ack
class PerfRegion {
    std::ofstream control;
    std::ifstream ack;

  public:
    explicit PerfRegion(const char *path) {
        if (path) {
            if (!std::filesystem::is_fifo(path) ||
                !std::filesystem::is_fifo(std::string(path) + ".ack")) {
                throw std::runtime_error(
                    "Expected perf control and acknowledgement FIFOs");
            }
            control.exceptions(std::ios::badbit | std::ios::failbit);
            ack.exceptions(std::ios::badbit | std::ios::failbit);
            control.open(path);
            ack.open(std::string(path) + ".ack");
        }
    }

    void send(const char *command) {
        if (control.is_open()) {
            control << command << '\n' << std::flush;
            std::string reply;
            // Some perf versions include a trailing NUL after the
            // acknowledgement.
            while (ack.peek() == 0) {
                ack.get();
            }
            std::getline(ack, reply);
            if (reply != "ack") {
                throw std::runtime_error("Unexpected perf acknowledgement");
            }
        }
    }
};
} // namespace

int main(int argc, char **argv) {
    if (argc != 5) {
        std::cerr << "Run via benchmarks/enwik.py\n";
        return 2;
    }
    try {
        PerfRegion perf(std::getenv("TIKTOKENCXX_PERF_FIFO"));
        std::array<char *, 5> args{};
        std::copy_n(argv, args.size(), args.begin());
        using Clock = std::chrono::steady_clock;
        const auto before_load = Clock::now();
        const auto enc = tiktokencxx::get_encoding(args[1], args[2]);
        const auto load_ms = std::chrono::duration<double, std::milli>(
            Clock::now() - before_load);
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
            reference.read(reinterpret_cast<char *>(header.data()),
                           sizeof(header));
            std::string text(header[0], '\0');
            input.read(text.data(), static_cast<std::streamsize>(text.size()));
            perf.send("enable");
            const auto start = Clock::now();
            const auto ids = enc.encode_ordinary(text);
            elapsed += Clock::now() - start;
            perf.send("disable");

            std::vector<tiktokencxx::Rank> expected(header[1]);
            reference.read(reinterpret_cast<char *>(expected.data()),
                           static_cast<std::streamsize>(
                               expected.size() * sizeof(tiktokencxx::Rank)));
            if (ids != expected) {
                const auto diff = std::ranges::mismatch(ids, expected);
                std::cerr << "Mismatch at byte block " << bytes << ", token "
                          << tokens + static_cast<std::size_t>(diff.in1 -
                                                               ids.begin())
                          << '\n';
                return 1;
            }
            tokens += ids.size();
            bytes += text.size();
            if (++count % 100 == 0) {
                std::cerr << args[1] << " verified " << bytes << " bytes in "
                          << std::chrono::duration<double>(elapsed).count()
                          << " s\n";
            }
        }
        if (!bytes || input.peek() != EOF) {
            throw std::runtime_error("Incomplete comparison");
        }
        const double seconds = std::chrono::duration<double>(elapsed).count();
        std::cout << args[1] << " C++: " << bytes << " bytes, " << count
                  << " documents, " << tokens << " matching tokens, " << seconds
                  << " s, " << static_cast<double>(bytes) / seconds / 1e6
                  << " MB/s, " << static_cast<double>(tokens) / seconds
                  << " tokens/s\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
