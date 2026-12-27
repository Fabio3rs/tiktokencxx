"""Prepare official tiktoken vocabularies for offline use with tiktokencxx."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import tempfile
from urllib.request import urlopen

from pack import pack, write_verified


ALIASES = {"gpt2": "r50k_base", "p50k_edit": "p50k_base", "o200k_harmony": "o200k_base"}


def cached_file(url):
    for variable in ("TIKTOKEN_CACHE_DIR", "DATA_GYM_CACHE_DIR"):
        if variable in os.environ:
            directory = os.environ[variable]
            if not directory:
                return None
            break
    else:
        directory = Path(tempfile.gettempdir()) / "data-gym-cache"
    return Path(directory) / hashlib.sha1(url.encode()).hexdigest()


def verified(path, digest):
    if path is None or not path.is_file():
        return None
    data = path.read_bytes()
    return data if hashlib.sha256(data).hexdigest() == digest else None


def prepare(name, url, entry, args):
    original = args.output / (name + ".tiktoken")
    binary = original.with_suffix(".tiktokenbin")
    digest = entry["sha256"]
    data = verified(original, digest)
    if data is None:
        if args.verify:
            raise ValueError(f"Missing or invalid file: {original}")
        data = verified(cached_file(url), digest)
        if data is None:
            if args.offline:
                raise ValueError(f"No valid local copy of {original}")
            print(f"Downloading {url}")
            with urlopen(url, timeout=60) as response:
                data = response.read()
        write_verified(original, data, digest)
    print(f"OK {original}")
    if args.pack:
        expected = entry["packed_sha256"]
        if verified(binary, expected) is None:
            if args.verify:
                raise ValueError(f"Missing or invalid file: {binary}")
            write_verified(binary, pack(data, digest), expected)
        print(f"OK {binary}")


def main():
    manifest = json.loads(Path(__file__).with_name("vocabularies.json").read_text(encoding="utf-8"))
    entries = manifest["vocabularies"]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("names", nargs="*", help="encoding names or vocabulary names")
    parser.add_argument("--all", action="store_true", help="prepare all four vocabularies")
    parser.add_argument("--output", "-o", type=Path, default=Path("build/data/encodings"),
                        help="destination directory (default: build/data/encodings)")
    parser.add_argument("--pack", action="store_true", help="also prepare or verify .tiktokenbin files")
    parser.add_argument("--verify", action="store_true", help="only check output files, defaulting to all")
    parser.add_argument("--offline", action="store_true", help="use only local files and the Python cache")
    args = parser.parse_args()
    if args.names and args.all:
        parser.error("choose names or --all")
    if not (args.names or args.all or args.verify):
        parser.error("specify encoding names or --all")
    names = dict.fromkeys(ALIASES.get(name, name) for name in args.names) or entries
    for name in names:
        if name not in entries:
            parser.error(f"unknown encoding: {name}")
    for name in names:
        url = manifest["base_url"] + name + ".tiktoken"
        try:
            prepare(name, url, entries[name], args)
        except (OSError, ValueError) as error:
            parser.exit(1, f"{name}: {error}\n")


if __name__ == "__main__":
    main()
