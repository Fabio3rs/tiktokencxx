# tiktokencxx

[![CI](https://github.com/Fabio3rs/tiktokencxx/actions/workflows/ci.yml/badge.svg)](https://github.com/Fabio3rs/tiktokencxx/actions/workflows/ci.yml)

A C++20 byte pair encoding (BPE) library for the seven encodings in
[tiktoken 0.14.0](https://github.com/openai/tiktoken/tree/0.14.0).
It uses 8-bit PCRE2 for text segmentation and reads original or precomputed
vocabularies. Once the files are in place, tokenization runs offline without Python.

> [!IMPORTANT]
> I built this library with help from artificial intelligence for use in my
> own projects. Please review the code and test it with your application's
> inputs before using it in any setting.

## Quick start

You need a C++20 compiler, CMake 3.28 or newer, pkg-config, and the development
files for PCRE2 with Unicode support and OpenSSL Crypto. These examples use
Ninja and a POSIX shell. Run them from the repository root.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DTIKTOKENCXX_DOWNLOAD_VOCABS=ON
cmake --build build
printf 'hello world' | build/tiktokencxx cl100k_base build/data/encodings
```

The example prints `15339 1917`. For an offline build, replace the download
option with `-DTIKTOKENCXX_VOCAB_DIR=/absolute/path/to/encodings` and pass
that directory to the executable as well.

Load an encoding once and reuse it across calls.

### Using the C++ header

```cpp
#include <tiktokencxx/tiktokencxx.hpp>

int main() {
    const auto enc = tiktokencxx::get_encoding("cl100k_base", "build/data/encodings");
    const auto ids = enc.encode("hello world"); // 15339, 1917
    const auto special = enc.encode("<|endoftext|>", {.allow_all = true}); // 100257
    return enc.decode(ids) == "hello world" && special.size() == 1 ? 0 : 1;
}
```

### Using the C++20 module

Build with `-DTIKTOKENCXX_BUILD_MODULE=ON` and link
[`tiktokencxx::tiktokencxx_module`](#install-and-link). This example prints
the token IDs and checks that they decode to the original text.

```cpp
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <vector>

import tiktokencxx;

int main() {
    const auto enc = tiktokencxx::get_encoding("cl100k_base", "build/data/encodings");
    const auto ids = enc.encode_ordinary("hello world");
    for (const auto id : ids) {
        std::cout << id << ' ';
    }
    std::cout << '\n';
    return enc.decode(ids) == "hello world" ? 0 : 1;
}
```

## Choose a vocabulary

| Encoding names | Original vocabulary |
|---|---|
| `gpt2`, `r50k_base` | `r50k_base.tiktoken` |
| `p50k_base`, `p50k_edit` | `p50k_base.tiktoken` |
| `cl100k_base` | `cl100k_base.tiktoken` |
| `o200k_base`, `o200k_harmony` | `o200k_base.tiktoken` |

Encodings can share ordinary tokens while assigning different special tokens.
The second argument to `get_encoding` controls where the library looks.

- **File** — Pass the exact `.tiktoken` or `.tiktokenbin` path to select a format.
- **Directory** — The loader prefers the binary, then the original, then the
  Python cache entry named after the SHA-1 digest of the download URL.
- **Omitted or `{}`** — The loader checks the Python cache first, then
  `share/tiktokencxx/encodings` under the configured install prefix, preferring
  the binary there. It checks the SHA-256 digest before reading ranks.

The first defined variable among `TIKTOKEN_CACHE_DIR` and `DATA_GYM_CACHE_DIR`
selects the Python cache. An empty value disables it. If neither is set, the
default is `data-gym-cache` in the system temporary directory.

### Download or pack selected vocabularies

The standalone utility uses the Python 3 standard library. It accepts all seven
encoding names, deduplicates shared files, and writes to `build/data/encodings`
relative to the current directory. Use `-o` or `--output` to change the destination.

```sh
python3 tools/download_vocabularies.py cl100k_base o200k_base
python3 tools/download_vocabularies.py --all --pack
python3 tools/download_vocabularies.py --verify --pack
python3 tools/download_vocabularies.py --offline gpt2 --pack -o build/local
```

- `--pack` writes binaries alongside the originals.
- `--verify` checks the destination without writing files or accessing the
  network. It checks all originals by default. Add `--pack` to check binaries too.
- `--offline` uses only the destination and the Python cache. It fails if it
  cannot find a valid original.

CMake and the script share `tools/vocabularies.json`. Both check the destination
and the read-only Python cache before downloading. They skip invalid cache
entries and verify a replacement's SHA-256 digest before overwriting a corrupt
original. Packed files have separate digests.

## Install and link

Both vocabulary options below default to `OFF` and work independently.
`TIKTOKENCXX_DOWNLOAD_VOCABS` fetches all four originals at configure time
using CMake alone. `TIKTOKENCXX_PRECOMPUTE_VOCABULARIES` uses Python 3 at
build time to pack the originals present at configuration into `<build>/packed`.

This example installs the static library, C++20 module, and both vocabulary
formats in a local SDK. Use a compiler and generator with C++20 module support,
such as GCC 14 and Ninja.

```sh
cmake -S . -B build/sdk -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local/sdk" \
  -DTIKTOKENCXX_BUILD_MODULE=ON \
  -DTIKTOKENCXX_DOWNLOAD_VOCABS=ON \
  -DTIKTOKENCXX_PRECOMPUTE_VOCABULARIES=ON
cmake --build build/sdk
cmake --install build/sdk
```

The installer copies available originals and CMake-generated binaries to
`share/tiktokencxx/encodings` and the Python utilities and catalog to
`share/tiktokencxx/tools`. If you change the prefix at install time with
`cmake --install ... --prefix`, pass the relocated vocabulary directory
explicitly. The runtime fallback path is fixed at configure time.

Configure your application with `-DCMAKE_PREFIX_PATH="$HOME/.local/sdk"`.
The package uses CMake's `SameMinorVersion` policy. When upgrading from 0.1.x,
change the version in `find_package` from `0.1` to `0.2`.

For `#include <tiktokencxx/tiktokencxx.hpp>`, link the static library.

```cmake
find_package(tiktokencxx 0.2 CONFIG REQUIRED)
target_link_libraries(app PRIVATE tiktokencxx::tiktokencxx)
```

For `import tiktokencxx;`, request the module component in CMake 3.28 or newer.

```cmake
find_package(tiktokencxx 0.2 CONFIG REQUIRED COMPONENTS module)
target_link_libraries(app PRIVATE tiktokencxx::tiktokencxx_module)
```

Both targets also work with `add_subdirectory` when enabled. The installer
includes the module source even when the module target is disabled.

```sh
pkg-config --static --cflags --libs tiktokencxx
pkg-config --variable=cxx_module_tiktokencxx tiktokencxx
```

## Text, bytes, and special tokens

| Method | Behavior |
|---|---|
| `encode(text)` | Requires valid UTF-8. Rejects known special markers by default. |
| `encode_ordinary(text)` | Requires valid UTF-8. Treats every marker as ordinary text. |
| `encode_ordinary_batch(texts, num_threads)` | Runs `encode_ordinary` on independent texts in parallel. |
| `encode_batch(texts, policy, num_threads)` | Runs `encode` on independent texts in parallel with one policy. |
| `encode_single_piece(bytes)` | Runs BPE on one pre-segmented byte sequence. |
| `decode_bytes(ids)` | Concatenates the exact token bytes. |
| `decode(ids)` | Replaces invalid UTF-8 with U+FFFD. Pass `tiktokencxx::DecodeErrors::strict` to throw `std::invalid_argument` instead. |
| `decode_batch(ids, errors, num_threads)` | Runs `decode` on independent ID sequences in parallel. |

Both decoders throw `std::out_of_range` for unknown IDs. For a custom
`Encoding(Ranks)`, supply your own segmentation and use `encode_single_piece`
and the two decoders.

Use `{.allowed = {"<|endoftext|>"}}` to allow specific markers. An explicit
`SpecialTokens::disallowed` set replaces the default rejection policy and
takes precedence over permissions. For arbitrary user input, use `encode_ordinary`
when markers should remain literal text.

### Encode in parallel

An `Encoding` can be shared. Its const methods may run concurrently on the
same instance. The batch methods distribute independent inputs across threads
and return results in input order.

```cpp
const std::vector<std::string> documents{"hello world", "goodbye world"};
const std::vector<std::string_view> texts(documents.begin(), documents.end());
const auto batch = enc.encode_ordinary_batch(texts);    // Every hardware thread
const auto limited = enc.encode_ordinary_batch(texts, 4); // At most four threads
const auto decoded = enc.decode_batch(batch);
```

`num_threads` is an upper limit that includes the calling thread. Zero, the
default, selects the hardware concurrency. Each thread needs about 16 KiB of
input, so small batches use fewer threads. Threads start and end within each
call. If inputs fail, the batch throws the exception of the first one in input
order and returns no results. A single text always runs on one thread.

### Register custom markers

Save this example as `chat.json`. Choose IDs that your model understands.
Registering an ID locally leaves the BPE merges unchanged and cannot teach
the model what a marker means.

```json
{"encoding": "cl100k_base", "special_tokens": {"<|user|>": 100264}}
```

```sh
python3 tools/pack_special.py chat.json chat.tkspecial
```

Ship `chat.tkspecial` with your application. The third argument registers its
markers only on the returned instance. Use `{}` for default vocabulary lookup
or specify a file or directory.

```cpp
const auto chat = tiktokencxx::get_encoding("cl100k_base", {}, "chat.tkspecial");
const auto ids = chat.encode("<|user|>", {.allowed = {"<|user|>"}}); // 100264
const auto marker = chat.decode(ids); // "<|user|>"
const auto text = chat.encode_ordinary("<|user|>"); // 27, 91, 882, 91, 29
```

Version 1 accepts `<|name|>` markers with a nonempty UTF-8 name containing
none of `<`, `>`, or `|`. IDs must be unique unsigned 32-bit integers. The loader
checks the encoding and rejects conflicts with existing marker names or IDs.
The default special-token policy applies to new markers too.

## Tests and performance

```sh
ctest --test-dir build --output-on-failure
```

GoogleTest enables additional unit tests. To compare every rank, encoded ID
sequence, and decoding result against Python, configure with all four originals,
`tiktoken==0.14.0` and `-DTIKTOKENCXX_TEST_PYTHON=ON`, then rebuild and run
CTest. The GPT-2 conversion check also needs the Python cache entries for
`vocab.bpe` and `encoder.json` in the vocabulary directory. Unicode version
differences between engines can affect segmentation.

### Continuous integration

GitHub Actions runs three Linux Release builds on pushes, pull requests and
manual runs. GCC 14 with CMake 3.28.3 and Clang 23.1.2 with CMake 4.5.1 test
the C++20 module and header. A third build uses GCC 14 and CMake 4.5.1 with
modules and all four optimizations below disabled. Each job checks the installed
CMake package, static pkg-config linking and both vocabulary formats. The
Clang job also checks formatting. CI builds the benchmark tools without
running timed benchmarks.

To reproduce the seven-encoding comparison, run the following in a Python 3.11
virtual environment with GoogleTest and the build dependencies installed.
The preparation steps may download data. The comparison runs offline and
reports the rank and case counts for each encoding.

```sh
python -m pip install --only-binary=:all: cmake==4.5.1 tiktoken==0.14.0
export TIKTOKEN_CACHE_DIR="$PWD/build/vocab"
python -c 'import tiktoken; tiktoken.get_encoding("gpt2")'
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPython3_EXECUTABLE="$(command -v python)" \
  -DTIKTOKENCXX_VOCAB_DIR="$TIKTOKEN_CACHE_DIR" \
  -DTIKTOKENCXX_DOWNLOAD_VOCABS=ON -DTIKTOKENCXX_PRECOMPUTE_VOCABULARIES=ON \
  -DTIKTOKENCXX_TEST_PYTHON=ON -DTIKTOKENCXX_BUILD_MODULE=ON
cmake --build build/ci
TIKTOKENCXX_REQUIRE_GPT2=1 ctest --test-dir build/ci -V --no-tests=error
```

With `TIKTOKENCXX_REQUIRE_GPT2=1`, missing GPT-2 cache entries fail the
comparison. Local runs without this setting skip GPT-2 when its files are
unavailable.

### Performance options

| CMake option (default `ON`) | Effect |
|---|---|
| `TIKTOKENCXX_ASCII` | Scan unambiguous ASCII pieces directly. |
| `TIKTOKENCXX_PCRE2_JIT` | Use PCRE2 JIT when available. |
| `TIKTOKENCXX_SSE2` | Filter vocabulary candidates on SSE2 targets. ARM and other targets without SSE2 use scalar lookup automatically. |
| `TIKTOKENCXX_PIECE_CACHE` | Reuse short BPE results within a large ordinary text segment, independently of SSE2. |

See the [tokenization and validation guide](docs/tokenization.md) for the
algorithm, binary layouts, and optimization proposals. The
[benchmark report](benchmarks/README.md) explains how to reproduce the
enwik9 comparison, measure [thread scaling](benchmarks/README.md#batch-thread-scaling)
and interpret the measurements.

## License

The library uses the [MIT License](LICENSE). Review the
[third-party notices](THIRD_PARTY_NOTICES.md) before redistributing vocabulary files.
