# Tokenization, compatibility and optimization

The project started with 8-bit PCRE2, original vocabulary files and a simple
byte pair encoding (BPE) implementation. The goal is to reproduce ordered
token IDs from tiktoken 0.14.0. A matching token count or a successful round
trip alone cannot establish compatibility.

See the [README](../README.md) for build instructions and the
[benchmark report](../benchmarks/README.md) for measurements. Source paths
below are relative to the repository root.

## Reference implementation

The original reference checkout in `.work/tiktoken` reported version 0.14.0
at revision `79dc2c0`. The initial local Python 3.11 installation had 0.8.0,
which lacked `o200k_harmony`. Record the version actually loaded and regenerate
expected outputs whenever the reference changes.

| Upstream file | What to check |
|---|---|
| `tiktoken_ext/openai_public.py` | Patterns, URLs, SHA-256 digests, special IDs and vocabulary sizes |
| `tiktoken/load.py` | Cache naming, Base64 and GPT-2 conversion |
| `tiktoken/core.py` | Public API, special-token policy and decoding |
| `src/lib.rs` | Segmentation, whole-piece lookup and BPE |
| `tests/` | Upstream regressions |

| Pattern family | Encodings | Ordinary token source in Python |
|---|---|---|
| GPT-2 | `gpt2` | Converted `vocab.bpe` and `encoder.json` |
| GPT-2 | `r50k_base` | `r50k_base.tiktoken` |
| GPT-2 | `p50k_base`, `p50k_edit` | `p50k_base.tiktoken` |
| CL100K | `cl100k_base` | `cl100k_base.tiktoken` |
| O200K | `o200k_base`, `o200k_harmony` | `o200k_base.tiktoken` |

The converted GPT-2 data matched all 50,256 ranks of `r50k_base`, so C++
uses that file for both names. Encodings sharing ranks can define different
special tokens. Harmony accepts both names for ID 200018 and decodes it as
`<|endofprompt|>`, matching the tested reference.

## From text to token IDs

1. `encode` accepts length-delimited UTF-8. It preserves case, accents, NUL
   and normalization. An explicit disallowed set rejects matching literals
   first. The marker scanner emits allowed registered IDs directly and rejects
   other known markers by default. Markers treated as literal text stay in
   their ordinary span to avoid artificial BPE boundaries. `encode_ordinary`
   skips marker handling entirely.
2. `src/encoding.cpp` compiles the pattern once per encoding with `PCRE2_UTF`
   and `PCRE2_UCP`. Each call owns its match data. The first PCRE2 match
   validates the whole ordinary span. Subsequent matches start at validated
   boundaries. A JIT stack limit triggers a retry with the interpreter.
3. For later pieces, `src/ascii.hpp` handles unambiguous ASCII words, numbers,
   punctuation and whitespace. PCRE2 resolves ambiguous and Unicode cases.
   Every match must start at the current byte offset and advance. Errors
   propagate to the caller. Byte offsets let BPE work on `std::string_view`
   without allocating a string for each piece.
4. `src/bpe.cpp` looks up the entire piece. A hit emits one ID. On a miss,
   BPE starts with individual bytes. Each adjacent pair whose concatenation
   exists in the vocabulary is a candidate. Merge the lowest rank, breaking
   ties from the left. Update the affected neighbors and repeat until no
   candidate remains. Merges stay within the piece.
5. For pieces up to 64 bytes, a short array tracks parts and reuses merge
   ranks. Once only two parts remain, the original whole-piece miss rules
   out another merge. Longer pieces use a priority queue ordered by rank
   and position, discarding stale candidates as neighbors change.
6. `decode_bytes` concatenates the exact bytes for each ID. `decode` applies
   the UTF-8 error policy to the complete result because a single character
   may span multiple tokens.

For example, suppose `ab` has rank 300 and `bc` has rank 280, with no `abc`
entry. On input `abc`, the first merge produces `a` and `bc`. The original
`ab` candidate is now stale. For `aaa` with only `aa` available as a merge,
the two candidate ranks tie, so the result is `aa` followed by `a`.

Batch methods in `src/batch.cpp` run the same steps on independent inputs.
Threads claim small blocks of consecutive inputs from an atomic counter and
write to preallocated results. The vocabulary index and compiled pattern are
shared and immutable. PCRE2 match data and the piece cache belong to each call.

### Ordered pattern alternatives

At each offset the first matching alternative wins. Matching restarts after
the consumed piece. The table summarizes `src/patterns.hpp` for testing.
Consult the pinned `pat_str` values for exact syntax and quantifiers.

| Order | GPT-2 / R50K / P50K | CL100K | O200K |
|---|---|---|---|
| 1 | Lowercase contraction | Case-insensitive contraction | Optional prefix, `upper* lower+`, optional contraction |
| 2 | Optional ASCII space and letters | Optional prefix and letters | Optional prefix, `upper+ lower*`, optional contraction |
| 3 | Optional ASCII space and numbers | 1–3 numbers | 1–3 numbers |
| 4 | Optional ASCII space and symbols | GPT-2 rule plus trailing CR/LF characters | GPT-2 rule plus trailing CR/LF or slash characters |
| 5 | Trailing whitespace | Trailing whitespace | Whitespace through the last CR/LF |
| 6 | Whitespace with negative lookahead | Whitespace through the last CR/LF | Whitespace with negative lookahead |
| 7 | One whitespace character | Whitespace with negative lookahead | Whitespace run |
| 8 | — | One whitespace character | — |

- Contractions are `'s`, `'t`, `'re`, `'ve`, `'m`, `'ll` and `'d`. O200K can
  attach a case-insensitive contraction to the preceding word.
- A prefix excludes CR, LF, letters and numbers. Symbols exclude whitespace,
  letters and numbers. A literal ASCII space differs from Unicode `\s`.
  Unicode `\p{N}` includes more than decimal digits.
- O200K's upper group contains `Lu, Lt, Lm, Lo, M` and its lower group
  contains `Ll, Lm, Lo, M`. The overlap matters for combining marks and
  scripts without case distinctions.
- `\s+(?!\S)` can leave the last space for the next piece when text follows.
  Include trailing spaces, tabs, CRLF and mixed runs in scanner tests.

For `I'm camelCase 12345!\n` the three families produce these pieces before BPE.

```text
GPT-2   ["I", "'m", " camelCase", " 12345", "!", "\n"]
CL100K  ["I", "'m", " camelCase", " ", "123", "45", "!\n"]
O200K   ["I'm", " camel", "Case", " ", "123", "45", "!\n"]
```

## Vocabulary storage

`src/vocabulary.cpp` verifies the SHA-256 digest before interpreting the
original or packed file. The catalog in `tools/vocabularies.json` supplies
the expected values. The Python cache uses SHA-1 of the URL as a filename.
The [README](../README.md#choose-a-vocabulary) describes lookup precedence.

Each nonempty `.tiktoken` line contains Base64 token bytes and a decimal rank.
Preserve NUL and incomplete UTF-8 sequences. Validation must account for
32-bit bounds, uniqueness, all 256 single bytes, gaps and special ID conflicts.
Patterns and special markers belong to the encoding registry.

### Packed vocabulary format

`tools/pack.py` writes `.tiktokenbin` files. Enable
`TIKTOKENCXX_PRECOMPUTE_VOCABULARIES` in CMake or use the download utility
with `--pack`. The current TKCXBIN1 layout uses little-endian integers.

| Field in file order | Representation |
|---|---|
| Magic | Eight ASCII bytes `TKCXBIN1` |
| Rank slot count N | One uint32, including gaps |
| Original SHA-256 | 32 raw bytes |
| Offsets | N + 1 uint32 offsets into the byte pool. Repeated offsets mark gaps. |
| Single-byte ranks | 256 uint32 entries |
| Byte-pair ranks | 65,536 uint32 entries. `0xffffffff` marks a missing pair. |
| Byte pool | Concatenated token bytes in rank order |

The loader checks the digest of the entire packed file against the expected
value for that vocabulary, copies the data and builds longer-key indexes in
memory. Both file formats support offline use.

### Custom special-token format

`tools/pack_special.py` writes `.tkspecial` files. The eight ASCII bytes
`TKCXSPL1` precede the encoding name, entry count and pairs of ID and marker
sorted lexicographically by marker. Every integer is a little-endian uint32.
Each UTF-8 string starts with its byte length. The last 64 bytes contain
the lowercase hexadecimal SHA-256 digest of all preceding bytes. This detects
accidental corruption. Authenticating the source requires a separate mechanism.

## Lookup and caching

- Direct tables index unsigned bytes as `single_byte[b]` and
  `double_byte[(uint32_t(a) << 8) | b]`. Initial BPE pairs use the latter.
- Official vocabularies use separate hash tables for three- and four-byte
  keys. Each eight-byte entry contains the full key and rank. The general
  table compares up to eight bytes as a 64-bit value plus length and checks
  all bytes of longer keys. Custom ranks can span the entire uint32 range
  and use the general table for three and four bytes too.
- On SSE2 targets the general table filters 16 one-byte signatures at once.
  Every candidate still requires a full key match. The compiler selects
  scalar lookup on targets without SSE2. Force it with `TIKTOKENCXX_SSE2=OFF`.
- `src/piece_cache.hpp` uses 4,096 direct-mapped 16-byte entries plus one
  signature byte per slot (68 KiB total for the arrays). Each ordinary
  segment of 16 KiB through 2³² − 1 bytes gets a private cache. A whole-piece
  miss supplies the vocabulary hash for slot selection and scalar signature
  comparison. A 32-bit offset locates the original bytes for an exact check.
  Eligible pieces span 4–16 bytes with two to four IDs below 2²⁰. Other
  inputs still run BPE. Each cache expires with its segment and is never
  shared across threads. `TIKTOKENCXX_PIECE_CACHE=OFF` works independently
  of SSE2.

## Compatibility checks

Use `tests/reference.hpp` for simple BPE, `tests/ascii.cpp` for scanner
boundaries and `tests/compare.py` for end-to-end checks against tiktoken
0.14.0. Keep a configuration using original files with ASCII scanning,
PCRE2 JIT, SSE2 and piece caching disabled. Repeat checks with each path
enabled and with packed files. Require zero known ID differences within
the stated test scope.

1. Record the reference version and revision, encoding, vocabulary digest,
   pattern, special-token policy, seed and Base64 input. Save expected IDs,
   decoded bytes and expected errors.
2. Compare complete ordered sequences for ordinary text, special handling
   and individual pieces. Check both decoders, invalid IDs and errors.
3. On failure, record the first mismatch, surrounding bytes and Unicode
   versions. Trace byte boundaries even if the IDs happen to match.
   Python `regex` helps diagnose differences. Confirm against the pinned
   Rust implementation and retain minimized regression cases.
4. Exercise empty input, NUL, every byte in BPE, Portuguese, code, JSON,
   long numbers, contractions, mixed case, trailing whitespace, CRLF,
   ZWJ emoji, CJK, Arabic, combining marks, recent Unicode, adjacent markers
   and long repetitive inputs. Include seeded random cases and applicable
   upstream tests.
5. Run installed-package tests after relocating the prefix. Check header,
   module and static pkg-config consumers. Keep PCRE2 types and machine-local
   paths out of the public API. The implementation uses `libpcre2-8` through
   pkg-config with `PCRE2_CODE_UNIT_WIDTH=8`. An early local experiment also
   used the `pcre2_8b` module from `cxx_execute`.

An early disposable probe in `build/pcre-probe` used PCRE2 10.42, Unicode
14.0.0 and JIT. Boundaries matched Python `regex` on 1,007 inputs per family.
CL100K and O200K IDs matched using Python BPE. Two additional inputs,
`a\U00011F04b` and `a\U0001E030b`, had different boundaries with identical
tested IDs. Keep these regressions when updating Unicode data. The probe
alone could not establish C++ compatibility.

## Further experiments

The following proposals are separate from the supported API and file formats.
Consult the benchmark report before repeating earlier experiments.

### Offline conversion and memory mapping

A native `tiktoken-pack` tool could validate originals, decode Base64, parse
ranks with `std::from_chars` and build indexes once. Possible additions
include `TIKTOKENCXX_BUILD_TOOLS`, `Encoding::map(path)` and model-based
selection through `encoding_for_model(model)`. A possible CLI would be

```sh
# Proposed interface only
tiktoken-pack --encoding cl100k_base --input cl100k_base.tiktoken \
    --output cl100k_base.tiktokenbin
```

A future format could include version, byte order, total size, encoding,
counts, maximum length and section ranges. Metadata could track the source
digest, Unicode version, flag schema and hash algorithm. Other sections
could store direct ranks, descriptors, raw bytes, a prebuilt lookup index
and sparse special IDs.

Use fixed widths and relative offsets. Keep pointers, STL objects and compiler
padding out of the file. Validate version, alignment, bounds, arithmetic
overflow, IDs, sentinels and index consistency before exposing views. Test
truncation, tampering, deterministic conversion and every original entry.
A read-only mapping must outlive every derived `std::span` and `std::string_view`.
Keep a buffered fallback where `mmap` is unavailable. Threads could share
an immutable mapping.

### Precomputed flags and merge pruning

An eight-byte descriptor could store a 32-bit offset, 16-bit length and
16-bit flags, about 1.53 MiB for 200,000 tokens. Validate limits during
conversion, index dense ranges by rank and consider separating rarely used flags.

| Group | Candidate properties |
|---|---|
| Representation | ASCII, valid UTF-8, leading continuation byte, incomplete final sequence |
| Content | Letters, numbers, whitespace or symbols only, uppercase, lowercase, line breaks |
| Boundaries | Leading or trailing ASCII space, one byte, two bytes |
| Identity | Special token |
| Merges | Proper prefix or suffix of a longer token, possible left or right extension |

Partial UTF-8 can form a valid BPE token. Compute Unicode properties only
when meaningful. Flags become available after identification, so the scanner
still needs to classify input. Skip a pair lookup only when a required
extension is impossible. A possible extension alone cannot guarantee a merge.

Compare bounded open addressing with stable 32-bit fingerprints and 32-bit
ranks against perfect hashing. Check length and bytes even for perfect hashes
because absent keys can map to occupied slots. Measure the array-to-queue
threshold, direct output, reusable per-call or per-thread buffers and byte
ranges that avoid allocation.

### Scalar and Unicode scanners

Measure JIT compilation and interpreter fallback separately. A UTF-8 cursor
could track byte offsets, lookahead, bounded runs and rollback, emitting
original slices through callbacks. Share classification while preserving the
three ordered rule families. Compare every scanner against PCRE2 and Python.
Keep PCRE2 available for reference and possible custom patterns.

A future `tools/generate_unicode.py` could generate versioned tables with a
128-entry ASCII table and masks for letter classes, marks, numbers, whitespace,
CR and LF. Compare maintenance costs with ICU or utf8proc. Verify Unicode
properties and case rules against the reference.

If more families appear, consider a small pattern language for sets,
concatenation, ordered alternatives, repetition, literals, case and lookahead.
The local llama.cpp revision `9835ebd03` illustrates Thompson construction
and specialized scanners in `src/llama-vocab.cpp`, `src/llama-vocab-regex.{h,cpp}`,
`src/unicode.cpp`, `src/unicode-data.cpp` and `scripts/gen-unicode-data.py`.
The Llama 3 scanner offers ideas for CL100K. Preserve tiktoken's trailing
whitespace behavior.

### SIMD for ASCII and file parsing

The local dotenv project uses explicit AVX2 delimiter counting and
`string_view::find` for line traversal. See `dotenv/include/dotenv_simd.hpp`,
`dotenv/src/dotenv_simd.cpp` and the mapped reader.

- Evaluate runtime dispatch once, a portable scalar path, isolated AVX2
  functions and ARM NEON. Avoid requiring AVX2 across the binary.
- Load complete 32-byte blocks with `_mm256_loadu_si256`. Use
  `_mm256_movemask_epi8` and `std::countr_zero` to find the first non-ASCII
  byte and resume UTF-8 decoding.
- Combine masks for letter case, digits, spaces, CR/LF, apostrophes and
  symbols. Consume runs with `std::countr_one` while preserving rule priority.
- Carry state across blocks for `programação`, contractions, CRLF, number
  groups and case transitions. Never split a word at a path change or read
  past the tail. Test all alignments at lengths 31/32/33 and 63/64/65.
- During conversion, locate spaces and LF in parallel, count delimiters
  with `std::popcount` and process line views. Profile before vectorizing Base64.

### Acceptance criteria

Change one variable at a time and repeat compatibility checks. Separate short
and long inputs, ASCII, Portuguese, multilingual text, code, repeated spaces
and symbols. Record CPU, compiler, Release flags, threads, versions and corpus.

| Measurement | Comparisons |
|---|---|
| Cold and warm startup | Text, buffered binary, mapped binary, first lookup, pattern compilation with and without JIT |
| Segmentation | PCRE2, scalar scanner, AVX2 and NEON on identical input |
| BPE | Direct lookup, pair tables, hashing, extension flags and priority queue |
| End to end | Median and p95 latency, bytes/s, tokens/s, allocations, resident memory and file size |

Keep changes that preserve output and show a measurable benefit for the
intended workload.
