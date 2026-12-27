"""Compile a JSON special-token table for tiktokencxx using only Python's stdlib."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


def unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"Duplicate key: {key!r}")
        result[key] = value
    return result


def field(text):
    data = text.encode("utf-8")
    return struct.pack("<I", len(data)) + data


def pack(source):
    spec = json.loads(source, object_pairs_hook=unique)
    if not isinstance(spec, dict) or spec.keys() != {"encoding", "special_tokens"}:
        raise ValueError("Expected encoding and special_tokens")
    name, tokens = spec["encoding"], spec["special_tokens"]
    if name not in ("gpt2", "r50k_base", "p50k_base", "p50k_edit",
                    "cl100k_base", "o200k_base", "o200k_harmony"):
        raise ValueError(f"Unknown encoding: {name!r}")
    if not isinstance(tokens, dict) or not tokens:
        raise ValueError("Expected a nonempty special_tokens object")
    data = bytearray(b"TKCXSPL1" + field(name) + struct.pack("<I", len(tokens)))
    ids = set()
    for token, rank in sorted(tokens.items()):
        if not re.fullmatch(r"<\|[^<>|]+\|>", token):
            raise ValueError(f"Invalid special token: {token!r}")
        if type(rank) is not int or not 0 <= rank <= 0xffffffff or rank in ids:
            raise ValueError(f"Invalid or duplicate token ID: {rank!r}")
        ids.add(rank)
        data += struct.pack("<I", rank) + field(token)
    return data + hashlib.sha256(data).hexdigest().encode("ascii")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        binary = pack(args.source.read_text(encoding="utf-8"))
        args.output.write_bytes(binary)
    except (ValueError, OSError, struct.error) as error:
        parser.error(str(error))
