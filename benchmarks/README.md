# Ordinary encoding benchmarks

This report compares `encode_ordinary` in tiktokencxx and the Python API of
tiktoken 0.14.0 on [enwik9](https://mattmahoney.net/dc/textdata.html), a
1,000,000,000-byte Wikipedia XML corpus. The [upstream benchmark](https://github.com/openai/tiktoken/blob/main/scripts/benchmark.py)
uses `encode_ordinary_batch` and leaves its 1 GB corpus unnamed.

The measurements follow the development history. Each baseline belongs to
its own experiment. The [direct comparison](#comparison-with-python-tiktoken)
uses revision `1810928`. The [last validation](#compact-cache-integration)
covers the integrated compact cache on a smaller sample. Historical prototypes
and their readers may be unavailable in the installed SDK.

## Reproduce the comparison

Run from the repository root with Python 3.11, tiktoken 0.14.0, the unpacked
corpus at `.work/benchmarks/enwik9` and vocabularies in `build/vocab`.
To prepare the originals, run `python3 tools/download_vocabularies.py --all -o build/vocab`.

```sh
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DTIKTOKENCXX_BUILD_BENCHMARK=ON
cmake --build build/bench --target tiktokencxx_bench
python3.11 benchmarks/enwik.py build/bench/tiktokencxx_bench \
  .work/benchmarks/enwik9 build/vocab
```

The runner processes `gpt2`, `cl100k_base` and `o200k_base` in sequence by
default. Append encoding names to select a subset. You can substitute another
UTF-8 file. Use `--temp DIR` for temporary IDs (about 1 GB per enwik9 process).

C++ accepts original files or Python cache entries and uses `r50k_base` for
GPT-2. Python needs GPT-2's own files and may download missing entries.
The runner defaults `TIKTOKEN_CACHE_DIR` to the vocabulary directory.

### Measurement protocol

- Each document contains 1,000,000 bytes extended to the next line ending
  when necessary. The last can be shorter. All bytes are included. Resetting
  BPE at document boundaries can change the total relative to one large call.
- A monotonic clock measures encoding and allocation of the result list or
  vector. Loading, warm-up, I/O, initial Python text decoding, verification
  and disposal of results fall outside the interval.
- Python writes document lengths and IDs to a temporary file. C++ reads the
  same byte ranges and checks every ID in order, stopping at the first mismatch.
- Throughput uses decimal MB/s. For repeatable results, pin each single-threaded
  process to a CPU, minimize competing work and compare medians.

## Initial full run

Hardware and software included a Ryzen 9 5900X, Clang 23.1.2 Release
(`-O3 -DNDEBUG`), PCRE2 10.42 without JIT, Python 3.11 and tiktoken 0.14.0.
The corpus MD5 was `e206c3450ac99950df65bf70ef61a12d`. Each implementation
processed 1,000 documents once. The three pairs ran concurrently on logical
CPUs 3, 7 and 10 respectively, on separate physical cores with shared resources.
Each pair ran Python first and C++ second. All 856,324,017 IDs matched.

| Encoding | IDs compared | Python (s) | C++ (s) | Python (MB/s) | C++ (MB/s) | C++ time / Python time |
|---|---:|---:|---:|---:|---:|---:|
| gpt2 | 312,043,859 | 64.804 | 186.562 | 15.431 | 5.360 | 2.88× |
| cl100k_base | 273,662,700 | 69.393 | 318.628 | 14.411 | 3.138 | 4.59× |
| o200k_base | 270,617,458 | 48.850 | 369.323 | 20.471 | 2.708 | 7.56× |

### Long pieces

At zero-based offset 900,894,265, enwik9 contains 51,648 consecutive ASCII
spaces. Processing the entire last 100 documents took C++ 142.458 s for CL100K
and 153.439 s for O200K. A separate core ran a spaces-only test during the
end of this run.

| Spaces | CL100K C++ (s) | O200K C++ (s) |
|---:|---:|---:|
| 4,096 | 0.781 | 0.816 |
| 8,192 | 3.076 | 3.261 |
| 16,384 | 12.276 | 13.108 |

Doubling input length roughly quadrupled time, consistent with quadratic
pair selection. This case motivated a priority queue with leftmost tie breaking.

## First optimizations

Both compilers used the same flags, CPUs and documents in separate rounds.
Each cell represents one pass with original files. All IDs matched, including
a separate GCC 14 run with packed vocabularies. Small differences may reflect noise.

| Encoding | Initial Clang 23 | Optimized Clang 23 | Optimized GCC 14.2 | Clang speedup |
|---|---:|---:|---:|---:|
| gpt2 | 5.36 MB/s | 64.93 MB/s | 64.27 MB/s | 12.11× |
| cl100k_base | 3.14 MB/s | 63.16 MB/s | 61.09 MB/s | 20.12× |
| o200k_base | 2.71 MB/s | 55.40 MB/s | 56.34 MB/s | 20.46× |

For 16,384 spaces, CL100K and O200K went from 12.28 and 13.11 seconds on the
initial Clang build to 3.05 and 2.76 milliseconds on optimized GCC 14.

### First ten documents

Each row adds a change. Clang 23 processed 10,001,120 bytes before decoder
data compaction. Throughput is in MB/s. The AVX2 experiment ended here.

| Variant | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Optimized BPE, interpreted PCRE2 | 27.76 | 24.82 | 15.01 |
| PCRE2 JIT | 43.99 | 41.33 | 38.31 |
| Scalar ASCII scanner | 58.03 | 52.07 | 47.77 |
| AVX2 letter masks | 57.01 | 49.17 | 45.48 |

### Encoding load time

Median of seven separate processes calling `get_encoding` on CPU 3 with GCC
14.2 and a warm file cache. Includes SHA-256, indexing and pattern compilation.

| Encoding | Original | Binary |
|---|---:|---:|
| gpt2 | 6.82 ms | 4.48 ms |
| cl100k_base | 13.26 ms | 9.13 ms |
| o200k_base | 25.90 ms | 15.24 ms |

## CPU profiling and profile-guided optimization

The script `benchmarks/profile.sh` requires matching versions of Clang,
llvm-profdata and llvm-cov, plus CMake, Ninja and Python with tiktoken 0.14.0.
Linux perf is optional. Put Python cache entries and originals in `build/vocab`.

```sh
PERF_BIN=/usr/lib/linux-tools/6.14.0-37-generic/perf \
  CPU=3 PYTHON=python3.11 bash benchmarks/profile.sh
```

Set `CPU` to an available logical CPU or omit it to skip affinity. Set
`USE_PERF=0` to skip hardware counters. Select tools with `CXX`, `LLVM_PROFDATA`
and `LLVM_COV`. Results go to `OUT` (default `build/profiling`) and inputs to
`DATA` (default `$OUT/data`). Allow about 600 MB. Use `REUSE_DATA=1` only with
matching references. Inspect `.stat` and `.cache` for counters, `.report` for
cycle samples, `.cov` for execution counts, `timing.log` for timings and
`<encoding>.perf.log` for perf errors.

### Method

The generator `benchmarks/profile_data.py` preserves zero-based document indices.
Training uses 20 documents with index modulo 50 equal to 1 (20,004,503 bytes).
Testing uses 100 indices divisible by 10 (100,020,764 bytes), including
document 900 with the long space run. The sets are disjoint. Every run checks
all IDs.

LLVM counts executions. Only training profiles for the three encodings feed
PGO. The static linker omits the decoder translation unit in this benchmark,
so the PGO build allows a missing-profile warning for it. Timed executables
run without instrumentation. Acknowledged FIFO commands enable perf events
only around `encode_ordinary`, including a small synchronization cost.

### Ryzen 9 5900X results

Clang 23.1.2 Release on CPU 3 used PCRE2 JIT and the ASCII scanner. NativeLab
collected user-space counters with perf 6.14.11. Separate cache passes avoided
multiplexing. Generic cache events cannot identify a particular cache level.

| Encoding | Cycles/byte | Instructions/cycle | Branch miss rate | Cache misses / references |
|---|---:|---:|---:|---:|
| gpt2 | 68.2 | 2.50 | 2.37% | 18.21% |
| cl100k_base | 69.5 | 2.42 | 2.51% | 20.29% |
| o200k_base | 80.6 | 2.33 | 2.25% | 19.03% |

Sampling `cycles:u` at 3,997 Hz produced 5,990–7,165 samples per encoding
without reported losses. Exclusive symbol shares group `Index::lookup`,
`std::_Hash_bytes` and `memcmp` together. Other callers may use those symbols,
and inlining affects attribution.

| Encoding | Short BPE | Lookup, hashing and comparison | ASCII scanner | PCRE2 and JIT code |
|---|---:|---:|---:|---:|
| gpt2 | 22.9% | 36.8% | 6.9% | 27.2% |
| cl100k_base | 25.5% | 37.2% | 5.6% | 26.6% |
| o200k_base | 23.9% | 36.9% | 5.3% | 28.5% |

For CL100K, LLVM counted 23,302,925 pieces including warm-up. Whole tokens
accounted for 20,411,924, short BPE for 2,890,946 and the priority queue for
55. Neighbor updates took 19,159,945 lookups and final output another 7,029,387.

### Release, PGO and short keys

Five alternating single-threaded rounds on the test sample checked 85,944,029
IDs per round for each variant. Values are median MB/s.

| Encoding | Release | PGO | Short-key prototype without PGO |
|---|---:|---:|---:|
| gpt2 | 66.80 | 71.91 | 79.10 |
| cl100k_base | 64.15 | 68.78 | 81.15 |
| o200k_base | 59.89 | 62.74 | 71.90 |

The script reproduces Release and PGO. A separate prototype stored length
and up to eight key bytes inline. It used all three bytes for three-byte keys,
the first and last four bytes for lengths four through eight, and full comparisons
for longer keys. CL100K instructions fell from 16.80 to 14.56 billion.
All seven encodings passed with both file formats.

## Second optimization round

Cumulative changes from `1b888cf` on the 100,020,764-byte sample, Clang 23.1.2
Release without PGO, CPU 3. Median MB/s over three runs. The scanner series
remeasured the preceding version as its control.

| Stage | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Baseline | 63.71 | 63.51 | 58.97 |
| Inline 3–8 byte keys | 73.03 | 75.88 | 68.26 |
| Reuse short merge ranks | 77.20 | 78.90 | 71.77 |
| Control before scanner extension | 78.23 | 78.77 | 71.18 |
| ASCII punctuation, spaces and line breaks | 110.37 | 105.52 | 99.63 |

The test in `tests/ascii.cpp` combines four elements from 18 choices
including empty input, NUL, whitespace, punctuation and Unicode. It compares
each accepted prefix boundary against PCRE2 across all three families.
Short BPE carries merged ranks forward and stops at two parts because the
whole-piece lookup already failed.

### LLVM and perf

NativeLab repeated the same training and test split, checking all 85,944,029
IDs per round. Five-round median MB/s follows.

| Encoding | Release | PGO | Release cycles/byte before → after |
|---|---:|---:|---:|
| gpt2 | 109.10 | 120.79 | 68.2 → 40.3 |
| cl100k_base | 102.68 | 116.12 | 69.5 → 42.4 |
| o200k_base | 97.67 | 109.02 | 80.6 → 44.9 |

CL100K calls to PCRE2 fell from 9.04 million to about 1.75 million. Cache
misses fell from 29.68 to 20.13 million, while the miss rate rose as total
references fell. Hash slot selection accounted for 36.8% of cycle samples.

### Persisted index experiment

A deterministic hash allowed a prototype to store one 32-bit slot per rank.
Load times use Clang 23 on CPU 3, alternating 15 warm-cache processes per format.

| Encoding | TKCXBIN1 | Stored slots | File size increase |
|---|---:|---:|---:|
| gpt2 | 4.82 ms | 4.43 ms | 25.6% |
| cl100k_base | 8.96 ms | 8.00 ms | 30.7% |
| o200k_base | 16.05 ms | 14.09 ms | 32.5% |

Savings below 2 ms per load left little incentive to enlarge files or break
compatibility. TKCXBIN1 still builds the index in memory.

### Full corpus check

One pass per variant, three concurrent encodings on CPUs 3, 7 and 10,
including a fresh baseline. All 856,324,017 IDs matched for each variant,
including the persisted index and TKCXBIN1. The table uses originals and MB/s.

| Encoding | Previous Clang 23 | New Clang 23 | New GCC 14.2 | Clang 23 with PGO |
|---|---:|---:|---:|---:|
| gpt2 | 63.10 | 103.70 | 103.88 | 115.70 |
| cl100k_base | 60.88 | 100.64 | 101.08 | 109.24 |
| o200k_base | 55.75 | 95.16 | 98.39 | 101.70 |

The full corpus includes the 20 MB PGO training set. Use the five-round
disjoint comparison to estimate performance on unseen data. PGO is optional.

## Separate tables for three- and four-byte keys

Of 33,470,631 CL100K hash lookups on the sample, 20,171,676 used three or
four bytes. Each length now has its own table with four bytes each for key
and rank. The key combines the first and last byte pairs. Both `abc` and
`abbc` produce `ab` and `bc`, so separate tables distinguish lengths without
storing them. TKCXBIN1 stays unchanged.

The loader counts lengths from offsets. Power-of-two capacities limit occupancy
to one third for short tables and two thirds for the general table. Mixing folds
high key bits in before multiplication. Clang and GCC inline `lookup` and
`position`, complicating comparisons by symbol with `e08a540`.

### Memory and collisions

The x86-64 totals exclude vocabulary bytes, offsets and direct tables.
Instrumentation counted probes beyond the first, including misses. Maxima
refer to individual lookups on this sample.

| Encoding | MiB before → after | Extra probes before → after | Maximum before → after |
|---|---:|---:|---:|
| gpt2 | 2 → 1.375 | 16,380,576 → 14,760,637 | 32 → 54 |
| cl100k_base | 4 → 3 | 13,044,021 → 11,655,838 | 34 → 43 |
| o200k_base | 8 → 5.5 | 15,178,915 → 14,308,812 | 81 → 59 |

CL100K extra probes fell from 4,655,094 to 1,572,415 for short keys. Other
probes rose from 8,388,927 to 10,083,423 in the smaller general table.
The total fell 10.6%.

### Throughput and counters

Five-round median MB/s on CPU 3, Clang 23 Release. NativeLab ran the profiling
script with the previous executable in rotation and disjoint training data.

| Encoding | Previous | New | Gain without PGO | New with PGO |
|---|---:|---:|---:|---:|
| gpt2 | 109.78 | 119.39 | 8.8% | 125.62 |
| cl100k_base | 105.29 | 112.97 | 7.3% | 119.16 |
| o200k_base | 97.10 | 108.80 | 12.0% | 114.53 |

The following `perf stat` counts are in millions for encoding without PGO,
using the previous collection and a fresh one on the same host.

| Encoding | Cycles before → after | Instructions before → after | Cache misses before → after |
|---|---:|---:|---:|
| gpt2 | 4,027 → 3,705 | 9,707 → 8,667 | 18.18 → 19.22 |
| cl100k_base | 4,240 → 4,022 | 10,233 → 9,204 | 20.13 → 23.24 |
| o200k_base | 4,493 → 4,195 | 10,588 → 9,567 | 25.77 → 29.74 |

Cache misses rose for all three encodings. CL100K attributed 43.2% of cycle
samples to `Index::small` and 22.5% to `append_piece`, both including inlined
lookups. With `perf report --sort srcline`, probe loop conditions accounted
for 11.26% on short keys, 10.18% on five to eight bytes and 2.94% on longer
keys. Their combined 24.38% was close to the previous 23.81%. These shares
cannot establish absolute lookup time.

### Full run and GCC inlining

All six variants checked all 856,324,017 IDs in one full pass each, including
the PGO training documents. CPUs 3, 7 and 10 ran the previous builds again.
Values are MB/s.

| Encoding | Clang 23 before → after | GCC 14.2 before → after | Clang 23 with PGO | GCC 14.2 with TKCXBIN1 |
|---|---:|---:|---:|---:|
| gpt2 | 106.05 → 115.55 | 108.28 → 110.00 | 121.54 | 109.40 |
| cl100k_base | 101.78 → 108.93 | 104.64 → 103.61 | 114.62 | 103.00 |
| o200k_base | 96.89 → 103.74 | 100.98 → 99.98 | 109.32 | 101.17 |

GCC 14.2 changed by −1.0% to +1.6%. Three-round sample medians on CPU 3
stayed within 1% of the previous build. The following GCC experiment varied
`[[gnu::always_inline]]`, also in MB/s.

| Encoding | Previous | New | No forced inlining | Force lookup only |
|---|---:|---:|---:|---:|
| gpt2 | 113.49 | 113.68 | 110.98 | 114.68 |
| cl100k_base | 108.29 | 109.08 | 105.37 | 111.27 |
| o200k_base | 105.99 | 106.62 | 103.11 | 107.03 |

Forcing only `lookup` improved the sample by 0.4–2.0%. Both compilers kept
the same configuration pending evidence from other inputs.

## Short-piece BPE

Revision `1810928`, Clang 23 without PGO, 100,020,764 bytes. After a whole-piece
miss, `Index::small` initializes byte pairs for pieces up to 64 bytes, selects
the leftmost minimum rank, merges, shifts the tail and updates only neighbors.
At two parts the whole-piece miss already rules out a final merge.

### Cycle attribution

Set `OUT` to the profiling output directory. Grouping by symbol and source
line separates lookups inlined into `small` from those in `append_piece`.

```bash
"${PERF_BIN:-perf}" report --stdio --no-children --sort symbol,srcline \
    -F overhead,period,symbol,srcline -i "$OUT/cl100k_base.data"
```

Each percentage uses all encoding cycle samples as its denominator. Rows
below the total break down `small`. External functions such as `memcmp` have
their own symbols. Instructions can map to nearby lines.

| Group in src/bpe.cpp | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| **Index::small total** | **43.84%** | **43.16%** | **39.84%** |
| Inlined lookups (130–208) | 19.19% | 19.24% | 18.54% |
| Initialization (211–223) | 2.40% | 2.06% | 1.67% |
| Selection and termination (226–235) | 6.22% | 6.14% | 5.15% |
| Merge and shift (236–240) | 4.09% | 4.30% | 4.25% |
| Neighbor updates (243–246) | 2.89% | 2.40% | 2.60% |
| ID output (248–253) | 1.11% | 1.04% | 0.79% |
| Other lines, standard library and unknown locations | 7.94% | 7.98% | 6.84% |

### CL100K work distribution

A separate run counted 2,890,946 calls, 13,160,349 merges, 56,195,773 rank
comparisons and 37,116,530 `Part` assignments including the sentinel.
Of 17,186,665 neighbor lookups, 12,502,806 used three or four bytes and
10,933,475 found a rank. Initial direct pair lookups are excluded.

| Input bytes | Calls | Merges | Comparisons | Shifts | Neighbor lookups |
|---|---:|---:|---:|---:|---:|
| 2–4 | 24.3% | 7.4% | 2.4% | 3.7% | 2.4% |
| 5–8 | 46.2% | 41.7% | 30.2% | 33.0% | 39.0% |
| 9–12 | 25.1% | 40.6% | 48.0% | 46.4% | 45.8% |
| 13–16 | 3.8% | 8.7% | 14.7% | 12.9% | 10.6% |
| 17–64 | 0.6% | 1.7% | 4.8% | 4.0% | 2.3% |

Pieces of 6–12 bytes account for 79.6% of neighbor lookups in CL100K, 79.8%
in GPT-2 and 80.0% in O200K. Three exploratory rounds gave mixed results for
`memmove` and about 1–2% median gains for a three-byte specialization.

### Per-document cache prototype

After a whole-piece miss, a direct-mapped table of 4,096 × 40 bytes (160 KiB)
stored 4–16 input bytes, up to four IDs and both lengths. Hashing selected a
slot. Length and bytes confirmed equality. Collisions could replace entries.
Each `append_ordinary` call of at least 16 KiB started with an empty cache.

Five alternating rounds on CPU 3 produced median MB/s. Separately collected
hit rates include all `small` calls, even ineligible sizes. Every ID matched.

| Encoding | Baseline | Prototype | Gain | Hit rate | Merges avoided |
|---|---:|---:|---:|---:|---:|
| gpt2 | 113.25 | 122.99 | 8.6% | 40.95% | 48.89% |
| cl100k_base | 105.40 | 112.63 | 6.9% | 43.74% | 44.37% |
| o200k_base | 93.15 | 102.31 | 9.8% | 44.05% | 44.55% |

In CL100K, 1,264,427 hits avoided 5,839,433 merges. A separate perf run saw
instructions fall from 9.20 to 8.21 billion and cycles from 4.25 to 4.05 billion.
The prototype raised questions about allocation and per-thread memory for
low-repetition inputs, code, multilingual text and concurrent calls.

## ID-based short BPE

A prototype kept whole-piece and direct byte-pair lookups, then indexed
`(left ID, right ID) → merged ID`. Each part shrank from 16 to 8 bytes,
holding the current ID and next merge rank as two 32-bit integers. Custom
vocabularies and pieces above 64 bytes kept their original paths.

### Reachable splits

Both `a + bc` and `ab + c` might spell `abc`. To find the reachable split,
start from bytes and stop at two parts, bypassing the whole-token shortcut.
Any interval that reaches these two parts in a longer input cannot have
merged across either boundary earlier because BPE never splits parts.
External merges interleave without changing internal rank order or leftmost
ties. This argument applies to byte-initialized BPE. An API accepting arbitrary
IDs may need additional splits.

The utility writes the left length in one byte per rank, using zero for gaps
and lengths outside 3–64 bytes. Files depend on the exact vocabulary.

```bash
python3 benchmarks/merge_pairs.py build/vocab/*.tiktoken --output build/merge
```

| Vocabulary | Valid splits | Reachable | .splits file | Table in RAM |
|---|---:|---:|---:|---:|
| r50k_base | 106,376 | 48,081 | 50,256 B | 1 MiB |
| p50k_base | 106,675 | 48,104 | 50,281 B | 1 MiB |
| cl100k_base | 227,529 | 96,049 | 100,256 B | 2 MiB |
| o200k_base | 439,763 | 195,004 | 199,998 B | 4 MiB |

Two lookups per split recover parent IDs at load time. Linear probing uses
a power-of-two capacity at least twice the rank slot count. Three IDs fit in
54 bits of a 64-bit entry. Zero marks an empty slot. Lookups check the full
key. This table adds to the existing byte index.

### Results

Median MB/s across five rotating rounds on CPU 3, Clang 23 without PGO,
100,020,764 bytes. Baseline `1810928` and the 160 KiB prototype cache.

| Encoding | Baseline | Cache only | IDs only | IDs-only gain | IDs + cache | Combined gain |
|---|---:|---:|---:|---:|---:|---:|
| gpt2 | 117.53 | 128.63 | 131.10 | 11.6% | 134.59 | 14.5% |
| cl100k_base | 110.81 | 118.19 | 122.21 | 10.3% | 126.73 | 14.4% |
| o200k_base | 103.86 | 111.29 | 111.57 | 7.4% | 115.16 | 10.9% |

Median load time with originals and split points rose from 6.51 to 7.72 ms
for GPT-2, 12.57 to 16.75 for CL100K and 25.61 to 33.75 for O200K.
CL100K cycles in billions were 4.04, 3.68 and 3.58 for baseline, IDs and IDs
with cache. Instructions were 9.20, 8.45 and 7.78 billion. Three GCC 14.2
rounds without cache improved median MB/s from 112.16 to 122.20, 103.06 to
110.22 and 100.89 to 106.05 respectively.

All IDs matched. Both prototypes passed `tests/compare.py` across seven
encodings and both formats. A direct byte-BPE check matched 2,002,212 pieces
including affixed tokens, random bytes and repetitive sequences up to 64
bytes. Integration would require binding splits to the vocabulary digest
and validating bounds and gaps.

### Storing transitions on disk

An experimental reader supported TKCXBIN1 and four TKCXEXP1 variants. Each
replaced the eight-byte signature, kept the remaining data, then appended
a tag and transitions. The reader checked full SHA-256 digests fixed before
compilation. All four ran the same ID path without a document cache.

| Tag | Directory | Representation |
|---|---|---|
| 1 | `cuts` | One split per rank. Two lookups per merge at load time. |
| 2 | `ids` | Two 18-bit IDs in five little-endian bytes per rank. |
| 3 | `var` | Unsigned LEB128 for each ID plus one. Zero marks an absent pair. |
| 4 | `slots` | Complete hash table with 64-bit entries including empty slots. |

Generate experimental files in a separate directory using CMake-packed inputs.
The installed library cannot read TKCXEXP1.

```bash
python3 benchmarks/merge_pairs.py build/vocab/*.tiktoken \
  --packed-dir build/sdk/packed --output build/experiment
```

Clang 23 Release, CPU 3, 15 warm-cache processes per combination in rotating
order. Median load times include reading, verification, indexing and encoding
setup. Peak RSS from `/usr/bin/time` includes temporary buffers and process
overhead. Sizes cover the complete CL100K file.

| Variant | CL100K bytes | Peak CL100K RSS (MiB) | GPT-2 load (ms) | CL100K (ms) | O200K (ms) |
|---|---:|---:|---:|---:|---:|
| TKCXBIN1 | 1,308,070 | 12.58 | 3.96 | 7.36 | 14.18 |
| Split points | 1,408,327 | 14.71 | 5.59 | 11.20 | 23.23 |
| Fixed IDs | 1,809,351 | 15.09 | 4.95 | 9.93 | 19.71 |
| Variable IDs | 1,691,927 | 14.98 | 5.04 | 10.18 | 20.83 |
| Prebuilt table | 3,405,223 | 16.64 | 6.37 | 12.26 | 24.35 |

Fixed IDs loaded fastest among ID variants across all three encodings.
For CL100K they saved 1.27 ms over splits at a cost of 401,024 bytes.
Reading, checking and copying empty slots helped make the prebuilt table
the most expensive in load time and peak memory.

All four reconstructed byte-identical tables for all four vocabularies,
passed the seven-encoding comparison and ran five rotating rounds per measured
encoding on the 100,020,764-byte sample. Median MB/s excludes loading.

| Encoding | TKCXBIN1 | Splits | Fixed IDs | Variable IDs | Prebuilt table |
|---|---:|---:|---:|---:|---:|
| gpt2 | 112.85 | 123.46 | 127.29 | 128.45 | 125.12 |
| cl100k_base | 107.34 | 111.67 | 117.66 | 116.65 | 119.82 |
| o200k_base | 95.64 | 108.22 | 95.32 | 93.79 | 97.26 |

O200K fixed IDs varied from 59.05 to 108.52 MB/s. A separate perf run measured
9.576 billion instructions on the original path and 8.785 billion on all four
variants. The throughput spread prevents ranking disk formats. Splits minimized
storage and fixed IDs minimized load time among transition formats.

## Transitions grouped by left ID

These prototypes use fixed IDs without a document cache. The global hash
above serves as baseline. Reproduce the row distribution and size estimates with

```bash
python3 benchmarks/merge_pairs.py build/vocab/*.tiktoken --rows
```

A 32-bit offset vector bounds each left ID's row. Compressed sparse row
(CSR) stores dense pairs of 32-bit right and result IDs. Tests used a linear
rank-order scan or binary search by right ID followed by a scan of up to six
candidates. Neighbor lookups often reach long rows.

| Encoding | Nonempty rows | Largest row | Rows with ≥ 64 entries | Lookups in those rows |
|---|---:|---:|---:|---:|
| gpt2 | 9,380 | 330 | 100 | 44.8% |
| cl100k_base | 16,295 | 876 | 218 | 58.9% |
| o200k_base | 35,120 | 1,095 | 366 | 68.5% |

Row hashing keeps offsets and probes linearly. For a nonempty row of size
`d`, capacity is the smallest power of two strictly above `1.25 × d`.
The compact version packs two 18-bit IDs in five bytes, reserving 262,143
as sentinel. One extra entry permits a masked eight-byte read at the end.
Tests used little-endian x86-64 with ranks below the sentinel.

### Size and throughput

Bytes include offsets, empty slots and padding, excluding the byte index
and other process memory.

| Encoding | Global hash | Plain CSR | Row hash (8 B) | Row hash (5 B) |
|---|---:|---:|---:|---:|
| gpt2 | 1,048,576 | 585,676 | 903,076 | 639,813 |
| cl100k_base | 2,097,152 | 1,169,420 | 1,798,452 | 1,274,423 |
| o200k_base | 4,194,304 | 2,360,028 | 3,659,068 | 2,586,921 |

Median MB/s over five rotating rounds on the 100,020,764-byte sample,
Clang 23 Release on CPU 3 without PGO.

| Encoding | Global hash | Linear CSR | Binary CSR | Row hash (8 B) | Row hash (5 B) |
|---|---:|---:|---:|---:|---:|
| gpt2 | 131.87 | 105.11 | 110.47 | 132.52 | 130.61 |
| cl100k_base | 125.73 | 93.46 | 100.25 | 123.54 | 120.38 |
| o200k_base | 111.87 | 86.52 | 93.08 | 115.43 | 115.36 |

Over 15 warm loads, global and compact row hashes took 4.96 and 5.00 ms
for GPT-2, 9.89 and 9.61 for CL100K, 19.89 and 19.03 for O200K. CL100K
peak RSS fell from 15.12 to 14.36 MiB.

### CL100K counters

NativeLab perf counts in millions for encoding only. One pass per variant
for cycles, instructions and branch misses, median of three for cache misses.

| Variant | Cycles | Instructions | Branch misses | Cache misses |
|---|---:|---:|---:|---:|
| Global hash | 3,651 | 8,447 | 46.21 | 20.00 |
| Linear CSR | 4,839 | 11,723 | 65.59 | 124.57 |
| Binary CSR | 4,534 | 9,185 | 78.02 | 22.29 |
| Row hash (8 B) | 3,668 | 8,336 | 49.91 | 20.12 |
| Row hash (5 B) | 3,751 | 8,439 | 50.00 | 18.27 |

Compact row hashing cut cache misses 8.7% but increased branch misses and
lowered throughput 4.3%. It saved 38–39% of transition memory. Plain CSR
lost 16–26% throughput. All 75 runs matched tiktoken and all five variants
passed the seven-encoding suite. Compact BPE matched byte BPE on 2,002,212
pieces with ASan and UBSan on the test and BPE, leak detection disabled.

## Perfect hashing for short BPE transitions

Generation finds collision-free parameters for known tag 2 pairs offline.
Missing pairs can still land in occupied slots, so lookup checks the key.

- **Row, tag 5** — Each left ID stores a 32-bit multiplier, shift and row
  start. High bits of the 32-bit right-ID product select a slot. Capacity
  doubles after 4,096 failed attempts. Empty rows share a sentinel.
- **Bucket, tag 6** — A 64-bit mix of `(left << 18) | right` selects one
  of `C/4` buckets by high bits, where `C` rounds rank slots up to a power
  of two. Largest buckets go first. A multiplier places each bucket's keys
  in distinct unused global slots.
- **Byte, tag 7** — Store the odd factor `2*i - 1` for one-based attempt
  `i`. O200K needed at most 127 attempts per bucket. The generator rejects
  this representation above 128.

Use trusted local fixed-ID files from the `--packed-dir` step on a little-endian
host. The utility appends a tag and parameters. Timed readers were local prototypes.

```bash
clang++ -std=c++20 -O3 benchmarks/perfect_hash.cpp -o build/perfect_hash
for mode in row bucket byte; do
    mkdir -p "build/experiment/$mode"
    for file in build/experiment/ids/*.tiktokenbin; do
        build/perfect_hash "$file" "$mode" "build/experiment/$mode/$(basename "$file")"
    done
done
```

### Generation and memory

All three generators produced zero collisions on all four vocabularies.
Readers checked full file digests and rejected duplicate slots. CL100K took
6,164,342 row attempts and 177,636 bucket attempts. One generation including
output after reading pairs took 126 ms for rows and 12 ms for byte buckets
on CL100K, 251 and 28 ms on O200K. Loading excludes generation.

Transition RAM in bytes includes parameters. Tag 7 adds 16,385, 32,769 and
65,537 file bytes over tag 2 for GPT-2, CL100K and O200K.

| Vocabulary | Global hash | Per-row perfect hash | Buckets (4 B) | Buckets (1 B) |
|---|---:|---:|---:|---:|
| r50k_base | 1,048,576 | 2,074,888 | 589,824 | 540,672 |
| p50k_base | 1,048,576 | 2,075,328 | 589,824 | 540,672 |
| cl100k_base | 2,097,152 | 5,832,416 | 1,179,648 | 1,081,344 |
| o200k_base | 4,194,304 | 11,623,224 | 2,359,296 | 2,162,688 |

A CL100K row needed up to 32,768 slots. Byte buckets saved 48.4% of global
hash memory and reduced CL100K peak RSS from 15.12 to 14.21 MiB. Median
warm load times over 15 runs changed from 5.28 to 5.43 ms, 10.56 to 9.34 ms
and 21.06 to 19.11 ms respectively.

### Throughput and profiling

Five rotating rounds on the 100,020,764-byte sample, CPU 3, Clang 23 Release
without PGO or document cache. Median MB/s. The first two use linear probing.

| Encoding | Global hash | Row hash | Per-row perfect hash | Buckets (4 B) | Buckets (1 B) |
|---|---:|---:|---:|---:|---:|
| gpt2 | 125.53 | 123.64 | 127.25 | 125.71 | 127.76 |
| cl100k_base | 110.94 | 111.90 | 113.14 | 113.06 | 110.99 |
| o200k_base | 102.20 | 104.32 | 103.97 | 79.09 | 97.72 |

Three extra rounds included a tag 7 all-ones sentinel to skip the occupancy
test. O200K medians were 108.16 MB/s for global hashing, 113.24 for byte
buckets and 110.18 with the sentinel. No method consistently led.

CL100K perf counts in millions use one cycle and branch run and three cache
runs (median).

| Index | Cycles | Branch misses | Cache misses |
|---|---:|---:|---:|
| Global hash | 3,728 | 46.32 | 20.02 |
| Row hash | 3,776 | 49.93 | 19.95 |
| Per-row perfect hash | 3,791 | 42.73 | 20.69 |
| Buckets (4 B) | 3,665 | 37.44 | 23.31 |
| Buckets (1 B) | 3,608 | 37.43 | 20.76 |
| Buckets (1 B, sentinel) | 3,611 | 37.55 | 20.25 |

Tag 7 cut CL100K branch misses 19.2% while cache misses rose 3.7%. All 102
timed runs matched. All formats and the sentinel passed the seven-encoding
comparison. The sentinel also matched 2,002,212 pieces under ASan and UBSan
with leak detection disabled.

## Comparison with Python tiktoken

Ryzen 9 5900X, Python 3.11 with tiktoken 0.14.0, Clang 23 Release with PCRE2
JIT and ASCII scanning, no PGO. C++ baseline is `1810928`. The prototypes
use one-byte perfect hashing or global ID hashing plus the 160 KiB cache.

The ratio divides C++ throughput by Python API throughput. Both include
result construction. Python calls a Rust extension. Comparing standalone
native cores would require a separate harness.

CPUs 3, 7 and 10 ran the three encodings concurrently, one implementation
at a time per CPU. Host load varied. The first table gives median MB/s
over four rounds on 100,020,764 distributed bytes, moving the first
implementation to last each round.

| Encoding | tiktoken 0.14.0 | C++ baseline | Baseline / upstream | Perfect hash | IDs + cache |
|---|---:|---:|---:|---:|---:|
| gpt2 | 15.68 | 115.49 | 7.36× | 129.21 | 132.43 |
| cl100k_base | 13.48 | 104.91 | 7.78× | 115.18 | 117.35 |
| o200k_base | 19.55 | 97.87 | 5.01× | 104.35 | 104.76 |

One full 1,000-document pass in column order followed. All C++ variants
matched all 856,324,017 IDs. Prototype rankings varied with the sample.

| Encoding | tiktoken 0.14.0 | C++ baseline | Baseline / upstream | Perfect hash | IDs + cache |
|---|---:|---:|---:|---:|---:|
| gpt2 | 12.02 | 74.72 | 6.22× | 122.00 | 105.72 |
| cl100k_base | 10.72 | 94.74 | 8.84× | 91.89 | 110.03 |
| o200k_base | 17.40 | 62.45 | 3.59× | 58.18 | 80.66 |

A separate GPT-2 test kept 100 documents in memory. Over three rounds on
CPU 5, `encode_ordinary_batch(..., num_threads=1)` reached 8.35 MB/s and a
local SDK loop retaining all vectors reached 67.88 MB/s. All IDs matched.
C++ ranged from 48.73 to 94.31 MB/s under varying load.

### Profiling the Python extension

NativeLab ran Linux perf on CPU 3 with the same test sample. Python loaded
`_tiktoken.cpython-311-x86_64-linux-gnu.so` from `build/reference`.
Counters covered PyO3 UTF-8 access, encoding, list creation and a small FIFO
overhead. Document decoding, I/O, result checks and disposal were excluded.
All IDs matched.

Adjust the local package path, `DATA` and `PERF_BIN` for your machine.
DWARF unwinding works even when frame pointers are omitted.

```bash
set -euo pipefail
export PYTHONPATH="$PWD/build/reference" TIKTOKEN_CACHE_DIR="$PWD/build/vocab"
DATA=${DATA:-build/profiling/data}
PERF_BIN=${PERF_BIN:-perf}
out=build/pyperf
mkdir -p "$out"
tmp=$(mktemp -d)
export TIKTOKENCXX_PERF_FIFO="$tmp/control"
mkfifo "$tmp/control" "$tmp/control.ack"
trap 'rm -f "$tmp/control" "$tmp/control.ack"; rmdir "$tmp"' EXIT
region=(-D -1 "--control=fifo:$tmp/control,$tmp/control.ack")
for enc in gpt2 cl100k_base o200k_base; do
    cmd=(python3.11 benchmarks/profile_python.py encode "$enc" "$DATA")
    taskset -c 3 "$PERF_BIN" record "${region[@]}" -F 997 -e cycles:u \
        --call-graph dwarf,8192 -o "$out/$enc.data" -- "${cmd[@]}"
    "$PERF_BIN" script -i "$out/$enc.data" -F period,ip,sym,dso |
        python3.11 benchmarks/profile_python.py report
    taskset -c 3 "$PERF_BIN" stat "${region[@]}" \
        -e cycles:u,instructions:u,branches:u,branch-misses:u -- "${cmd[@]}"
done
```

Each stack contributes once, weighted by sampling period. Classification
prioritizes regex, then BPE, then the rest of `CoreBPE::encode_ordinary`.
For example, `memcmp` under `byte_pair_encode` counts toward BPE. Input and
output include CPython routines called by PyO3. Inlining, missing symbols
and incomplete stacks limit precision.

| Symbol group | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Regex including fancy_regex and regex_automata | 68.70% | 71.06% | 55.34% |
| BPE and merge queue | 14.77% | 13.38% | 21.28% |
| Rest of CoreBPE::encode_ordinary | 12.46% | 12.13% | 18.19% |
| Python list and integers | 2.58% | 2.01% | 3.31% |
| PyO3 text input | 0.87% | 0.85% | 1.04% |
| Other, including unresolved stacks | 0.63% | 0.56% | 0.84% |
| Samples, none lost | 6,304 | 6,557 | 4,641 |

One separate perf run per API measured user-space cycles and instructions
in billions against Clang 23 Release `1810928`.

| Encoding | Upstream cycles | C++ cycles | Cycle ratio | Upstream instructions | C++ instructions |
|---|---:|---:|---:|---:|---:|
| gpt2 | 28.22 | 3.83 | 7.37× | 82.46 | 8.67 |
| cl100k_base | 28.84 | 4.14 | 6.96× | 89.67 | 9.20 |
| o200k_base | 22.35 | 4.60 | 4.86× | 52.62 | 9.57 |

With PCRE2 JIT on, three alternating runs per variant showed the ASCII
scanner reducing median cycles from 7.62 to 3.78 billion for GPT-2, 7.83 to
4.36 for CL100K and 8.24 to 4.45 for O200K. Other differences may involve
regex engines, lookups and BPE. An independent 6,954-sample CL100K profile
attributed 69.53% to regex, 13.86% to BPE, 1.97% to Python lists and integers
and 0.71% to text input.

## One-byte lookup filters

The idea came from `gentblttable` and `gentblsimdvec` in GTA-SA-Cheat-finder.
There, 87 values occupy distinct slots out of 32,622. Division by 131,072
selects high bits and a 32,622-byte table checks the low byte before exact
comparison. The benefit depends on how often lookups miss.

### ID merges

The first series used byte buckets with a sentinel. Filters tested the low
key byte, high hash byte or an eight-bit bucket mask with one bit set per
transition. Every surviving pair required full ID comparison.

CL100K found 10,933,475 merges in 17,186,665 neighbor queries. The low byte
rejected 6,227,860 (99.59% of misses and 36.24% overall), leaving 25,330
absent pairs. Valid merges paid an extra lookup and branch. Branch misses
rose from 37.84 to 41.24 million. Throughput gains were inconsistent.

Both filter series report median MB/s across four rotating rounds, Clang 23
Release without PGO, CPU 3 and 100,020,764 bytes.

| Encoding | No filter | Low byte | High hash byte | Group mask |
|---|---:|---:|---:|---:|
| gpt2 | 135.26 | 136.27 | 133.72 | 132.55 |
| cl100k_base | 123.78 | 122.10 | 119.86 | 120.87 |
| o200k_base | 113.65 | 111.03 | 111.14 | 112.13 |

### General vocabulary table

Revision `1810928` used byte BPE and dedicated tables through four bytes.
For longer keys, several entries can share a starting slot. Overwriting its
control byte could reject valid keys. Three designs avoid this.

- **Start mask** — Accumulate `1u << ((h >> 29) & 7)` at the starting slot
  even if probing places the key elsewhere. Check the mask before probing.
- **Scalar signature** — Store hash bits 24–31 with the low bit set at the
  final slot. Zero marks an empty slot. Scan controls before comparing keys.
- **SIMD signature** — SSE2 compares 16 controls together for matches and
  empty slots. Duplicated leading controls allow a wraparound read.

One byte per slot costs 64, 128 and 256 KiB respectively plus 16 padding
bytes in the prototypes. The CL100K mask skipped 4,851,075 of 13,298,955
general lookups.

| Encoding | No filter | Mask | Scalar | SSE2 | SSE2 gain |
|---|---:|---:|---:|---:|---:|
| gpt2 | 118.18 | 126.79 | 124.26 | 128.26 | 8.5% |
| cl100k_base | 110.60 | 119.51 | 118.92 | 121.07 | 9.5% |
| o200k_base | 105.29 | 112.90 | 110.30 | 113.97 | 8.2% |

CL100K encoding counters in millions, one NativeLab perf run per event group.

| Variant | Cycles | Branch misses | Cache misses |
|---|---:|---:|---:|
| No filter | 4,069 | 50.71 | 22.94 |
| Mask | 3,840 | 45.64 | 16.54 |
| Scalar | 3,887 | 49.31 | 16.24 |
| SSE2 | 3,801 | 43.04 | 15.26 |

### Perfect hash combination and portable control

Three more rounds used perfect hashing for merges and filtered only whole
pieces in the byte table. Values are median MB/s.

| Encoding | No filter | Mask | Scalar | SSE2 |
|---|---:|---:|---:|---:|
| gpt2 | 132.35 | 135.74 | 139.35 | 141.30 |
| cl100k_base | 124.17 | 123.17 | 128.70 | 128.70 |
| o200k_base | 112.94 | 112.31 | 118.05 | 119.34 |

A portable mask reused the probing hash and removed SIMD padding. Three
rounds per compiler measured median MB/s with byte BPE.

| Encoding | Clang 23 before → after | GCC 14.2 before → after |
|---|---:|---:|
| gpt2 | 117.88 → 125.97 | 113.74 → 120.52 |
| cl100k_base | 111.26 → 117.35 | 107.89 → 114.34 |
| o200k_base | 104.43 → 111.19 | 104.42 → 110.32 |

All 168 runs matched tiktoken. Ten filtered prototypes passed all seven
encodings. The portable mask was the simplest candidate at this stage.

### Combining SIMD, ID merges and caching

Clang 23 `-O3` without PGO, 100 documents, CPUs 3, 7 and 10 in parallel,
five rotating rounds under competing load. All 135 runs matched. Filtering
starts at five bytes. The 160 KiB cache stores up to four IDs per 4–16 byte
piece after whole-piece misses in segments of at least 16 KiB.

| Variant | GPT-2 (MB/s) | CL100K (MB/s) | O200K (MB/s) |
|---|---:|---:|---:|
| Baseline | 111.65 | 106.10 | 100.93 |
| SSE2 filter | 120.29 | 111.70 | 105.08 |
| Cache | 121.96 | 114.09 | 106.56 |
| Perfect hash IDs | 128.42 | 118.14 | 109.15 |
| SSE2 filter + cache | 130.70 | 119.74 | 112.81 |
| SSE2 filter + IDs | 133.79 | 121.06 | 112.62 |
| IDs + cache | 133.60 | 122.73 | 113.22 |
| SSE2 filter + IDs + cache | 136.54 | 124.07 | 114.07 |
| AVX2 filter + IDs + cache | 136.12 | 123.54 | 115.28 |

The three techniques with SSE2 improved medians by 22.3%, 16.9% and 13.0%.
ID merges gave the largest individual gain. Adding caching after filtering
and ID merges yielded only 2.1%, 2.5% and 1.3% because cached results skip
already accelerated merges. AVX2 stayed within about 1% of SSE2.

### Repeat with four busy external threads

The same binaries and input ran on CPUs 6, 9 and 10 while external work
migrated across cores. Every variant occupied each position once over nine
rounds. All 243 runs matched. Values are median encoding MB/s.

| Variant | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| C++ baseline | 104.32 | 97.15 | 90.26 |
| SSE2 filter | 109.36 | 101.79 | 92.93 |
| Cache | 113.66 | 105.86 | 96.86 |
| Perfect hash IDs | 118.90 | 103.92 | 93.77 |
| SSE2 filter + cache | 118.92 | 106.04 | 101.71 |
| SSE2 filter + IDs | 122.91 | 106.12 | 95.09 |
| IDs + cache | 122.61 | 106.88 | 97.27 |
| SSE2 filter + IDs + cache | 125.15 | 109.09 | 100.91 |
| AVX2 filter + IDs + cache | 125.36 | 110.43 | 99.08 |

The SSE2 combination beat baseline in every round, with gains of 20.0%,
12.3% and 11.8%. AVX2 beat SSE2 in 4, 4 and 5 rounds respectively.
Adding perfect hashing to SSE2 and cache raised GPT-2 and CL100K medians
5.2% and 2.9%. O200K fell 0.8% despite winning six rounds, leaving the
difference inconclusive.

### SSE2 and piece cache integration

The library adopted SSE2 on compatible targets and a per-segment cache with
a view into the input. Perfect hashing for ID merges remains experimental.
Clang 23 `-O3`, packed vocabularies and CPUs 6, 9 and 10 ran all six orders
of the earlier binary, `TIKTOKENCXX_PIECE_CACHE=OFF` and the new defaults.
An O200K dip to 78.1 MB/s prompted a full repeat. Medians include all 12
measurements. All 216 runs matched.

| Input | Encoding | C++ baseline (MB/s) | SSE2 (MB/s) | SSE2 + cache (MB/s) | Gain over baseline |
|---|---|---:|---:|---:|---:|
| enwik9 | GPT-2 | 109.51 | 115.87 | 126.44 | 15.45% |
| enwik9 | CL100K | 102.57 | 106.18 | 114.76 | 11.89% |
| enwik9 | O200K | 95.61 | 99.73 | 107.93 | 12.88% |
| Random | GPT-2 | 41.21 | 47.28 | 44.48 | 7.93% |
| Random | CL100K | 38.43 | 44.60 | 42.42 | 10.38% |
| Random | O200K | 36.27 | 43.51 | 41.68 | 14.91% |

On the 100,020,764-byte sample the cache added 8.1–9.1% over SSE2 alone.
For a low-repetition control, Python 3.11 generated 60,000 LF-terminated
lines of ten space-separated words with `random.Random(20261226)` and
`rng.choices(string.ascii_lowercase, k=rng.randint(6, 12))` per word.
On these 5,998,451 bytes, caching cost 4.2–5.9% relative to SSE2 alone.
Test with caching disabled for similar inputs.

## Cache simulation and measurements

`cache_trace.py` instruments temporary copies of `bpe.cpp` and `enwik.cpp`,
disables caching and verifies IDs before publishing the trace. A leading
zero marks a document boundary. Other records contain a one-byte length,
original bytes and a one-byte ID count. **Traces contain literal input text.**
Ignore instrumented timings.

Use a configured CMake build, Python 3.11 with tiktoken 0.14.0, PCRE2,
OpenSSL, pkg-config, a populated Python cache and at least two roughly 1 MB
documents. Adjust `build/opt23` to your build directory.

```sh
CXX=clang++ python3.11 benchmarks/cache_trace.py build/opt23 \
    .work/benchmarks/enwik9 build/vocab cl100k_base build/cl.trace
cmake --build build/bench --target tiktokencxx_cache_sim
build/bench/tiktokencxx_cache_sim build/cl.trace build/cl.keys
```

The simulator target requires `TIKTOKENCXX_BUILD_BENCHMARK=ON`. The optional
key output must be separate from the input trace, including hard links and
symbolic links. The simulator returns 1 on failure and 2 for invalid usage.

Pass `--reference file.ref` to reuse an `enwik.py` reference. The example
uses all enwik9. Measurements used the distributed 100-document sample to
limit simulator memory. The optional key file contains 4,096 one-byte lengths
followed by key bytes, zero for empty slots. It depends on `std::hash<string_view>`
and carries neither IDs nor a verified encoding association. Keep it separate
from installed vocabularies.

### Per-document hit limits

Overall rates include every short BPE call after a whole-piece miss, up to
64 bytes. Eligible keys span 4–16 bytes and at most four IDs. Each document
starts empty and is assumed to exceed 16 KiB. Merges equal byte length
minus output ID count.

| Hits across 100 documents | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| 1,024 direct | 38.68% | 40.71% | 41.04% |
| 4,096 direct (baseline) | 40.95% | 43.74% | 44.05% |
| 4,096 four-way LRU | 41.74% | 44.85% | 45.17% |
| 8,192 direct | 41.74% | 44.84% | 45.14% |
| Unlimited, same eligibility | 42.95% | 46.56% | 46.85% |

Seven capacities from 256 to 16,384 and one, two, four or eight ways
reproduced the 1,264,427 CL100K hits. Of 1,097,551 distinct eligible keys
counted per document, 822,466 occurred once. Of 1,345,968 repeats, 645,767
came within 16 calls. Hit rates for two, three and four IDs were 57.59%,
41.09% and 33.49%. Random CL100K had one hit in 599,997 calls with a
collision-free upper bound of three.

### Training on the first 50 documents

Each hash slot kept the key maximizing frequency times merges per occurrence.
Training used 50,014,489 bytes. The final 50 documents (50,006,275 bytes)
served as the holdout. Prototypes recomputed IDs with the correct encoding
before publishing the table, outside the timed region.

| Hits across 50 evaluation documents | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Dynamic baseline | 42.40% | 45.81% | 46.08% |
| Static 4,096 slots | 25.93% | 28.63% | 29.20% |
| Static then dynamic | 45.51% | 50.28% | 50.52% |
| Dynamic seeded from the table | 43.40% | 47.21% | 47.48% |

### Static, hybrid and adaptive prototypes

Clang 23 `-O3` with SSE2, CPUs 6, 9 and 10, ten alternating rotating rounds.
The hybrid reuses one hash across two lookups and adds 160 KiB. The adaptive
cache counts hits per 512 queries of 4–16 bytes. Fewer than eight hits
suspend caching for 4,096 such queries before resampling. Counters reset
each document.

| enwik9 in MB/s | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| No cache | 122.42 | 110.76 | 102.15 |
| Baseline | 133.57 | 117.54 | 110.32 |
| Static | 129.17 | 115.96 | 108.67 |
| Hybrid | 133.21 | 119.88 | 110.59 |
| Adaptive | 133.56 | 119.37 | 109.78 |

Hybrid CL100K avoided 52.59% of merges versus 47.19% for baseline but gained
only 1.98% throughput, winning seven rounds. The other encodings differed
by less than 0.3%. Adaptive caching gained 4.57%, 2.70% and 3.34% on random
words. Disabling the cache was still faster there.

The second series used 12 rounds and a single lookup in a seeded cache.
Timing includes copying the initial table.

| Input and variant in MB/s | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| enwik9 baseline | 131.17 | 115.97 | 106.87 |
| enwik9 seeded | 131.30 | 115.25 | 106.17 |
| enwik9 adaptive | 130.09 | 116.26 | 107.53 |
| Random baseline | 44.78 | 42.63 | 41.44 |
| Random seeded | 44.67 | 42.35 | 41.52 |
| Random adaptive | 46.47 | 44.33 | 43.17 |

Verification stopped an early attempt that queried partially initialized
static entries. After fixing initialization, all 516 runs matched.

### Changing input within a document

Random words alternated with holdout lines in 8 or 128 KiB blocks extended
to line endings, about 12 MB per corpus. All 108 runs matched. Values show
the change in six-round medians from baseline to adaptive caching.

| Block | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| 8 KiB | +0.24% | −1.48% | −2.20% |
| 128 KiB | +0.90% | +1.99% | +1.15% |

At 8 KiB adaptive O200K lost all six rounds. Disabling the cache gave the
highest median in all six mixed cases. Aggregate throughput cannot isolate
reactivation latency. Sparse sampling during suspension remains an idea.

## Small L1 cache and hash reuse

After a whole-piece miss the vocabulary already has a hash. Four-byte keys
use the short table hash, five to eight use packed keys and longer ones use
`std::string_view`. Reuse also changes slot distribution.

L1 admits 4–8 byte pieces with two IDs after an eligible BPE result or a hit
in the 4,096-slot L2. L2 uses the low 12 bits and L1 the next bits. Compact
entries hold eight key bytes and two 32-bit integers. The high byte of the
first integer stores length, restricting the first ID to less than 2²⁴.
Lookups check length and key. A compact 128-slot L1 costs 2 KiB.

`cache_sim.cpp` models both hashes and promotion. Local rates count only
4–8 byte queries. Overall rates include every short BPE call.

| Simulation on the last 50 documents | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Total with vocabulary hash, no L1 | 42.39% | 45.80% | 46.08% |
| Total with vocabulary hash and 128-slot L1 | 42.45% | 45.89% | 46.17% |
| Local hits in 128-slot L1 | 35.60% | 39.79% | 40.83% |

CL100K L1 served 341,927 queries but added only 1,250 hits over hash reuse
alone. Most potential benefit comes from serving existing hits in a smaller table.

### First series

Clang 23 `-O3` with SSE2, CPUs 6, 9 and 10, eight rotating rounds. Median
MB/s on the holdout. The single compact cache used 4,096 × 16 bytes and
narrower eligibility. Standard and compact L1 had identical admission rules.

| Variant | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Baseline cache | 121.51 | 106.86 | 100.16 |
| Single compact cache | 119.83 | 103.30 | 99.71 |
| Single compact cache + hash reuse | 119.25 | 105.59 | 99.06 |
| Standard L1 + L2 | 120.89 | 107.25 | 101.47 |
| Compact L1 + L2 | 122.83 | 112.05 | 103.54 |
| Baseline cache + hash reuse | 128.89 | 112.96 | 103.70 |
| Standard L1 + L2 + hash reuse | 130.57 | 112.77 | 103.40 |
| Compact L1 + L2 + hash reuse | 129.87 | 114.09 | 102.22 |

### L1 capacity

Ten alternating rotating rounds included the 8 KiB mixed corpus. All L1
variants here reuse the hash and have 16-byte entries. The last column adds
4 KiB. Values are median MB/s.

| Input | Encoding | Baseline | Hash only | L1 32 | L1 128 | L1 256 |
|---|---|---:|---:|---:|---:|---:|
| enwik9 | GPT-2 | 120.22 | 121.15 | 126.53 | 121.27 | 125.08 |
| enwik9 | CL100K | 106.05 | 104.51 | 107.88 | 104.39 | 106.80 |
| enwik9 | O200K | 92.94 | 97.43 | 103.66 | 99.16 | 100.94 |
| Mixed | GPT-2 | 63.48 | 63.47 | 65.65 | 65.62 | 64.49 |
| Mixed | CL100K | 58.93 | 61.85 | 59.60 | 61.05 | 61.04 |
| Mixed | O200K | 62.34 | 61.94 | 61.76 | 62.50 | 61.88 |
| Random | GPT-2 | 42.68 | 42.83 | 43.39 | 44.04 | 43.44 |
| Random | CL100K | 40.30 | 42.02 | 39.97 | 41.19 | 40.46 |
| Random | O200K | 40.21 | 40.36 | 40.55 | 41.04 | 39.08 |

The 32-slot L1 beat hash reuse alone in 7, 6 and 7 enwik9 rounds. It lost
every random CL100K round.

### Single-core repeat

Six permutations, one process at a time on CPU 11. A 32-slot L1 adds 512
bytes. Median enwik9 MB/s uses wall time with thread CPU time in parentheses.

| Encoding | Baseline | Hash only | Compact 32-slot L1 + hash |
|---|---:|---:|---:|
| GPT-2 | 123.19 (123.17) | 126.45 (126.45) | 127.45 (127.43) |
| CL100K | 114.25 (114.25) | 113.16 (113.15) | 112.06 (112.05) |
| O200K | 102.96 (102.94) | 100.59 (100.58) | 105.83 (105.82) |

The combination beat baseline in five rounds per encoding. Median paired
changes were +3.47%, +2.02% and +2.26%, while ratios of medians gave +3.46%,
−1.92% and +2.78%. CL100K illustrates the uncertainty. Thread CPU time
excludes scheduling pauses but remains sensitive to frequency and contention.

All 888 runs checked every ID. Hash reuse alone and three compact combinations
also passed all seven encodings with both vocabulary formats.

## Single cache with 16-byte entries

These prototypes preserve admission for all seven tested encodings. Every
variant keeps SSE2 vocabulary filtering. Only the BPE result cache varies.

A 32-bit input offset, a 32-bit field for first ID, count and length, and a
64-bit field for three more 20-bit IDs fill one entry. IDs ≥ 2²⁰ or segments
above 2³² − 1 bytes bypass caching. Input remains valid throughout the call.

- Direct lookup chooses one slot with the vocabulary hash.
- Scalar signatures add one byte per slot and gate entry reads.
- SSE2 compares a group of 16 signatures, visits candidates in increasing
  index order and uses FIFO replacement per group.
- Both use hash bits 24–31 with the low bit set. Zero denotes empty. Length
  and full bytes must match before reusing IDs.

At 4,096 slots the entries cost 64 KiB, signatures 4 KiB and optional FIFO
256 bytes, excluding the input pointer and alignment. The baseline used
160 KiB. Simulator rows labeled `held-out tags` model one or 16 ways with
exact key equality on any CPU.

### Throughput

Nine rotating rounds on a Ryzen 9 5900X, CPUs 6, 9 and 10, Clang 23 `-O3`.
Median MB/s on the 50-document holdout, 8 KiB mixed input and random words.

| enwik9 | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Baseline | 134.61 | 118.50 | 111.20 |
| Baseline + hash reuse | 138.45 | 121.97 | 114.51 |
| 32-slot L1 + L2 + hash reuse | 136.50 | 122.67 | 113.10 |
| Compact direct | 137.85 | 123.32 | 114.74 |
| Compact direct with scalar signature | 140.57 | 123.94 | 114.69 |
| SSE2 with 1,024 slots | 133.49 | 119.25 | 109.37 |
| SSE2 with 2,048 slots | 134.11 | 120.90 | 111.72 |
| SSE2 with 4,096 slots | 135.49 | 121.06 | 112.70 |
| SSE2 with 8,192 slots | 136.61 | 121.51 | 114.27 |

| Input | Encoding | Baseline | Direct | Scalar signature | 4,096-slot SSE2 |
|---|---|---:|---:|---:|---:|
| Mixed | GPT-2 | 68.93 | 71.98 | 73.51 | 71.45 |
| Mixed | CL100K | 64.99 | 67.49 | 69.32 | 67.16 |
| Mixed | O200K | 65.63 | 67.79 | 68.51 | 67.21 |
| Random | GPT-2 | 45.57 | 47.68 | 49.24 | 48.38 |
| Random | CL100K | 43.63 | 45.34 | 46.28 | 45.36 |
| Random | O200K | 42.56 | 44.12 | 44.72 | 44.01 |

Scalar signatures beat baseline in 24 of 27 paired enwik9 comparisons and
all 54 other comparisons. On enwik9 O200K the direct and scalar variants
differed by less than 0.1%.

### Candidate cost and counters

CL100K on CPU 11 ran one process at a time. FIFO control enabled perf only
during encoding, with separate cache passes. Generic events ran for the full
requested interval without identifying specific cache levels.

Three initial runs gave 1,754.63 million cycles for baseline, 1,727.59 for
direct, 1,669.97 for scalar and 1,716.16 for SIMD. Process variation prompted
six alternating rounds per event group for finalists. Medians are in millions.

| Variant | Cycles | Instructions | Branches | Branch misses | Cache references | Cache misses |
|---|---:|---:|---:|---:|---:|---:|
| Baseline | 1,743.12 | 4,264.95 | 821.47 | 20.50 | 38.33 | 8.56 |
| Baseline + hash reuse | 1,700.23 | 4,213.64 | 808.12 | 20.40 | 37.90 | 8.93 |
| Compact with scalar signature | 1,670.63 | 4,238.72 | 807.02 | 20.27 | 36.96 | 7.92 |
| SSE2 with 4,096 slots | 1,714.06 | 4,259.61 | 808.29 | 20.54 | 37.18 | 7.84 |

Of 1,273,654 simulated CL100K queries, scalar filtering selected 680,943
candidates and found 677,568 hits. Sixteen ways selected 771,443 candidates
and found 689,170 hits. The extra 90,500 candidates bought 11,602 more hits.
Grouping and FIFO also changed, so this comparison cannot isolate SIMD cost.

All 729 timed and 84 perf runs matched tiktoken. Six new prototypes passed
the seven-encoding suite with both file formats. The library adopted direct
mapping with scalar signatures and hash reuse.

## Compact cache integration

Release binaries before and after integration used packed vocabularies and
the same 50,006,275-byte holdout. One process per encoding ran on fixed CPUs,
alternating binary order. All 168 runs matched every tiktoken 0.14.0 ID.
The table shows median MB/s and round wins.

| Compiler | Encoding | Before | After | Change | Wins |
|---|---|---:|---:|---:|---:|
| Clang 23 | GPT-2 | 132.31 | 131.67 | −0.48% | 11/20 |
| Clang 23 | CL100K | 114.02 | 118.62 | +4.03% | 15/20 |
| Clang 23 | O200K | 107.50 | 108.91 | +1.31% | 12/20 |
| GCC 14 | GPT-2 | 120.29 | 127.47 | +5.97% | 8/8 |
| GCC 14 | CL100K | 110.72 | 114.46 | +3.38% | 8/8 |
| GCC 14 | O200K | 103.48 | 109.70 | +6.01% | 6/8 |

Both compilers ran the first eight rounds. Clang O200K changed from −1.48%
in that series to +2.87% in 12 additional Clang rounds. The table includes
both series. Clang GPT-2 showed a small difference with no consistent winner.

## Batch thread scaling

`tiktokencxx_batch_bench` measures `encode_ordinary_batch` and `decode_batch`
at powers of two up to the hardware concurrency. It splits the text at line
endings into documents of at least the given size and checks every result
against serial encoding and the original bytes. Each value is the median of
five rounds and includes starting threads and allocating results. Checking
and disposal fall outside the interval.

```sh
cmake --build build/bench --target tiktokencxx_batch_bench
build/bench/tiktokencxx_batch_bench cl100k_base build/vocab \
  build/profiling/data/test.txt 1000000
```

Ryzen 9 5900X (12 cores, 24 threads), Clang 23.1.2 Release without PGO, the
100,020,764-byte sample and no CPU affinity, on a desktop with light
background load. Values are MB/s of text.

| Threads | CL100K encode | CL100K decode | O200K encode | O200K decode |
|---:|---:|---:|---:|---:|
| 1 | 129.7 | 282.9 | 123.5 | 280.3 |
| 2 | 252.4 | 600.9 | 240.6 | 590.3 |
| 4 | 513.6 | 1,141.8 | 488.5 | 1,117.3 |
| 8 | 977.1 | 2,143.9 | 915.8 | 2,110.8 |
| 16 | 1,423.7 | 3,315.5 | 1,326.4 | 3,247.1 |
| 24 | 1,585.8 | 3,639.7 | 1,494.7 | 3,583.1 |

Encoding with eight threads ran 7.5 and 7.4 times as fast as with one. Beyond
the 12 physical cores, SMT adds less. With 45,475 documents of about 2 KB,
CL100K encoding went from 115.3 to 1,491.5 MB/s. Those documents fall below
the 16 KiB minimum of the piece cache.

Python tiktoken 0.14.0 `encode_ordinary_batch` on the first 50 MB of the
sample reached about 100 MB/s for CL100K and 142 MB/s for O200K with 12
threads, the best of 1, 8, 12 and 24 for O200K. Two rounds per setting on a
different input size make this an approximate reference.

A batch starts one thread per 16 KiB of input at most. On 1,000-byte documents
totaling 64,000 and 256,000 bytes, CL100K encoding with eight threads reached
255.5 and 513.9 MB/s, compared with 112.3 and 123.0 MB/s on one.
