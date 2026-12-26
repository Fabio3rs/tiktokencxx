"""Compare the C++ implementation with tiktoken 0.14.0 using local files."""
import hashlib
import os
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile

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


def main(driver, directory, packed=None):
    print("tiktoken", tiktoken.__version__, flush=True)
    if tiktoken.__version__ != "0.14.0":
        raise RuntimeError("Install tiktoken==0.14.0 for the pinned comparison")
    with tempfile.TemporaryDirectory() as tmp:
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
        if packed:
            tampered = cache / "cl100k_base.tiktokenbin"
            tampered.write_bytes((Path(packed) / tampered.name).read_bytes()[:-1])
            result = subprocess.run([driver, "cl100k_base", tampered, cache / "unused"],
                                    capture_output=True)
            if result.returncode == 0 or b"Unexpected SHA-256" not in result.stderr:
                raise AssertionError("Truncated packed vocabulary was not rejected by digest")
        for name in names:
            compare(driver, directory, name, cache / "cases.bin", packed)


if __name__ == "__main__":
    main(*sys.argv[1:])
