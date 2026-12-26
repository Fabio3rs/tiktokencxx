#!/usr/bin/env bash
# Run from the repository root. See benchmarks/README.md for prerequisites.
set -euo pipefail
export LC_ALL=C
root=$PWD
out=${OUT:-$root/build/profiling}
vocab=${VOCAB:-$root/build/vocab}
data=${DATA:-$out/data}
compiler=${CXX:-clang++}
profdata=${LLVM_PROFDATA:-llvm-profdata}
cov=${LLVM_COV:-llvm-cov}
perf=${PERF_BIN:-perf}
export TIKTOKEN_CACHE_DIR=${TIKTOKEN_CACHE_DIR:-$vocab}
names=(gpt2 cl100k_base o200k_base)
mkdir -p "$out"
out=$(realpath "$out")
if [[ ${REUSE_DATA:-0} != 1 ]]; then
    "${PYTHON:-python3}" benchmarks/profile_data.py "${CORPUS:-.work/benchmarks/enwik9}" "$data"
fi

build_variant() {
    cmake -S . -B "$out/$1" -G Ninja "-DCMAKE_CXX_COMPILER=$compiler" \
        -DCMAKE_BUILD_TYPE=Release -DTIKTOKENCXX_BUILD_BENCHMARK=ON \
        -DENABLE_TESTS=OFF "-DTIKTOKENCXX_VOCAB_DIR=$vocab" \
        "-DCMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG -gline-tables-only $2"
    cmake --build "$out/$1" --target tiktokencxx_bench
}

# The same CPU runs every variant, one at a time.
pin=()
if [[ -n ${CPU:-} ]]; then pin=(taskset -c "$CPU"); fi
run_case() {
    "${pin[@]}" "$out/$1/tiktokencxx_bench" "$2" "$vocab" "$data/$3.txt" "$data/$3.$2.ref"
}

build_variant base ""
build_variant instr "-fprofile-instr-generate -fcoverage-mapping"
profiles=()
for enc in "${names[@]}"; do
    profiles+=("$out/$enc.profraw")
    LLVM_PROFILE_FILE="$out/$enc.profraw" run_case instr "$enc" train
    LLVM_PROFILE_FILE="$out/test-$enc.profraw" run_case instr "$enc" test
    "$profdata" merge "$out/test-$enc.profraw" -o "$out/test-$enc.profdata"
    "$cov" show "$out/instr/tiktokencxx_bench" -instr-profile="$out/test-$enc.profdata" \
        src/encoding.cpp src/bpe.cpp src/ascii.hpp -show-branches=count > "$out/$enc.cov"
done
"$profdata" merge "${profiles[@]}" -o "$out/train.profdata"
# The static linker does not pull in the decoder object for this benchmark.
build_variant pgo "-fprofile-instr-use=$out/train.profdata -Wno-error=profile-instr-unprofiled"

for ((i=1; i<=${ROUNDS:-5}; ++i)); do
    variants=(base pgo)
    if ((i % 2 == 0)); then variants=(pgo base); fi
    for enc in "${names[@]}"; do
        for variant in "${variants[@]}"; do
            printf '%s %d ' "$variant" "$i"
            run_case "$variant" "$enc" test
        done
    done
done | tee "$out/timing.log"

if [[ ${USE_PERF:-1} == 0 ]]; then exit 0; fi
fifo_dir=$(mktemp -d)
trap 'rm -f "$fifo_dir/control" "$fifo_dir/control.ack"; rmdir "$fifo_dir"' EXIT
export TIKTOKENCXX_PERF_FIFO="$fifo_dir/control"
mkfifo "$TIKTOKENCXX_PERF_FIFO" "$TIKTOKENCXX_PERF_FIFO.ack"
region=(-D -1 "--control=fifo:$TIKTOKENCXX_PERF_FIFO,$TIKTOKENCXX_PERF_FIFO.ack")
for enc in "${names[@]}"; do
    cmd=("$out/base/tiktokencxx_bench" "$enc" "$vocab" "$data/test.txt" "$data/test.$enc.ref")
    # Separate counter groups to avoid multiplexing on the Ryzen 5900X.
    "${pin[@]}" "$perf" stat "${region[@]}" -e cycles:u,instructions:u,branches:u,branch-misses:u \
        -x ';' -o "$out/$enc.stat" -- "${cmd[@]}" 2>"$out/$enc.perf.log"
    "${pin[@]}" "$perf" stat "${region[@]}" -e cache-references:u,cache-misses:u \
        -x ';' -o "$out/$enc.cache" -- "${cmd[@]}" 2>>"$out/$enc.perf.log"
    "${pin[@]}" "$perf" record "${region[@]}" -F 3997 -e cycles:u -o "$out/$enc.data" \
        -- "${cmd[@]}" 2>>"$out/$enc.perf.log"
    "$perf" report -i "$out/$enc.data" --stdio --no-children --percent-limit 0.01 >"$out/$enc.report"
done
