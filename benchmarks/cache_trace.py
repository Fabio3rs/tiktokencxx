"""Capture the short BPE calls of enwik.cpp in a temporary, uncached build."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from enwik import write_reference

ROOT = Path(__file__).resolve().parents[1]


def replace_once(source, anchor, replacement):
    if source.count(anchor) != 1:
        raise RuntimeError(f"Instrumentation point changed: {anchor}")
    return source.replace(anchor, replacement)


def build(tmp, build_dir):
    # Keep instrumentation out of the production binary and its hot loop.
    bpe = (ROOT / "src/bpe.cpp").read_text()
    anchor = "        struct Part {"
    bpe = replace_once(bpe, anchor, """        std::fputc(static_cast<int>(text.size()), stdout);
        std::fwrite(text.data(), 1, text.size(), stdout);
""" + anchor)
    anchor = "        const auto result = [&](std::size_t i) {"
    bpe = replace_once(bpe, anchor, "        std::fputc(static_cast<int>(n), stdout);\n" + anchor)
    (tmp / "trace.cpp").write_text("#include <cstdio>\n" + bpe)

    driver = (ROOT / "benchmarks/enwik.cpp").read_text()
    driver = replace_once(driver, 'static_cast<void>(enc.encode_ordinary("warmup"));', "")
    driver = replace_once(driver, 'perf.send("enable");', "std::fputc(0, stdout);")
    driver = replace_once(driver, "std::cout", "std::cerr")
    (tmp / "driver.cpp").write_text("#include <cstdio>\n" + driver)
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "libpcre2-8", "libcrypto"],
                                    text=True)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-O3", "-DNDEBUG",
                    "-Iinclude", "-Isrc", "-I", build_dir / "generated",
                    '-DTIKTOKENCXX_INSTALL_VOCABS=""', "-DPCRE2_CODE_UNIT_WIDTH=8",
                    "-DTIKTOKENCXX_ASCII=1", "-DTIKTOKENCXX_PCRE2_JIT=1",
                    "-DTIKTOKENCXX_SSE2=1", "-DTIKTOKENCXX_PIECE_CACHE=0",
                    tmp / "trace.cpp", tmp / "driver.cpp", "src/encoding.cpp",
                    "src/lib.cpp", "src/vocabulary.cpp", *shlex.split(flags),
                    "-o", tmp / "capture"], cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path, help="CMake build with generated/vocab.inc")
    parser.add_argument("text", type=Path)
    parser.add_argument("vocab", type=Path)
    parser.add_argument("encoding")
    parser.add_argument("output", type=Path)
    parser.add_argument("--reference", type=Path, help="Existing reference from enwik.py")
    args = parser.parse_args()
    os.environ.setdefault("TIKTOKEN_CACHE_DIR", str(args.vocab.resolve()))
    with tempfile.TemporaryDirectory(dir=args.output.resolve().parent) as directory:
        tmp = Path(directory)
        build(tmp, args.build_dir.resolve())
        reference = args.reference or tmp / "reference.bin"
        if not args.reference:
            write_reference(args.text, args.encoding, reference)
        # Publish the trace only after the driver has checked all IDs.
        trace = tmp / "output.trace"
        with trace.open("wb") as out:
            subprocess.run([tmp / "capture", args.encoding, args.vocab, args.text, reference],
                           check=True, stdout=out)
        trace.replace(args.output)


if __name__ == "__main__":
    main()
