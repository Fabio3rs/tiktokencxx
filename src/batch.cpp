#include <tiktokencxx/tiktokencxx.hpp>

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>

namespace tiktokencxx {
namespace {
// Below this amount of input per thread, starting it costs more than it saves.
constexpr std::size_t min_bytes = std::size_t{16} * 1024;
constexpr std::size_t max_grain = 64;

// Call work(i) for every i below count. The calling thread takes part, so a
// limit of one starts no threads.
template <typename Work>
void for_each_index(std::size_t count, std::size_t bytes, unsigned limit,
                    const Work &work) {
    if (limit == 0) {
        limit = std::max(1U, std::thread::hardware_concurrency());
    }
    const auto workers =
        std::min({std::size_t{limit}, count, (bytes / min_bytes) + 1});
    if (workers <= 1) {
        for (std::size_t i = 0; i < count; ++i) {
            work(i);
        }
        return;
    }

    // Small blocks balance uneven inputs without an atomic update per item.
    const auto grain =
        std::clamp(count / (workers * 16), std::size_t{1}, max_grain);
    std::atomic<std::size_t> next{0};
    std::atomic<bool> failed{false};
    std::mutex mutex;
    std::size_t error_index = count;
    std::exception_ptr error;
    const auto run = [&]() noexcept {
        while (!failed.load(std::memory_order_relaxed)) {
            const auto begin = next.fetch_add(grain, std::memory_order_relaxed);
            if (begin >= count) {
                return;
            }
            // Blocks are claimed in order and always finished up to their own
            // first error, so the lowest failing index is always found.
            const auto end = std::min(begin + grain, count);
            for (auto i = begin; i < end; ++i) {
                try {
                    work(i);
                } catch (...) {
                    const std::scoped_lock<std::mutex> lock(mutex);
                    if (i < error_index) {
                        error_index = i;
                        error = std::current_exception();
                    }
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
            }
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(workers - 1);
    try {
        while (threads.size() + 1 < workers) {
            threads.emplace_back(run);
        }
    } catch (const std::system_error &) {
        // Out of threads. Those already running and this one do all the work.
    }
    run();
    for (auto &thread : threads) {
        thread.join();
    }
    if (error) {
        std::rethrow_exception(error);
    }
}

std::size_t total_size(const auto &inputs) {
    std::size_t total = 0;
    for (const auto &input : inputs) {
        total += input.size();
    }
    return total;
}
} // namespace

std::vector<std::vector<Rank>>
Encoding::encode_ordinary_batch(std::span<const std::string_view> texts,
                                unsigned num_threads) const {
    std::vector<std::vector<Rank>> result(texts.size());
    for_each_index(
        texts.size(), total_size(texts), num_threads,
        [&](std::size_t i) { result[i] = encode_ordinary(texts[i]); });
    return result;
}

std::vector<std::vector<Rank>>
Encoding::encode_batch(std::span<const std::string_view> texts,
                       const SpecialTokens &policy,
                       unsigned num_threads) const {
    std::vector<std::vector<Rank>> result(texts.size());
    for_each_index(
        texts.size(), total_size(texts), num_threads,
        [&](std::size_t i) { result[i] = encode(texts[i], policy); });
    return result;
}

std::vector<std::string>
Encoding::decode_batch(std::span<const std::vector<Rank>> tokens,
                       DecodeErrors errors, unsigned num_threads) const {
    std::vector<std::string> result(tokens.size());
    for_each_index(
        tokens.size(), total_size(tokens) * sizeof(Rank), num_threads,
        [&](std::size_t i) { result[i] = decode(tokens[i], errors); });
    return result;
}
} // namespace tiktokencxx
