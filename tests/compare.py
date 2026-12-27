"""Compare the C++ implementation with tiktoken 0.14.0 using local files."""
import hashlib
import json
import os
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch

import tiktoken


def corpus():
    yield from [
        "", "hello world", "rer", "'rer", "today\n ", "today\n \n", "today\n  \n",
        " \x850", "Olá, São Paulo! café cafe\u0301", "👍🏽👩‍💻🇧🇷", "中文 हिन्दी عربي",
        "a\0b\r\n\t  ", "foo's I'LL we're YOU'VE", "1234567890", "a\U00011f04b",
        "a\U0001e030b", "if (x != 0) {\n    return x / 3;\n}\n", "0" * 17,
        "<|unknown|><|endoftext|><|endoftext|>!!", "x" * 129,
        " " * 51648, "a" * 10001, "\t" * 65, "界" * 2049, "ab" * 32, "ab" * 33,
    ]
    for n in (1, 2, 3, 31, 32, 33, 63, 64, 65):
        for suffix in ("É", "中", "१२", "'ll", "'ſ", "AbC", "a\u0301", "🙂", "\r\n"):
            yield "prefix " + "A" * n + "b" * n + suffix + " 1234567" + suffix
    # Exercise cache hits, evictions and boundaries between independent subjects.
    block = " tokenização abcdefghijk unrepeatable zzzxxxxzzzz 🙂" * 400
    yield block + "<|endoftext|>" + block
    for size in (16383, 16384, 16385):
        yield (" xyzzy" * 2800)[:size]
    rng = random.Random(20261226)
    words = ["".join(rng.choices("abcdefghijklmnopqrstuvwxyz", k=7)) for _ in range(5000)]
    yield " ".join(words + words[::-1])
    rng = random.Random(20261226)
    alphabet = list("aAzZ09_!.// '-\t\r\n\0ãçßİΣπア你نก४🙂\u200d\u0301\u00a0") + [
        "'ll", "'RE", "'s", "\r\n", "   ", "<|endoftext|>", "<|fim_prefix|>", "<|start|>"
    ]
    for _ in range(1000):
        yield "".join(rng.choices(alphabet, k=rng.randrange(1, 65)))


def field(data):
    return str(len(data)).encode() + b" " + data + b" "


def compare(driver, directory, name, fixture, packed):
    enc = tiktoken.get_encoding(name)
    cases = [(mode, text) for text in corpus() for mode in ("o", "a")]
    cases.extend(("a", f"x{marker}y") for marker in sorted(enc.special_tokens_set))
    with fixture.open("wb") as out:
        out.write(f"{len(enc._mergeable_ranks)}\n".encode())
        for piece, rank in enc._mergeable_ranks.items():
            out.write(f"{rank} ".encode() + field(piece) + field(enc.decode([rank]).encode()))
        out.write(f"{len(cases)}\n".encode())
        for mode, text in cases:
            ids = enc.encode_ordinary(text) if mode == "o" else enc.encode(text, allowed_special="all")
            out.write(mode.encode() + field(text.encode()))
            out.write(f"{len(ids)} ".encode())
            out.write(" ".join(map(str, ids)).encode() + b" ")
            out.write(field(enc.decode_bytes(ids)) + field(enc.decode(ids).encode()) + b"\n")
    subprocess.run([driver, name, directory, fixture], check=True)
    if packed:
        subprocess.run([driver, name, packed, fixture], check=True)
    print(name, len(enc._mergeable_ranks), "ranks,", len(cases), "cases", flush=True)
    return len(enc._mergeable_ranks), len(cases)


def compare_specials(driver, directory, packed, cache):
    base = tiktoken.get_encoding("cl100k_base")
    markers = {"<|user|>": 100264, "<|ação|>": 100265}
    custom = tiktoken.Encoding("custom", pat_str=base._pat_str, mergeable_ranks=base._mergeable_ranks,
                               special_tokens={**base._special_tokens, **markers})
    fixture = cache / "custom.bin"
    text = "Olá<|user|><|ação|>!<|endoftext|><|unknown|>"
    with fixture.open("wb") as out:
        out.write(b"0 2 ")
        for mode, ids in [(b"o", base.encode_ordinary(text)), (b"a", custom.encode(text, allowed_special="all"))]:
            out.write(mode + field(text.encode()) + f"{len(ids)} ".encode())
            out.write(" ".join(map(str, ids)).encode() + b" " + field(text.encode()) * 2)

    source = cache / "markers.json"
    binary = cache / "markers.tkspecial"
    tool = Path(__file__).resolve().parents[1] / "tools" / "pack_special.py"

    def compile_table(tokens):
        source.write_text(json.dumps({"encoding": base.name, "special_tokens": tokens}), encoding="utf-8")
        subprocess.run([sys.executable, tool, source, binary], check=True)

    def reject(name, message):
        result = subprocess.run([driver, name, packed or directory, fixture, binary], capture_output=True)
        if result.returncode != 1 or message not in result.stderr:
            raise AssertionError((name, message, result.stderr))

    compile_table(markers)
    for path in filter(None, [directory, packed]):
        subprocess.run([driver, base.name, path, fixture, binary], check=True)
    reject("o200k_base", b"encoding mismatch")
    binary.write_bytes(binary.read_bytes()[:-1])
    reject(base.name, b"SHA-256")
    compile_table({"<|endoftext|>": 100264})
    reject(base.name, b"Duplicate special token")
    for rank in (42, 100257):
        compile_table({"<|user|>": rank})
        reject(base.name, b"ID collision")


def main(driver, directory, packed=None):
    print("tiktoken", tiktoken.__version__, flush=True)
    if tiktoken.__version__ != "0.14.0":
        raise RuntimeError("Install tiktoken==0.14.0 for the pinned comparison")
    # The pinned loader calls read_file only on a cache miss or a bad digest.
    offline = patch("tiktoken.load.read_file", side_effect=RuntimeError("Missing reference cache entry"))
    with tempfile.TemporaryDirectory() as tmp, offline:
        cache = Path(tmp)
        os.environ["TIKTOKEN_CACHE_DIR"] = tmp
        for stem in ("r50k_base", "p50k_base", "cl100k_base", "o200k_base"):
            url = f"https://openaipublic.blob.core.windows.net/encodings/{stem}.tiktoken"
            shutil.copyfile(Path(directory) / f"{stem}.tiktoken", cache / hashlib.sha1(url.encode()).hexdigest())
        names = ["r50k_base", "p50k_base", "p50k_edit", "cl100k_base", "o200k_base", "o200k_harmony"]
        # Exercise Python's original GPT-2 converter when both extra cache entries exist.
        gpt2 = [hashlib.sha1(f"https://openaipublic.blob.core.windows.net/gpt-2/encodings/main/{file}".encode()).hexdigest()
                for file in ("vocab.bpe", "encoder.json")]
        if all((Path(directory) / key).exists() for key in gpt2):
            for key in gpt2:
                shutil.copyfile(Path(directory) / key, cache / key)
            names.append("gpt2")
        elif os.environ.get("TIKTOKENCXX_REQUIRE_GPT2") == "1":
            raise RuntimeError("GPT-2 comparison requires cached vocab.bpe and encoder.json")
        if packed:
            tampered = cache / "cl100k_base.tiktokenbin"
            tampered.write_bytes((Path(packed) / tampered.name).read_bytes()[:-1])
            result = subprocess.run([driver, "cl100k_base", tampered, cache / "unused"],
                                    capture_output=True)
            if result.returncode == 0 or b"Unexpected SHA-256" not in result.stderr:
                raise AssertionError("Truncated packed vocabulary was not rejected by digest")
        compare_specials(driver, directory, packed, cache)
        results = {}
        for name in names:
            results[name] = compare(driver, directory, name, cache / "cases.bin", packed)

    if summary := os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(summary, "a", encoding="utf-8") as out:
            formats = "original and packed" if packed else "original"
            print(f"### tiktoken {tiktoken.__version__} comparison ({formats})\n", file=out)
            print("| Encoding | Ranks | Cases |\n|---|---:|---:|", file=out)
            for name, (ranks, cases) in results.items():
                print(f"| `{name}` | {ranks} | {cases} |", file=out)


if __name__ == "__main__":
    main(*sys.argv[1:])
