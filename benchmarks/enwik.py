"""Time one-thread ordinary encoding and compare every ID against tiktoken."""
import argparse
import array
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time

import tiktoken


def documents(source):
    # Prefer complete lines, preserving every byte, including line endings.
    while block := source.read(1_000_000):
        if not block.endswith(b"\n"):
            block += source.readline()
        yield block


def write_reference(path, name, reference):
    enc = tiktoken.get_encoding(name)
    enc.encode_ordinary("warmup")
    elapsed = size = tokens = count = 0
    with path.open("rb") as source, reference.open("wb") as out:
        for block in documents(source):
            text = block.decode("utf-8")
            start = time.perf_counter_ns()
            ids = enc.encode_ordinary(text)
            elapsed += time.perf_counter_ns() - start
            out.write(struct.pack("=QQ", len(block), len(ids)))
            array.array("I", ids).tofile(out)
            size += len(block)
            tokens += len(ids)
            count += 1
            del ids
    if not size or size != path.stat().st_size:
        raise ValueError("Invalid corpus size")
    seconds = elapsed * 1e-9
    print(f"{name} tiktoken {tiktoken.__version__}: {size} bytes, {count} documents, "
          f"{tokens} tokens, {seconds:.3f} s, {size / seconds / 1e6:.3f} MB/s, "
          f"{tokens / seconds:.0f} tokens/s", flush=True)


def run(args, name):
    with tempfile.TemporaryDirectory(dir=args.temp) as tmp:
        reference = Path(tmp) / "reference.bin"
        write_reference(args.text, name, reference)
        subprocess.run([args.binary, name, args.vocab, args.text, reference], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("text", type=Path)
    parser.add_argument("vocab", type=Path)
    parser.add_argument("encodings", nargs="*", default=["gpt2", "cl100k_base", "o200k_base"])
    parser.add_argument("--temp", type=Path)
    options = parser.parse_args()
    if array.array("I").itemsize != 4:
        raise RuntimeError("Expected 32-bit unsigned ints")
    os.environ.setdefault("TIKTOKEN_CACHE_DIR", str(options.vocab.resolve()))
    for encoding in options.encodings:
        run(options, encoding)
