"""Check cache_sim argument handling and ensure exports preserve the trace."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def check(status, *args, message=""):
    result = subprocess.run([sys.argv[1], *args], capture_output=True, text=True)
    if result.returncode != status or message not in result.stderr:
        raise AssertionError((args, result.returncode, result.stderr))
    return result.stdout


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    trace = root / "input.trace"
    keys = root / "output.keys"
    check(2, message="INPUT.trace")
    check(1, trace, message=str(trace))
    trace.write_bytes(b"\0\x04abc")
    check(1, trace, message="Invalid token count")

    original = b"\0\x04abcd\x02" * 2
    trace.write_bytes(original)
    aliases = [trace]
    for name, link in [("hard", os.link), ("symbolic", os.symlink)]:
        alias = root / name
        try:
            link(trace, alias)
        except (NotImplementedError, OSError):
            continue  # Link creation depends on the filesystem and OS permissions.
        aliases.append(alias)
    for alias in aliases:
        check(1, trace, alias, message="separate output")
        if trace.read_bytes() != original:
            raise AssertionError(f"Export to {alias} changed the trace")

    missing = root / "missing" / "output.keys"
    check(1, trace, missing, message=str(missing))
    baseline = check(0, trace)
    if check(0, trace, keys) != baseline or trace.read_bytes() != original:
        raise AssertionError("Export changed the simulation or its input")
    data = keys.read_bytes()
    if len(data) != 4100 or data.replace(b"\x04abcd", b"", 1) != bytes(4095):
        raise AssertionError("Expected one key and 4095 empty slots")
