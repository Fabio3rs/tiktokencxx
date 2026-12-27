"""Analyze adjacent token IDs for the short-piece BPE experiment."""

import argparse
import base64
import hashlib
import struct
from pathlib import Path

LIMIT = 64


def split_point(piece, ranks):
    """Replay the leftmost minimum rule, stopping just before the last merge."""
    parts = [piece[i:i + 1] for i in range(len(piece))]
    while len(parts) > 2:
        best = None
        for i in range(len(parts) - 1):
            rank = ranks.get(parts[i] + parts[i + 1])
            if rank is not None and (best is None or rank < best[0]):
                best = rank, i
        if best is None:
            raise ValueError(f"Cannot reach two parts for {piece!r}")
        i = best[1]
        parts[i:i + 2] = [parts[i] + parts[i + 1]]
    return len(parts[0])


def experimental_tables(ranks, splits):
    """Yield alternative payloads for the same in-memory transition table."""
    yield "cuts", splits
    keys = [0] * len(splits)
    for piece, rank in ranks.items():
        cut = splits[rank]
        if cut:
            left, right = ranks[piece[:cut]], ranks[piece[cut:]]
            key = (left << 18) | right
            if not key:
                raise ValueError("Zero is reserved for an empty transition")
            keys[rank] = key
    yield "ids", b"".join(key.to_bytes(5, "little") for key in keys)

    variable = bytearray()
    for key in keys:
        if not key:
            variable.append(0)
            continue
        for parent in (key >> 18, key & 0x3ffff):
            value = parent + 1
            while value >= 128:
                variable.append((value & 127) | 128)
                value >>= 7
            variable.append(value)
    yield "var", variable

    capacity = 1 << (2 * len(keys) - 1).bit_length()
    table = [0] * capacity
    for rank, key in enumerate(keys):
        if key:
            slot = (((key ^ (key >> 17)) * 0x9e3779b97f4a7c15) >> 32) & (capacity - 1)
            while table[slot]:
                slot = (slot + 1) & (capacity - 1)
            table[slot] = (key << 18) | rank
    yield "slots", struct.pack(f"<{capacity}Q", *table)


def write_experiments(path, packed_dir, output, ranks, splits):
    filename = path.stem + ".tiktokenbin"
    original = (packed_dir / filename).read_bytes()
    digest = hashlib.sha256(path.read_bytes()).digest()
    if not original.startswith(struct.pack("<8sI32s", b"TKCXBIN1", len(splits), digest)):
        raise ValueError(f"Packed vocabulary does not match {path}")
    for tag, (mode, payload) in enumerate(experimental_tables(ranks, splits), 1):
        data = b"TKCXEXP1" + original[8:] + bytes([tag]) + payload
        target = output / mode / filename
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        print(f"{target} +{len(payload) + 1} bytes SHA-256 {hashlib.sha256(data).hexdigest()}")


def row_stats(ranks, splits):
    """Compare transition arrays only, excluding allocator and vocabulary storage."""
    degrees = [0] * len(splits)
    for piece, rank in ranks.items():
        cut = splits[rank]
        if cut:
            degrees[ranks[piece[:cut]]] += 1

    offsets = (len(degrees) + 1) * 4
    # Each nonempty row gets a power of two strictly larger than 1.25 * degree.
    slots = sum(1 << (d + d // 4).bit_length() for d in degrees if d)
    global_capacity = 1 << (2 * len(degrees) - 1).bit_length()
    print(f"  rows: {len(degrees)}, nonempty: {len(degrees) - degrees.count(0)}, "
          f"degree >= 64: {sum(d >= 64 for d in degrees)}, max: {max(degrees)}")
    # The packed prototype pads the last 5-byte entry for an 8-byte read.
    print(f"  bytes: global={8 * global_capacity}, csr={offsets + 8 * sum(degrees)}, "
          f"row_hash={offsets + 8 * slots}, packed_row_hash={offsets + 5 * (slots + 1)}")


def analyze(path, output, packed_dir=None, rows=False):
    ranks = {}
    for line in path.read_bytes().splitlines():
        key, rank = line.split()
        piece = base64.b64decode(key, validate=True)
        if not piece or piece in ranks:
            raise ValueError("Expected unique nonempty tokens")
        ranks[piece] = int(rank)
    if len(set(ranks.values())) != len(ranks) or not all(bytes([i]) in ranks for i in range(256)):
        raise ValueError("Expected unique ranks and all 256 byte tokens")
    if min(ranks.values()) < 0 or max(ranks.values()) >= (1 << 18):
        raise ValueError("Experiment requires 18-bit token IDs")

    # Zero marks gaps and tokens outside the experimental path.
    splits = bytearray(max(ranks.values()) + 1)
    candidates = 0
    for piece, rank in ranks.items():
        if not 3 <= len(piece) <= LIMIT:
            continue
        candidates += sum(piece[:i] in ranks and piece[i:] in ranks for i in range(1, len(piece)))
        i = split_point(piece, ranks)
        if piece[:i] not in ranks or piece[i:] not in ranks:
            raise ValueError(f"Missing parent at rank {rank}")
        splits[rank] = i
    print(f"{path.stem}: {candidates} valid pairs, {len(splits) - splits.count(0)} "
          f"reachable pairs, {len(splits)} bytes of split offsets")
    if rows:
        row_stats(ranks, splits)
    if output:
        output.mkdir(exist_ok=True, parents=True)
        (output / (path.stem + ".splits")).write_bytes(splits)
        if packed_dir:
            write_experiments(path, packed_dir, output, ranks, splits)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vocab", nargs="+", type=Path, help="Official .tiktoken files")
    parser.add_argument("--output", type=Path, help="Write experimental split offsets by token ID")
    parser.add_argument("--packed-dir", type=Path, help="Also test four layouts using existing TKCXBIN1 files")
    parser.add_argument("--rows", action="store_true", help="Report left-token row sizes and index memory")
    args = parser.parse_args()
    if args.packed_dir and not args.output:
        parser.error("--packed-dir requires --output")
    for vocab in args.vocab:
        analyze(vocab, args.output, args.packed_dir, args.rows)
