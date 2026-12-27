"""Profile tiktoken.encode_ordinary with perf's control FIFO and profile_data.py fixtures."""
import argparse
import array
from collections import Counter
import os
from pathlib import Path
import struct
import sys
import time


def measure(name, data):
    import tiktoken

    enc = tiktoken.get_encoding(name)
    enc.encode_ordinary("warmup")
    fifo = os.environ["TIKTOKENCXX_PERF_FIFO"]
    total_bytes = total_ids = elapsed = 0
    with open(fifo, "wb", buffering=0) as ctl, open(fifo + ".ack", "rb", buffering=0) as ack:
        def switch(command):
            ctl.write(command)
            if ack.readline().lstrip(b"\0") != b"ack\n":
                raise RuntimeError("Missing perf acknowledgement")

        with (data / "test.txt").open("rb") as src, (data / f"test.{name}.ref").open("rb") as ref:
            while header := ref.read(16):
                size, count = struct.unpack("=QQ", header)
                text = src.read(size).decode("utf-8")
                switch(b"enable\n")
                start = time.perf_counter_ns()
                ids = enc.encode_ordinary(text)
                elapsed += time.perf_counter_ns() - start
                switch(b"disable\n")
                if len(ids) != count or array.array("I", ids).tobytes() != ref.read(4 * count):
                    raise ValueError(f"{name}: ID mismatch at byte block {total_bytes}")
                total_bytes += size
                total_ids += count
                del ids
            if src.read(1) or not total_bytes or total_bytes != src.tell():
                raise ValueError("Incomplete comparison")
    print(name, tiktoken.__version__, total_bytes, "bytes", total_ids, "matching IDs",
          f"{elapsed * 1e-9:.4f} s", f"{total_bytes * 1e3 / elapsed:.2f} MB/s")


# Match both Rust v0 symbols and demangled names from perf script.
# Priority keeps an inclusive stack in exactly one category.
GROUPS = {
    "regex": ("fancy_regex", "regex_automata", "regex_syntax", "aho_corasick"),
    "byte_pair": ("byte_pair", "tiktoken5Merge", "tiktoken::Merge"),
    "core": ("CoreBPE15encode_ordinary", "CoreBPE>::encode_ordinary", "CoreBPE::encode_ordinary"),
    "list": ("PyList", "PyLong_", "conversions3std3num", "conversions::std::num"),
    "input": ("PyUnicode_AsUTF8", "conversions3std6string", "conversions::std::string"),
    "other_pyo3": ("pyo3",),
}


def report(stream):
    """Read perf script -F period,ip,sym,dso output for a single cycles event."""
    totals = Counter()
    count = 0
    for stack in stream.read().strip().split("\n\n"):
        if not stack.strip():
            continue
        period = int(stack.splitlines()[0])
        group = next((name for name, markers in GROUPS.items()
                      if any(marker in stack for marker in markers)), "other")
        totals[group] += period
        count += 1
    total = sum(totals.values())
    if not total:
        raise ValueError("No cycles in input")
    print(f"{count} samples, {total} weighted cycles")
    for name in (*GROUPS, "other"):
        print(f"{name:12} {100 * totals[name] / total:6.2f}%")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="mode", required=True)
    encode = commands.add_parser("encode", help="Run inside perf with TIKTOKENCXX_PERF_FIFO set")
    encode.add_argument("encoding")
    encode.add_argument("data", type=Path)
    commands.add_parser("report", help="Summarize perf script stacks on standard input")
    args = parser.parse_args()
    if args.mode == "report":
        report(sys.stdin)
    else:
        measure(args.encoding, args.data)
