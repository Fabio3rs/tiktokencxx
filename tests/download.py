"""Exercise the CLI with the same local fixtures as compare.py, without network access."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
manifest = json.loads((tools / "vocabularies.json").read_text())
source = Path(sys.argv[1])


def run(*args, success=True):
    result = subprocess.run([sys.executable, tools / "download_vocabularies.py", "-o", output,
                             "--offline", *args], env=env, capture_output=True, text=True)
    if result.returncode != (0 if success else 1):
        raise RuntimeError(result.stdout + result.stderr)


with tempfile.TemporaryDirectory() as tmp:
    cache = Path(tmp) / "cache"
    cache.mkdir()
    output = Path(tmp) / "output"
    env = dict(os.environ, TIKTOKEN_CACHE_DIR="", DATA_GYM_CACHE_DIR=str(cache))
    for name in manifest["vocabularies"]:
        filename = name + ".tiktoken"
        key = hashlib.sha1((manifest["base_url"] + filename).encode()).hexdigest()
        shutil.copyfile(source / filename, cache / key)

    run("gpt2", success=False)
    del env["TIKTOKEN_CACHE_DIR"]
    run("gpt2", "r50k_base", "p50k_edit", "o200k_harmony", "--pack")
    run("--verify", "--pack", success=False)
    run("--all", "--pack")
    run("--verify", "--pack")
    original = output / "cl100k_base.tiktoken"
    binary = original.with_suffix(".tiktokenbin")
    original.write_bytes(b"damaged")
    binary.write_bytes(b"damaged")
    run("--verify", success=False)
    assert original.read_bytes() == b"damaged"
    env["TIKTOKEN_CACHE_DIR"] = str(cache)
    run("cl100k_base")
    run("--verify", "--pack", success=False)
    assert binary.read_bytes() == b"damaged"
    run("cl100k_base", "--pack")
    run("--verify", "--pack")
