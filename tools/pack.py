"""Build the deterministic, little-endian tiktokencxx vocabulary format."""
import argparse
import base64
import hashlib
from pathlib import Path
import struct
import tempfile


def pack(source, digest):
    if hashlib.sha256(source).hexdigest() != digest:
        raise ValueError("Unexpected vocabulary SHA-256")
    offsets = [0]
    direct = [0xffffffff] * (256 + 65536)
    pool = bytearray()
    for line in source.splitlines():
        encoded, number = line.split()
        token = base64.b64decode(encoded, validate=True)
        rank = int(number)
        if not token or not len(offsets) - 1 <= rank < 200000:
            raise ValueError("Invalid token or rank")
        # Gaps (e.g. p50k's endoftext) are represented by repeated offsets.
        offsets.extend([len(pool)] * (rank + 1 - len(offsets)))
        pool.extend(token)
        offsets.append(len(pool))
        if len(token) == 1:
            direct[token[0]] = rank
        elif len(token) == 2:
            direct[256 + int.from_bytes(token, "big")] = rank
    if 0xffffffff in direct[:256]:
        raise ValueError("Incomplete byte coverage")
    return (struct.pack("<8sI32s", b"TKCXBIN1", len(offsets) - 1, bytes.fromhex(digest))
            + struct.pack(f"<{len(offsets)}I", *offsets)
            + struct.pack(f"<{len(direct)}I", *direct) + pool)


def write_verified(path, data, digest):
    if digest and hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unexpected SHA-256 for {path}")
    path.parent.mkdir(parents=True, exist_ok=True)
    stream = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    tmp = Path(stream.name)
    try:
        with stream:
            stream.write(data)
        tmp.replace(path)
    finally:
        if tmp.exists():
            tmp.unlink()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("sha256")
    parser.add_argument("--packed-sha256")
    args = parser.parse_args()
    data = pack(args.source.read_bytes(), args.sha256)
    write_verified(args.output, data, args.packed_sha256)
