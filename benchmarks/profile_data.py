"""Prepare disjoint enwik9 documents and token IDs for repeatable profiling."""
from argparse import ArgumentParser
from pathlib import Path

from enwik import documents, write_reference


def prepare(source, output):
    output.mkdir(parents=True, exist_ok=True)
    # Keep line boundaries from the 1 MB benchmark. Include the long run of
    # spaces in validation and distribute both sets throughout the corpus.
    train = output / "train.txt"
    test = output / "test.txt"
    with source.open("rb") as stream, train.open("wb") as a, test.open("wb") as b:
        for index, block in enumerate(documents(stream)):
            if index % 50 == 1:
                a.write(block)
            elif index % 10 == 0:
                b.write(block)
    for path in (train, test):
        for name in ("gpt2", "cl100k_base", "o200k_base"):
            write_reference(path, name, path.with_suffix(f".{name}.ref"))


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    prepare(args.source, args.output)
